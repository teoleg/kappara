/*
 * cmd/ping.c -- send ICMP echo requests via /dev/icmp
 *
 * Usage:  ping [host] [count]
 *   host   IPv4 address or name (default: 127.0.0.1)
 *   count  number of pings (default: 4)
 *
 * Protocol: write struct icmp_ping_req to /dev/icmp,
 *           read  struct icmp_ping_rep back.
 */

#include <netdb.h>
#include <stdint.h>
#include <stdio.h>
#include <stropts.h>
#include <unistd.h>
#include "kappara/net/icmp.h"

static int do_ping(int fd, uint32_t dst_ip, uint16_t seq)
{
	struct icmp_ping_req req;
	req.dst_ip = dst_ip;
	req.seq    = seq;
	req._pad   = 0;

	if (write(fd, &req, sizeof(req)) != (ssize_t)sizeof(req)) {
		puts("ping: write failed");
		return -1;
	}

	struct icmp_ping_rep rep;
	ssize_t n = read(fd, &rep, sizeof(rep));
	if (n < (ssize_t)sizeof(rep)) {
		puts("ping: no reply (timeout)");
		return -1;
	}

	uint32_t s = rep.src_ip;
	printf("PONG from %u.%u.%u.%u: seq=%u rtt=%dms\n",
	       (s >> 24) & 0xff, (s >> 16) & 0xff,
	       (s >>  8) & 0xff,  s        & 0xff,
	       (unsigned)rep.seq, (int)rep.rtt_ms);
	return 0;
}

int main(int argc, char **argv)
{
	uint32_t dst = 0x7f000001u;	/* 127.0.0.1 */
	int count = 4;

	if (argc >= 2) {
		const char *err;
		if (host_to_ip(argv[1], &dst, &err) < 0) {
			printf("ping: %s: %s\n", argv[1], err);
			return 1;
		}
	}
	if (argc >= 3) {
		int c = 0;
		const char *p = argv[2];
		while (*p >= '0' && *p <= '9')
			c = c * 10 + (*p++ - '0');
		if (c > 0 && c <= 64)
			count = c;
	}

	int fd = open("/dev/icmp", 2);	/* O_RDWR */
	if (fd < 0) {
		puts("ping: cannot open /dev/icmp");
		return 1;
	}

	/* 3 s reply timeout.  Without this a single lost echo (e.g. the
	 * first packet dropped on an ARP-cache miss) parks the read
	 * forever -- the "no reply (timeout)" branch below could never
	 * actually fire before I_SRDTMO existed. */
	ioctl(fd, I_SRDTMO, 3000);

	uint32_t s = dst;
	printf("PING %u.%u.%u.%u\n",
	       (s >> 24) & 0xff, (s >> 16) & 0xff,
	       (s >>  8) & 0xff,  s        & 0xff);

	int ok = 0, fail = 0;
	for (int i = 0; i < count; i++) {
		if (do_ping(fd, dst, (uint16_t)(i + 1)) == 0)
			ok++;
		else
			fail++;
	}

	printf("%d transmitted, %d received\n", count, ok);
	close(fd);
	return (fail > 0) ? 1 : 0;
}
