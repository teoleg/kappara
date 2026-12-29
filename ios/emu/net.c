/*
 * ios/emu/net.c -- the network behind kappara's card
 * ==================================================
 *
 * An iPhone app gets no raw network, only sockets.  So this plays a small network with a router,
 * laid out like the one in QEMU:
 *
 *   10.0.2.15   kappara, from our DHCP server
 *   10.0.2.2    the router; its ports are those of the host itself
 *   10.0.2.3    a name server, which asks the host
 *
 * Each connection of kappara ends here and gets a socket of the host.  For TCP that makes this
 * the other end: it confirms what kappara sent once it has a place in a buffer, and keeps what it
 * sent to kappara until that is confirmed.  Someone outside can open a connection only to telnet
 * and FTP, and only after net_let_in(): then sockets of the host wait for them, the doors.
 *
 * One thread does everything.  net_send(), called by the CPUs, only puts a packet into a queue.
 */

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "net.h"

#define NET		0x0a000200u
#define ROUTER		(NET + 2)
#define NAMES		(NET + 3)
#define KAPPARA		(NET + 15)
#define MTU		1500
#define FRAME		(14 + MTU)
#define QUEUE		256
#define TCPS		64
#define FLOWS		64		/* UDP and ping */
#define BUFFER		65536u		/* a power of two */
#define PIECES		32		/* a full buffer has 45 packets, so at most 23 */
#define MSS		(MTU - 40)

static const uint8_t router_mac[6] = { 0x52, 0x55, 10, 0, 2, 2 };
static uint8_t kappara_mac[6];		/* learned from what it sends */

/* ---- from the CPUs to our thread ------------------------------------- */

static struct { uint16_t n; uint8_t b[FRAME]; } queue[QUEUE];
static unsigned  q_head, q_tail;
static pthread_mutex_t q_lock = PTHREAD_MUTEX_INITIALIZER;

/* Where others can come in, and to which port of kappara: telnet, FTP, and FTP's data. */
static const struct { uint16_t outside, inside; } doors[] = {
	{ 2323, 23 }, { 2121, 21 },
	{ 30000, 30000 }, { 30001, 30001 }, { 30002, 30002 }, { 30003, 30003 },
	{ 30004, 30004 }, { 30005, 30005 }, { 30006, 30006 }, { 30007, 30007 },
};
#define DOORS	((int)(sizeof doors / sizeof doors[0]))
/* These with q_lock, for net_let_in() is called by others. */
static int       door[DOORS] = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 };
static unsigned  doors_turn;		/* counts the calls of net_let_in() */
static bool      guests_out;		/* who came in must go */

static int       bell[2] = { -1, -1 };	/* a byte: look at the queue */
static int       stop;
static pthread_t thread;

static void ring(void)
{
	if (write(bell[1], "", 1) < 0) { }	/* full: it will wake up anyway */
}

void net_send(const uint8_t *frame, size_t n)
{
	pthread_mutex_lock(&q_lock);
	bool room = n >= 14 && n <= FRAME && q_tail - q_head < QUEUE;
	if (room) {
		memcpy(queue[q_tail % QUEUE].b, frame, n);
		queue[q_tail % QUEUE].n = (uint16_t)n;
		q_tail++;
	}
	pthread_mutex_unlock(&q_lock);
	if (room) ring();
}

/* ---- numbers in packets ----------------------------------------------- */

static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static uint32_t get32(const uint8_t *p) { return (uint32_t)get16(p) << 16 | get16(p + 2); }
static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put32(uint8_t *p, uint32_t v) { put16(p, v >> 16); put16(p + 2, v); }

static uint32_t sum(uint32_t s, const uint8_t *p, size_t n)
{
	for (; n > 1; n -= 2, p += 2) s += get16(p);
	if (n) s += (uint32_t)p[0] << 8;
	return s;
}

static uint16_t checksum(uint32_t s)
{
	while (s >> 16) s = (s & 0xffff) + (s >> 16);
	return (uint16_t)~s;
}

static int64_t now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* A packet to kappara.  The caller has left 34 bytes in front of the n bytes at p + 34 and
 * has filled those in, but for the checksum at `at` if that is not 0. */
static bool send_ip(uint8_t *p, unsigned protocol, uint32_t from, uint32_t to, size_t n, size_t at)
{
	static uint16_t id;
	uint8_t *ip = p + 14, *data = ip + 20;
	memcpy(p, kappara_mac, 6);
	memcpy(p + 6, router_mac, 6);
	put16(p + 12, 0x0800);
	memset(ip, 0, 20);
	ip[0] = 0x45;
	put16(ip + 2, (uint32_t)n + 20);
	put16(ip + 4, __atomic_fetch_add(&id, 1, __ATOMIC_RELAXED));	/* name threads too */
	ip[8] = 64;
	ip[9] = (uint8_t)protocol;
	put32(ip + 12, from);
	put32(ip + 16, to);
	put16(ip + 10, checksum(sum(0, ip, 20)));
	if (at) {
		put16(data + at, 0);
		uint32_t s = protocol == IPPROTO_ICMP ? 0 : sum(protocol + (uint32_t)n, ip + 12, 8);
		uint16_t c = checksum(sum(s, data, n));
		put16(data + at, protocol == IPPROTO_UDP && !c ? 0xffff : c);
	}
	return net_receive(p, 34 + n);
}

