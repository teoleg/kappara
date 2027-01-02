/*
 * resolv.c -- DNS A-record lookup over /dev/udp.
 *
 * Builds an RFC 1035 standard query and parses the answer section.
 *
 * Server selection: SIOCGIFDNS on eth0 (plumbed by dhcpagent from
 * DHCP option 6 -- kappara's resolv.conf stand-in), falling back
 * to SLIRP's 10.0.2.3 when nothing is plumbed.
 *
 * Reliability: 3 s for the reply, and the query is sent up to three
 * times -- UDP to a fresh destination loses the first packet to the
 * ARP exchange on a cold cache, and DNS over UDP is lossy by design
 * anyway.
 *
 * Limitations on purpose: A records only, and no cache.  The server is
 * asked to recurse, so CNAMEs arrive with the A record they lead to.
 */

#include <errno.h>
#include <netdb.h>
#include <poll.h>
#include <stddef.h>
#include <string.h>
#include <stropts.h>
#include <unistd.h>

#include "kappara/net/sockio.h"
#include "kappara/net/udp.h"

#define DNS_HDR_LEN	12
#define DNS_QUERY_ID	0xBEEF

#define DNS_FALLBACK_IP 0x0A000203u	/* 10.0.2.3 (SLIRP forwarder)   */
#define DNS_SERVER_PORT 53

/* DNS server plumbed by dhcpagent (option 6); fallback for rigs
 * with no lease. */
static uint32_t dns_server(int udp_fd)
{
	struct kifreq ifr;
	memset(&ifr, 0, sizeof(ifr));
	strcpy(ifr.ifr_name, "eth0");
	if (ioctl(udp_fd, SIOCGIFDNS, (long)&ifr) == 0 && ifr.ifr_addr)
		return ifr.ifr_addr;
	return DNS_FALLBACK_IP;
}

static void put_u16(uint8_t **p, uint16_t v)
{
	(*p)[0] = (uint8_t)(v >> 8);
	(*p)[1] = (uint8_t) v;
	*p += 2;
}

/* Encode "google.com" -> "\x06google\x03com\x00" in place.  Returns
 * the number of bytes written, or -1 if the name is malformed
 * (empty label, label > 63 bytes, total > 255). */
static int encode_qname(const char *name, uint8_t *out, int cap)
{
	int n = 0;
	const char *p = name;
	while (*p) {
		const char *seg = p;
		while (*p && *p != '.') p++;
		int seglen = (int)(p - seg);
		if (seglen == 0 || seglen > 63) return -1;
		if (n + 1 + seglen + 1 > cap)   return -1;
		out[n++] = (uint8_t)seglen;
		for (int i = 0; i < seglen; i++) out[n++] = (uint8_t)seg[i];
		if (*p == '.') p++;
	}
	out[n++] = 0;	/* root label */
	return n;
}

/* Skip a DNS name in `msg` starting at `off`.  Handles 0xC0 pointer
 * compression by stopping after the pointer byte pair (we don't
 * follow it; callers don't need the decoded name).  Returns the
 * offset just past the name, or -1 on overrun. */
static int skip_name(const uint8_t *msg, int len, int off)
{
	while (off < len) {
		uint8_t b = msg[off];
		if (b == 0) return off + 1;
		if ((b & 0xC0) == 0xC0) {
			if (off + 1 >= len) return -1;
			return off + 2;
		}
		if (b > 63) return -1;
		off += 1 + b;
	}
	return -1;
}

static int fail(const char **err, const char *why)
{
	*err = why;
	return -1;
}

static int udp_bind_any(int fd)
{
	struct t_bind_req breq = { .prim = T_BIND_REQ, .port = 0 };
	struct strbuf bctl = { .maxlen = 0,
	                       .len = sizeof(breq), .buf = &breq };
	if (putmsg(fd, &bctl, NULL, 0) < 0)
		return -1;
	struct t_bind_ack back;
	struct strbuf bcin = { .maxlen = sizeof(back),
	                       .len = 0, .buf = &back };
	int bflags = 0;
	if (getmsg(fd, &bcin, NULL, &bflags) < 0 || back.prim != T_BIND_ACK)
		return -1;
	return 0;
}

/* Does a packet come within 3 seconds?  A signal that the program has
 * a handler for does not end the wait. */
static int reply_comes(int fd)
{
	struct pollfd in = { .fd = fd, .events = POLLIN };
	int n;
	while ((n = poll(&in, 1, 3000)) < 0 && errno == EINTR)
		continue;
	return n > 0;
}

/* Collect A records from a reply.  Header, then the Question
 * (NAME + 4), then ANCOUNT records. */