static bool send_udp(uint8_t *p, uint32_t from, unsigned sport, uint32_t to, unsigned dport, size_t n)
{
	uint8_t *u = p + 34;
	put16(u, sport);
	put16(u + 2, dport);
	put16(u + 4, (uint32_t)n + 8);
	return send_ip(p, IPPROTO_UDP, from, to, n + 8, 6);
}

/* ---- sockets of the host ------------------------------------------------ */

static void no_waiting(int fd)
{
	fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
	fcntl(fd, F_SETFD, FD_CLOEXEC);
#ifdef SO_NOSIGPIPE
	int on = 1;
	setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
}

/* A socket that is connected to ip:port, or for TCP is on the way.  -1: no. */
static int dial(int type, int protocol, uint32_t ip, unsigned port)
{
	/* getaddrinfo, because some mobile networks have only IPv6: there iOS makes an IPv6
	 * address of this one that leads to the same machine. */
	char host[16], service[8];
	struct addrinfo want = { .ai_family = AF_UNSPEC, .ai_socktype = type }, *a;
	if (ip == ROUTER) ip = INADDR_LOOPBACK;
	snprintf(host, sizeof host, "%u.%u.%u.%u", ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255);
	snprintf(service, sizeof service, "%u", port);
#ifdef AI_DEFAULT
	want.ai_flags = AI_DEFAULT;
#endif
	if (protocol == IPPROTO_ICMP) want.ai_family = AF_INET;
	if (getaddrinfo(host, service, &want, &a)) return -1;
	int fd = socket(a->ai_family, type, protocol);
	if (fd >= 0) {
		no_waiting(fd);
		if (connect(fd, a->ai_addr, a->ai_addrlen) < 0 && errno != EINPROGRESS) {
			close(fd);
			fd = -1;
		}
	}
	freeaddrinfo(a);
	return fd;
}

/* Somewhere that kappara may send to: a single machine that is not in our small network. */
static bool outside(uint32_t ip)
{
	return ip == ROUTER || ((ip & ~255u) != NET && ip >> 24 && ip >> 24 != 127 && ip >> 28 < 14);
}

/* ---- ARP and DHCP --------------------------------------------------------- */

static void arp(const uint8_t *p, size_t n)
{
	uint8_t r[14 + 28];
	const uint32_t wanted = n < sizeof r ? 0 : get32(p + 38);
	if (n < sizeof r || get16(p + 20) != 1 || (wanted != ROUTER && wanted != NAMES)) return;
	memcpy(r, p + 6, 6);
	memcpy(r + 6, router_mac, 6);
	memcpy(r + 12, p + 12, 8);		/* the same kinds of addresses */
	put16(r + 20, 2);
	memcpy(r + 22, router_mac, 6);
	put32(r + 28, wanted);
	memcpy(r + 32, p + 22, 10);		/* back to whoever asked */
	net_receive(r, sizeof r);
}

static void dhcp(const uint8_t *q, size_t n)
{
	uint8_t p[42 + 300] = { 0 }, *r = p + 42;
	int kind = 0;
	if (n < 240 || q[0] != 1 || get32(q + 236) != 0x63825363) return;
	for (size_t i = 240; i + 2 < n && q[i] != 255; i += q[i] ? 2u + q[i + 1] : 1)
		if (q[i] == 53) kind = q[i + 2];
	if (kind != 1 && kind != 3) return;	/* DISCOVER, REQUEST */
	memcpy(r, q, 28 + 16);			/* the number and who asks */
	r[0] = 2;
	put32(r + 16, KAPPARA);
	put32(r + 20, ROUTER);
	put32(r + 236, 0x63825363);
	const uint8_t options[] = {
		53, 1, kind == 1 ? 2 : 5,	/* OFFER, ACK */
		54, 4, 10, 0, 2, 2,		/* the server */
		51, 4, 0, 1, 0x51, 0x80,	/* for a day */
		1, 4, 255, 255, 255, 0,
		3, 4, 10, 0, 2, 2,
		6, 4, 10, 0, 2, 3,
		255,
	};
	memcpy(r + 240, options, sizeof options);
	send_udp(p, ROUTER, 67, 0xffffffff, 68, 300);
}

/* ---- names ------------------------------------------------------------------ */

/* The host knows how to find a name: by Wi-Fi, mobile network or VPN.  It may take a while, so
 * each question has a thread. */
struct question {
	uint32_t from, to;
	uint16_t port, n;
	uint8_t  q[512];
};
static int asking;			/* atomic: how many threads */

/* The name at p as text.  Returns the first byte after it, or 0. */
static size_t read_name(const struct question *a, size_t p, char *text, size_t room)
{
	size_t n = 0;
	while (p < a->n && a->q[p]) {
		size_t k = a->q[p++];
		if (k > 63 || p + k >= a->n || n + k + 2 > room) return 0;
		for (size_t i = 0; i < k; i++) {
			uint8_t c = a->q[p++];
			if (c <= ' ' || c > '~' || c == '.') return 0;
			text[n++] = (char)c;
		}
		text[n++] = '.';
	}
	text[n ? n - 1 : 0] = 0;
	return p < a->n && n ? p + 1 : 0;
}

static void *find_name(void *arg)
{
	struct question *a = arg;
	uint8_t p[42 + 512 + 16 * 16], *r = p + 42;
	char name[256];
	size_t n = a->n >= 12 && get16(a->q + 4) == 1 ? read_name(a, 12, name, sizeof name) : 0;
	if (n && n + 4 <= a->n && !(a->q[2] & 0x80)) {
		struct addrinfo want = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM }, *all = NULL;
		const bool address = get16(a->q + n) == 1 && get16(a->q + n + 2) == 1;
		int error = address ? getaddrinfo(name, NULL, &want, &all) : 0, found = 0;
		n += 4;
		memcpy(r, a->q, n);
		for (struct addrinfo *i = error ? NULL : all; i && found < 16; i = i->ai_next, found++) {
			put16(r + n, 0xc00c);			/* the same name */
			put32(r + n + 2, 0x00010001);
			put32(r + n + 6, 60);
			put16(r + n + 10, 4);
			memcpy(r + n + 12, &((struct sockaddr_in *)(void *)i->ai_addr)->sin_addr, 4);
			n += 16;
		}
		if (all) freeaddrinfo(all);
		/* An answer; the host could not be asked, or there is no such name. */
		bool failed = error == EAI_AGAIN || error == EAI_FAIL || error == EAI_SYSTEM;
		put16(r + 2, 0x8180u | (error ? failed ? 2 : 3 : 0));
		put16(r + 6, (uint32_t)found);
		put32(r + 8, 0);
		send_udp(p, a->to, 53, a->from, a->port, n);
	}
	free(a);
	__atomic_fetch_sub(&asking, 1, __ATOMIC_SEQ_CST);
	return NULL;
}

static void names(uint32_t from, unsigned port, uint32_t to, const uint8_t *q, size_t n)
{
	pthread_t t;
	struct question *a;
	if (n > sizeof a->q || __atomic_load_n(&asking, __ATOMIC_SEQ_CST) >= 16) return;
	if (!(a = malloc(sizeof *a))) return;
	a->from = from;
	a->to   = to;
	a->port = (uint16_t)port;
	a->n    = (uint16_t)n;
	memcpy(a->q, q, n);
	__atomic_fetch_add(&asking, 1, __ATOMIC_SEQ_CST);
	if (pthread_create(&t, NULL, find_name, a)) {
		free(a);
		__atomic_fetch_sub(&asking, 1, __ATOMIC_SEQ_CST);
		return;
	}
	pthread_detach(t);
}

/* ---- UDP and ping -------------------------------------------------------------- */

static struct flow {
	int      fd;			/* -1: free */
	int      protocol;
	uint32_t from, ip;
	uint16_t port, to;		/* for a ping: its number, 0 */
	int64_t  used;
} flows[FLOWS];

static struct flow *flow(int protocol, uint32_t from, unsigned port, uint32_t ip, unsigned to)
{
	struct flow *f = NULL, *oldest = &flows[0];
	for (int i = 0; i < FLOWS; i++) {
		f = &flows[i];
		if (f->fd >= 0 && f->protocol == protocol && f->from == from && f->port == port
		 && f->ip == ip && f->to == to) break;
		if (f->fd < 0 || (oldest->fd >= 0 && f->used < oldest->used)) oldest = f;
		f = NULL;
	}
	if (!f) {
		int fd = dial(SOCK_DGRAM, protocol, ip, to);
		if (fd < 0) return NULL;
		f = oldest;
		if (f->fd >= 0) close(f->fd);
		*f = (struct flow){ fd, protocol, from, ip, (uint16_t)port, (uint16_t)to, 0 };
	}
	f->used = now_ms();
	return f;
}

/* The answer to one packet, or an error, which UDP does not tell anyone. */
static void flow_answer(struct flow *f)
{
	uint8_t p[34 + 8 + MTU];
	const bool ping = f->protocol == IPPROTO_ICMP;
	uint8_t *at = ping ? p + 34 - 20 : p + 42;
	ssize_t n;
	while ((n = recv(f->fd, at, MTU - 28 + (ping ? 20 : 0), 0)) >= 0) {
		f->used = now_ms();
		if (!ping) {
			send_udp(p, f->ip, f->to, f->from, f->port, (size_t)n);
			continue;
		}
		/* Apple gives the IP header too, Linux does not. */
		uint8_t *icmp = at;
		if (n >= 28 && at[0] >> 4 == 4 && at[9] == IPPROTO_ICMP) icmp += (at[0] & 15) * 4;
		n -= icmp - at;
		if (n < 8 || icmp[0] != 0) continue;		/* only answers */
		if (icmp != at && get16(icmp + 4) != f->port) continue;	/* and there all of them */
		memmove(p + 34, icmp, (size_t)n);
		put16(p + 38, f->port);
		send_ip(p, IPPROTO_ICMP, f->ip, f->from, (size_t)n, 2);
	}
}

static void icmp(uint32_t from, uint32_t to, const uint8_t *q, size_t n)
{
	uint8_t p[34 + MTU];
	if (n < 8 || q[0] != 8 || checksum(sum(0, q, n))) return;
	if (to == ROUTER || to == NAMES) {
		memcpy(p + 34, q, n);
		p[34] = 0;
		send_ip(p, IPPROTO_ICMP, to, from, n, 2);
		return;
	}
	struct flow *f = outside(to) ? flow(IPPROTO_ICMP, from, get16(q + 4), to, 0) : NULL;
	if (f && send(f->fd, q, n, 0) < 0) { }		/* then no answer comes */
}