static int parse_reply(const uint8_t *msg, int len, uint32_t *ips, int max,
		       const char **err)
{
	int rcode   = msg[3] & 0x0F;
	int ancount = (msg[6] << 8) | msg[7];
	if (rcode == 3)
		return fail(err, "no such name");
	if (rcode != 0)
		return fail(err, "DNS server error");

	int off = skip_name(msg, len, DNS_HDR_LEN);
	if (off < 0 || off + 4 > len)
		return fail(err, "malformed DNS reply");
	off += 4;	/* QTYPE + QCLASS */

	int n = 0;
	for (int i = 0; i < ancount && n < max; i++) {
		off = skip_name(msg, len, off);
		if (off < 0 || off + 10 > len) break;
		/* TYPE, CLASS, TTL (4 bytes), RDLENGTH */
		int type  = (msg[off]     << 8) | msg[off + 1];
		int rdlen = (msg[off + 8] << 8) | msg[off + 9];
		off += 10;
		if (off + rdlen > len) break;
		if (type == 1 && rdlen == 4)
			ips[n++] = ((uint32_t)msg[off]     << 24) |
			           ((uint32_t)msg[off + 1] << 16) |
			           ((uint32_t)msg[off + 2] <<  8) |
			            (uint32_t)msg[off + 3];
		off += rdlen;
	}
	return n ? n : fail(err, "no address for that name");
}

int dns_lookup(const char *name, uint32_t *ips, int max, const char **err)
{
	uint8_t pkt[300];
	uint8_t *p = pkt;
	put_u16(&p, DNS_QUERY_ID);
	put_u16(&p, 0x0100);		/* flags: standard query, RD=1 */
	put_u16(&p, 1);			/* qdcount */
	put_u16(&p, 0); put_u16(&p, 0); put_u16(&p, 0);
	int qn = encode_qname(name, p, (int)(sizeof(pkt) - (p - pkt) - 4));
	if (qn <= 1)
		return fail(err, "bad name");
	p += qn;
	put_u16(&p, 1);			/* QTYPE = A */
	put_u16(&p, 1);			/* QCLASS = IN */

	int fd = open("/dev/udp", 2);
	if (fd < 0)
		return fail(err, "cannot open /dev/udp");
	if (udp_bind_any(fd) < 0) {
		close(fd);
		return fail(err, "cannot bind a UDP port");
	}

	struct t_unitdata_req ureq = {
		.prim = T_UNITDATA_REQ,
		.dst_ip = dns_server(fd), .dst_port = DNS_SERVER_PORT,
	};
	int rc = fail(err, "no reply from the DNS server");
	for (int attempt = 0; attempt < 3; attempt++) {
		struct strbuf uctl = { .maxlen = 0,
		                       .len = sizeof(ureq), .buf = &ureq };
		struct strbuf udat = { .maxlen = 0,
		                       .len = (int)(p - pkt), .buf = pkt };
		if (putmsg(fd, &uctl, &udat, 0) < 0) {
			rc = fail(err, "send failed");
			break;
		}
		struct t_unitdata_ind ind;
		uint8_t rbuf[600];
		struct strbuf rctl = { .maxlen = sizeof(ind),
		                       .len = 0, .buf = &ind };
		struct strbuf rdat = { .maxlen = sizeof(rbuf),
		                       .len = 0, .buf = rbuf };
		int rflags = 0;
		if (!reply_comes(fd) || getmsg(fd, &rctl, &rdat, &rflags) < 0)
			continue;	/* ask again */
		if (rdat.len < DNS_HDR_LEN)
			continue;
		rc = parse_reply(rbuf, rdat.len, ips, max, err);
		break;
	}
	close(fd);
	return rc;
}

/* Parse "a.b.c.d" into host-byte-order uint32_t.
 * Returns 0 on success, -1 on bad input. */
static int parse_ipv4(const char *s, uint32_t *out)
{
	uint32_t ip = 0;
	for (int i = 3; i >= 0; i--) {
		if (*s < '0' || *s > '9')
			return -1;
		unsigned octet = 0;
		while (*s >= '0' && *s <= '9')
			octet = octet * 10 + (unsigned)(*s++ - '0');
		if (octet > 255)
			return -1;
		ip |= ((uint32_t)octet << (i * 8));
		if (i > 0) {
			if (*s != '.')
				return -1;
			s++;
		}
	}
	if (*s)
		return -1;	/* "1.2.3.4.example.com" is a name */
	*out = ip;
	return 0;
}

int host_to_ip(const char *s, uint32_t *ip, const char **err)
{
	if (parse_ipv4(s, ip) == 0)
		return 0;
	return dns_lookup(s, ip, 1, err) < 0 ? -1 : 0;
}