static void udp(uint32_t from, uint32_t to, const uint8_t *q, size_t n)
{
	if (n < 8 || get16(q + 4) < 8 || get16(q + 4) > n) return;
	const unsigned sport = get16(q), dport = get16(q + 2);
	n = get16(q + 4) - 8u;
	q += 8;
	if (dport == 67) { dhcp(q, n); return; }
	if (to == NAMES && dport == 53) { names(from, sport, to, q, n); return; }
	struct flow *f = outside(to) && dport ? flow(IPPROTO_UDP, from, sport, to, dport) : NULL;
	if (f && send(f->fd, q, n, 0) < 0) { }
}

/* ---- TCP --------------------------------------------------------------------------- */

#define FIN	1
#define SYN	2
#define RST	4
#define ACK	16

/* A pipe: bytes from .. from + n of the stream are in b, at their number modulo its size. */
struct pipe {
	uint32_t from, n;
	uint8_t  b[BUFFER];
};

static struct tcp {
	bool     used, open;		/* open: the host is connected, and kappara was told */
	bool     guest;			/* came in by the door */
	bool     calling;		/* and kappara has not answered yet */
	int      fd;
	uint32_t from, ip;
	uint16_t port, to;
	uint32_t mss;

	/* From kappara.  What is in the pipe is confirmed, and still has to go to the socket. */
	struct pipe in;
	bool     in_end;		/* its FIN has come: nothing follows */
	bool     in_told;		/* and the socket knows */
	uint32_t window;		/* what we last said that fits */
	struct piece {			/* What came before something that is missing is already */
		uint32_t from, n;	/* in its place in the pipe.  In order, with gaps between. */
	} early[PIECES];
	int      earlies;
	bool     fin;			/* its FIN has come early too, */
	uint32_t fin_at;		/* with this number */

	/* To kappara: not confirmed yet.  in.from and out.from count like the numbers on the wire. */
	struct pipe out;
	uint32_t next;			/* what to send next, out.from <= next */
	uint32_t top;			/* and how far that has ever been; a byte that asks does not count */
	uint32_t room;			/* its window, from out.from on */
	bool     out_end;		/* the socket has no more; a FIN follows the pipe */
	bool     out_got;		/* and kappara has confirmed that */
	bool     confirm;		/* say how far we are */
	int      same;			/* how often it said the same number */
	int64_t  again;			/* when to send again what is not confirmed; 0: all is */
	int      tries;
	bool     full;			/* again is about room in the card, not about a loss */
} tcps[TCPS];

static uint32_t in_next(const struct tcp *t) { return t->in.from + t->in.n + t->in_end; }

static uint32_t in_room(const struct tcp *t)
{
	return BUFFER - 1 - t->in.n;		/* 16 bits */
}

static bool send_tcp(struct tcp *t, unsigned flags, uint32_t seq, size_t n)
{
	uint8_t p[34 + 24 + MSS], *h = p + 34;
	size_t head = flags & SYN ? 24 : 20;
	put16(h, t->to);
	put16(h + 2, t->port);
	put32(h + 4, seq);
	put32(h + 8, flags & ACK ? in_next(t) : 0);
	h[12] = (uint8_t)(head / 4 << 4);
	h[13] = (uint8_t)flags;
	t->window = in_room(t);
	put16(h + 14, t->window);
	put32(h + 16, 0);
	if (flags & SYN) put32(h + 20, 2u << 24 | 4u << 16 | MSS);
	for (size_t i = 0; i < n; ) {
		size_t at = (seq + i) % BUFFER, k = BUFFER - at < n - i ? BUFFER - at : n - i;
		memcpy(h + head + i, t->out.b + at, k);
		i += k;
	}
	if (!send_ip(p, IPPROTO_TCP, t->ip, t->from, head + n, 16)) return false;
	t->confirm = false;
	return true;
}

/* No, to a packet that belongs to nothing. */
static void refuse(uint32_t from, uint32_t to, const uint8_t *q, uint32_t n)
{
	uint8_t p[34 + 20] = { 0 }, *h = p + 34;
	if (q[13] & RST) return;
	memcpy(h, q + 2, 2);
	memcpy(h + 2, q, 2);
	if (q[13] & ACK) memcpy(h + 4, q + 8, 4);
	put32(h + 8, get32(q + 4) + n + !!(q[13] & SYN) + (q[13] & FIN));
	h[12] = 5 << 4;
	h[13] = q[13] & ACK ? RST : RST | ACK;
	send_ip(p, IPPROTO_TCP, to, from, 20, 16);
}

static void tcp_free(struct tcp *t)
{
	if (t->used) close(t->fd);
	t->used = false;
}

static void tcp_break(struct tcp *t)
{
	send_tcp(t, RST | ACK, t->next, 0);
	tcp_free(t);
}

/* Send what fits into kappara's window, and a confirmation if one is due.  Its card may have no
 * room for a packet: then go on in a moment. */
static void tcp_send(struct tcp *t)
{
	const uint32_t end = t->out.from + t->out.n;
	bool full = false;
	while (t->next != end) {
		uint32_t sent = t->next - t->out.from, n = end - t->next;
		if (sent >= t->room) break;
		if (n > t->room - sent) n = t->room - sent;
		if (n > t->mss) n = t->mss;
		if ((full = !send_tcp(t, ACK, t->next, n))) break;
		t->next += n;
	}
	if (t->out_end && t->next == end) {
		if (send_tcp(t, ACK | FIN, t->next, 0)) t->next++;
		else full = true;
	}
	if ((int32_t)(t->next - t->top) > 0) t->top = t->next;
	if (t->confirm && !send_tcp(t, ACK, t->top, 0)) full = true;
	t->full = full;
	if (full) { t->again = now_ms() + 2; return; }
	const bool waits = !t->out_got && (t->out.n || t->next != t->out.from);
	if (!waits) t->again = 0;
	else if (!t->again) t->again = now_ms() + (250 << (t->tries < 6 ? t->tries : 6));
}

/* Is all done, in both directions? */
static bool tcp_over(const struct tcp *t)
{
	return t->in_told && t->out_got;
}

/* Between the pipes and the socket. */
static void tcp_socket(struct tcp *t, int events)
{
	if (t->calling) return;
	if (!t->open) {
		int error = 0;
		socklen_t size = sizeof error;
		if (!events) return;
		if (getsockopt(t->fd, SOL_SOCKET, SO_ERROR, &error, &size) < 0 || error) {
			tcp_break(t);
			return;
		}
		if (!(events & POLLOUT)) return;
		t->open = true;
		send_tcp(t, SYN | ACK, t->out.from - 1, 0);
		t->again = now_ms() + 1000;
		return;
	}
	while (t->in.n) {
		uint32_t at = t->in.from % BUFFER, n = BUFFER - at < t->in.n ? BUFFER - at : t->in.n;
#ifdef MSG_NOSIGNAL
		ssize_t k = send(t->fd, t->in.b + at, n, MSG_NOSIGNAL);
#else
		ssize_t k = send(t->fd, t->in.b + at, n, 0);
#endif
		if (k < 0 && errno == EINTR) continue;
		if (k < 0 && errno != EAGAIN && errno != EWOULDBLOCK) { tcp_break(t); return; }
		if (k <= 0) break;
		t->in.from += (uint32_t)k;
		t->in.n    -= (uint32_t)k;
	}
	/* It may have stopped because nothing fitted: tell it that there is room. */
	if (t->window < MSS && in_room(t) >= 2 * MSS && !t->in_end) t->confirm = true;
	if (t->in_end && !t->in.n && !t->in_told) {
		shutdown(t->fd, SHUT_WR);
		t->in_told = true;
	}
	while (events & (POLLIN | POLLHUP | POLLERR) && !t->out_end && t->out.n < BUFFER) {
		uint32_t at = (t->out.from + t->out.n) % BUFFER, n = BUFFER - t->out.n;
		if (n > BUFFER - at) n = BUFFER - at;
		ssize_t k = recv(t->fd, t->out.b + at, n, 0);
		if (k < 0 && errno == EINTR) continue;
		if (k < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
		if (k < 0) { tcp_break(t); return; }
		if (!k) t->out_end = true;
		t->out.n += (uint32_t)k;
	}
	tcp_send(t);
}

/* What the other side says about itself when it opens a connection. */
static void tcp_hello(struct tcp *t, const uint8_t *q, size_t head)
{
	t->mss = 536;
	for (size_t i = 20; i + 1 < head && q[i]; i += q[i] == 1 ? 1 : q[i + 1] < 2 ? head : q[i + 1])
		if (q[i] == 2 && i + 4 <= head) t->mss = get16(q + i + 2);
	if (t->mss < 64)  t->mss = 64;
	if (t->mss > MSS) t->mss = MSS;
	t->in.from = get32(q + 4) + 1;
	t->room    = get16(q + 14);
}

/* A connection between fd and kappara's port; `ip` and `to` are the other end, as kappara sees it. */
static void tcp_begin(struct tcp *t, int fd, uint32_t from, unsigned port, uint32_t ip, unsigned to)
{
	int on = 1;
	setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
	memset(t, 0, offsetof(struct tcp, in));
	t->used = true;
	t->fd   = fd;
	t->from = from;
	t->ip   = ip;
	t->port = (uint16_t)port;
	t->to   = (uint16_t)to;
	t->in.n     = 0;
	t->earlies  = 0;
	t->in_end   = t->in_told = t->fin = t->out_end = t->out_got = t->confirm = false;
	t->out.from = t->next = t->top = (uint32_t)now_ms() * 64 + 1;
	t->out.n    = 0;
	t->room     = 0;
	t->same     = t->tries = 0;
	t->full     = false;
	t->again    = 0;
}

static void tcp_new(uint32_t from, uint32_t to, const uint8_t *q, size_t head, struct tcp *t)
{
	int fd = outside(to) && get16(q + 2) ? dial(SOCK_STREAM, 0, to, get16(q + 2)) : -1;
	if (fd < 0) { refuse(from, to, q, 0); return; }
	tcp_begin(t, fd, from, get16(q), to, get16(q + 2));
	tcp_hello(t, q, head);
}

/* ---- from outside --------------------------------------------------------------- */

static void call_kappara(struct tcp *t)
{
	send_tcp(t, SYN, t->out.from - 1, 0);
	t->again = now_ms() + 1000;
}

static void let_in(int fd, uint32_t ip, unsigned port)
{
	static unsigned number;
	struct tcp *t = NULL;
	for (int i = 0; i < TCPS && !t; i++) if (!tcps[i].used) t = &tcps[i];
	if (!t) { close(fd); return; }
	no_waiting(fd);
	/* A laptop that is closed or leaves the Wi-Fi says nothing.  Ask after 30 seconds of
	 * silence, and give it up after 30 more, so that its terminal gets free. */
	const int on = 1, idle = 30, every = 10, times = 3;
	setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof on);
#ifdef TCP_KEEPIDLE
	setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof idle);
#else
	setsockopt(fd, IPPROTO_TCP, TCP_KEEPALIVE, &idle, sizeof idle);		/* Apple's name */
#endif
	setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &every, sizeof every);
	setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &times, sizeof times);
	/* kappara sees the real address, but not one that would be in its own network. */
	tcp_begin(t, fd, KAPPARA, port, outside(ip) ? ip : ROUTER, 49152 + number++ % 16384);
	t->guest = t->calling = true;
	call_kappara(t);
}

int net_let_in(uint32_t ip)
{
	int on = 1, wrong = 0;
	pthread_mutex_lock(&q_lock);
	for (int i = 0; i < DOORS; i++) {	/* all of them first, for they hold the ports */
		if (door[i] >= 0) {
			shutdown(door[i], SHUT_RDWR);	/* poll() in our thread still has it */
			close(door[i]);
		}
		door[i] = -1;
	}
	for (int i = 0; ip && !wrong && i < DOORS; i++) {
		struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(doors[i].outside),
		                         .sin_addr.s_addr = htonl(ip) };
		int fd = socket(AF_INET, SOCK_STREAM, 0);
		if (fd >= 0) {
			no_waiting(fd);
			setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
		}
		if (fd >= 0 && !bind(fd, (struct sockaddr *)&a, sizeof a) && !listen(fd, 4)) {
			door[i] = fd;
			continue;
		}
		if (fd >= 0) close(fd);
		if (i == 0) wrong = -1;		/* without telnet not the others either */
	}
	doors_turn++;
	guests_out = !ip || wrong;
	if (bell[1] >= 0) ring();
	pthread_mutex_unlock(&q_lock);
	return wrong;
}

static void guests_leave(void)
{
	pthread_mutex_lock(&q_lock);
	const bool out = guests_out;
	guests_out = false;
	pthread_mutex_unlock(&q_lock);
	for (int i = 0; out && i < TCPS; i++)
		if (tcps[i].used && tcps[i].guest) tcp_break(&tcps[i]);
}

/* poll() says something about door i, as it was in that turn. */
static void at_door(int i, unsigned turn, int events)
{
	int fds[8], n = 0;
	struct sockaddr_in who[8];
	pthread_mutex_lock(&q_lock);
	if (turn == doors_turn && events & POLLIN) {
		for (; n < 8; n++) {
			socklen_t size = sizeof who[n];
			if ((fds[n] = accept(door[i], (struct sockaddr *)&who[n], &size)) < 0) break;
		}
	} else if (turn == doors_turn && door[i] >= 0) {	/* iOS took it away while the app slept */
		close(door[i]);
		door[i] = -1;
	}
	pthread_mutex_unlock(&q_lock);
	for (int k = 0; k < n; k++) let_in(fds[k], ntohl(who[k].sin_addr.s_addr), doors[i].inside);
}

static void tcp_keep(struct tcp *t, uint32_t seq, const uint8_t *data, uint32_t n)
{
	for (uint32_t i = 0; i < n; i++) t->in.b[(seq + i) % BUFFER] = data[i];
}

/* Something is missing before this.  All of it must be kept: the sender counts our answers, and
 * takes each for a packet that has arrived.  When we threw some away, Linux no longer believed the
 * answers and waited for its clock, which goes slower each time. */
static void tcp_early(struct tcp *t, uint32_t seq, const uint8_t *data, uint32_t n)
{
	const uint32_t base = in_next(t);
	struct piece *p = t->early;
	uint32_t from = seq - base, end = from + n;
	int first = 0, last;
	while (first < t->earlies && p[first].from - base + p[first].n < from) first++;
	for (last = first; last < t->earlies && p[last].from - base <= end; last++) {	/* they touch */
		const uint32_t f = p[last].from - base, e = f + p[last].n;
		if (f < from) from = f;
		if (e > end)  end  = e;
	}
	if (first == last && t->earlies == PIECES) return;
	memmove(&p[first + 1], &p[last], (size_t)(t->earlies - last) * sizeof *p);
	t->earlies += 1 - (last - first);
	p[first] = (struct piece){ base + from, end - from };
	tcp_keep(t, seq, data, n);
}

/* What was missing has come: take what follows it. */
static void tcp_closed_gap(struct tcp *t)
{
	int i = 0;
	for (; i < t->earlies; i++) {
		const uint32_t gap = t->early[i].from - in_next(t);
		if (gap - 1 < BUFFER) break;
		if (t->early[i].n > 0 - gap) t->in.n += t->early[i].n + gap;
	}
	t->earlies -= i;
	memmove(t->early, t->early + i, (size_t)t->earlies * sizeof t->early[0]);
	if (t->fin && t->fin_at == in_next(t)) t->in_end = true;
}

static void tcp(uint32_t from, uint32_t to, const uint8_t *q, size_t size)
{
	const size_t head = size < 20 ? 0 : (size_t)(q[12] >> 4) * 4;
	if (head < 20 || head > size) return;
	const unsigned flags = q[13];
	uint32_t seq = get32(q + 4), ack = get32(q + 8), n = (uint32_t)(size - head);
	const uint8_t *data = q + head;
	struct tcp *t = NULL, *unused = NULL;
	for (int i = 0; i < TCPS && !t; i++) {
		if (!tcps[i].used) unused = &tcps[i];
		else if (tcps[i].port == get16(q) && tcps[i].to == get16(q + 2)
		      && tcps[i].ip == to && tcps[i].from == from) t = &tcps[i];
	}
	if (flags & RST) {
		if (t && (t->calling ? ack == t->out.from : seq - t->in.from <= BUFFER)) tcp_free(t);
		return;
	}
	if (t && t->guest && (flags & (SYN | ACK)) == (SYN | ACK) && ack - t->out.from <= t->out.n) {
		if (t->calling) {			/* kappara takes the call */
			if (ack != t->out.from) return;
			tcp_hello(t, q, head);
			t->calling = false;
			t->open    = true;
			t->again   = 0;
			t->tries   = 0;
		}
		t->confirm = true;
		tcp_socket(t, POLLIN);
		return;
	}
	if (flags & SYN) {
		/* The same again: our answer was lost, or the host is not connected yet. */
		if (t && seq + 1 == t->in.from && !(flags & ACK)) {
			if (t->open) send_tcp(t, SYN | ACK, t->out.from - 1, 0);
			return;
		}
		if (t) tcp_free(t);
		else   t = unused;
		if (t && !(flags & ACK)) tcp_new(from, to, q, head, t);
		else refuse(from, to, q, n);
		return;
	}
	if (!t || !(flags & ACK) || !t->open) {
		if (!t) refuse(from, to, q, n);
		return;
	}

	/* What it has got: numbers from out.from to next. */
	const uint32_t sent = t->next - t->out.from, got = ack - t->out.from;
	const uint32_t room = get16(q + 14);
	if (got && got <= t->out.n + t->out_end) {	/* also if next went back */
		t->tries = 0;
		t->again = 0;
		t->same  = 0;
		if (got > sent) t->next = ack;
		if ((int32_t)(t->next - t->top) > 0) t->top = t->next;	/* it took the byte that asked */
		const uint32_t bytes = got < t->out.n ? got : t->out.n;
		if (got > bytes) t->out_got = true;
		t->out.from += bytes;
		t->out.n    -= bytes;
	} else if (!got && sent && !n && !(flags & FIN) && room == t->room && ++t->same == 3) {
		t->next = t->out.from;			/* one is missing: all of it again */
	}
	t->room = room;
	if (!room && t->tries > 6) t->tries = 6;	/* full, but alive */
	if (!sent && !got) t->again = 0;		/* our SYN has arrived */

	/* What it sent.  A segment without data, one byte back, asks whether there is room again: our
	 * word about that may have been lost.  Linux and BSD ask so; kappara asks with a byte of data
	 * (ADR-0013).  Only this one empty segment gets an answer, so two sides cannot answer each
	 * other for ever. */
	if (n || flags & FIN || seq + 1 == in_next(t)) t->confirm = true;
	const uint32_t skip = in_next(t) - seq, gap = seq - in_next(t);
	if (!t->in_end && skip <= n) {
		const uint32_t fits = in_room(t);
		bool all = true;
		n    -= skip;
		data += skip;
		if (n > fits) { n = fits; all = false; }
		tcp_keep(t, in_next(t), data, n);
		t->in.n += n;
		if (flags & FIN && all) t->in_end = true;
		else tcp_closed_gap(t);
	} else if (!t->in_end && (n || flags & FIN) && gap < BUFFER && gap + n <= in_room(t)) {
		if (n) tcp_early(t, seq, data, n);
		if (flags & FIN) {
			t->fin    = true;
			t->fin_at = seq + n;
		}
		/* At once and without data, for only such an answer counts.  After three the sender
		 * sends what is missing. */
		send_tcp(t, ACK, t->top, 0);
	}
	tcp_socket(t, 0);
	if (t->used && tcp_over(t)) tcp_free(t);
}

/* Something was not confirmed in time.  Also asks a full receiver whether it has room now. */
static void tcp_late(struct tcp *t)
{
	if (t->full) { t->again = 0; tcp_send(t); return; }
	if (++t->tries > 12) { tcp_break(t); return; }
	if (t->calling) { call_kappara(t); return; }
	t->again = 0;
	t->same  = 0;
	if (t->next == t->out.from && !t->out.n && !t->out_end) {	/* the answer to its SYN */
		send_tcp(t, SYN | ACK, t->out.from - 1, 0);
		t->again = now_ms() + 1000;
		return;
	}
	t->next = t->out.from;
	if (!t->room) {
		/* It is full: ask with one byte.  That byte is beyond its window and does not count as
		 * sent.  With top one higher, our segments without data would have a number that Linux
		 * and BSD do not accept, and they throw away what such a segment confirms (ADR-0016). */
		const uint32_t top = t->top;
		t->room = 1;
		tcp_send(t);
		t->room = 0;
		t->next = t->out.from;
		t->top  = top;
	} else {
		tcp_send(t);
	}
}

/* ---- the thread ------------------------------------------------------------------------ */

static void packet(const uint8_t *p, size_t n)
{
	if (p[6] & 1) return;
	memcpy(kappara_mac, p + 6, 6);
	if (get16(p + 12) == 0x0806) { arp(p, n); return; }
	if (get16(p + 12) != 0x0800 || n < 34) return;
	const uint8_t *ip = p + 14;
	const size_t head = (size_t)(ip[0] & 15) * 4, all = get16(ip + 2);
	if (ip[0] >> 4 != 4 || head < 20 || all < head || all > n - 14) return;
	if (get16(ip + 6) & 0x3fff) return;		/* a piece of a packet */
	if (checksum(sum(0, ip, head))) return;
	const uint32_t from = get32(ip + 12), to = get32(ip + 16);
	const uint8_t *data = ip + head;
	n = all - head;
	if (ip[9] == IPPROTO_ICMP) { icmp(from, to, data, n); return; }
	uint32_t s = sum(ip[9] + (uint32_t)n, ip + 12, 8);
	if (ip[9] == IPPROTO_UDP && n >= 8 && (!get16(data + 6) || !checksum(sum(s, data, n))))
		udp(from, to, data, n);
	if (ip[9] == IPPROTO_TCP && !checksum(sum(s, data, n))) tcp(from, to, data, n);
}

static void *run(void *unused)
{
	(void)unused;
	struct pollfd fds[1 + DOORS + TCPS + FLOWS];
	void *whose[1 + DOORS + TCPS + FLOWS];
	while (!__atomic_load_n(&stop, __ATOMIC_SEQ_CST)) {
		nfds_t n = 1 + DOORS, tcp_end;
		int64_t next = now_ms() + 60000;
		guests_leave();
		fds[0] = (struct pollfd){ bell[0], POLLIN, 0 };
		pthread_mutex_lock(&q_lock);
		const unsigned turn = doors_turn;
		for (int i = 0; i < DOORS; i++) fds[1 + i] = (struct pollfd){ door[i], POLLIN, 0 };
		pthread_mutex_unlock(&q_lock);
		for (int i = 0; i < TCPS; i++) {
			struct tcp *t = &tcps[i];
			if (!t->used) continue;
			if (t->again && t->again < next) next = t->again;
			int events = t->calling ? 0 : !t->open || t->in.n ? POLLOUT : 0;
			if (t->open && !t->out_end && t->out.n < BUFFER) events |= POLLIN;
			/* With nothing to ask for, poll would still say again and again that
			 * the other side is gone. */
			fds[n] = (struct pollfd){ events ? t->fd : -1, (short)events, 0 };
			whose[n++] = t;
		}
		tcp_end = n;
		for (int i = 0; i < FLOWS; i++) {
			if (flows[i].fd < 0) continue;
			fds[n] = (struct pollfd){ flows[i].fd, POLLIN, 0 };
			whose[n++] = &flows[i];
		}
		int64_t wait = next - now_ms();
		if (poll(fds, n, wait < 0 ? 0 : (int)wait) < 0) continue;

		for (int i = 0; i < DOORS; i++)
			if (fds[1 + i].revents) at_door(i, turn, fds[1 + i].revents);
		for (nfds_t i = 1 + DOORS; i < n; i++) {
			if (!fds[i].revents) continue;
			if (i >= tcp_end) { flow_answer(whose[i]); continue; }
			struct tcp *t = whose[i];
			tcp_socket(t, fds[i].revents);
			if (t->used && tcp_over(t)) tcp_free(t);
		}
		if (fds[0].revents) {
			char rings[64];
			while (read(bell[0], rings, sizeof rings) == sizeof rings) { }
		}
		for (;;) {
			uint8_t p[FRAME];
			size_t size = 0;
			pthread_mutex_lock(&q_lock);
			if (q_head != q_tail) {
				size = queue[q_head % QUEUE].n;
				memcpy(p, queue[q_head % QUEUE].b, size);
				q_head++;
			}
			pthread_mutex_unlock(&q_lock);
			if (!size) break;
			packet(p, size);
		}
		const int64_t now = now_ms();
		for (int i = 0; i < TCPS; i++)
			if (tcps[i].used && tcps[i].again && tcps[i].again <= now) tcp_late(&tcps[i]);
		for (int i = 0; i < FLOWS; i++) {
			if (flows[i].fd < 0 || now - flows[i].used < 60000) continue;
			close(flows[i].fd);
			flows[i].fd = -1;
		}
	}
	return NULL;
}

static void no_bell(void)
{
	pthread_mutex_lock(&q_lock);
	close(bell[0]);
	close(bell[1]);
	bell[0] = bell[1] = -1;
	pthread_mutex_unlock(&q_lock);
}

int net_start(void)
{
	stop = 0;
	q_head = q_tail = 0;
	for (int i = 0; i < FLOWS; i++) flows[i].fd = -1;
	int both[2];
	if (pipe(both) < 0) return -1;
	no_waiting(both[0]);
	no_waiting(both[1]);
	pthread_mutex_lock(&q_lock);
	bell[0] = both[0];
	bell[1] = both[1];
	pthread_mutex_unlock(&q_lock);
	if (!pthread_create(&thread, NULL, run, NULL)) return 0;
	no_bell();
	return -1;
}

void net_stop(void)
{
	__atomic_store_n(&stop, 1, __ATOMIC_SEQ_CST);
	ring();
	pthread_join(thread, NULL);
	for (int i = 0; i < TCPS; i++) tcp_free(&tcps[i]);
	for (int i = 0; i < FLOWS; i++) if (flows[i].fd >= 0) close(flows[i].fd);
	no_bell();
}
