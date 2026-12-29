/*
 * tools/test-net.c -- does the network of the iPhone app work (ios/emu/net.c)?
 *
 * Linux takes kappara's place: a network of its own, whose only card leads to net.c.  So another
 * TCP than kappara's checks it, with much data, lost packets and slow readers.  Each network
 * belongs to a thread: the servers here are in the normal one, the clients in the new one.
 * Needs root.
 */

#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/if_tun.h>
#include <net/if.h>
#include <net/route.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "../ios/emu/net.h"

#define ROUTER	0x0a000202u
#define BIG	(24u << 20)
#define FULL	(256u << 10)		/* much more than a TCP sends before anything is confirmed */

static int card;
static unsigned lose;			/* so many of 1000 packets, each way */
static int bad;

#define CHECK(what, ok) do { \
	int fine = (ok); \
	printf("%-52s %s\n", what, fine ? "ok" : "WRONG"); \
	if (!fine) bad++; \
} while (0)

static bool lost(void)
{
	static unsigned x = 1;
	unsigned y = __atomic_add_fetch(&x, 1, __ATOMIC_RELAXED) * 2654435761u;
	y ^= y >> 15; y *= 2246822519u; y ^= y >> 13;
	return y % 1000 < __atomic_load_n(&lose, __ATOMIC_RELAXED);
}

/* Linux knows nothing of the connection with this port: order() makes its packets. */
#define ODD	999
static struct {
	uint32_t start, ack;
	size_t   n;
	char     data[64];
} odd;
static pthread_mutex_t odd_lock = PTHREAD_MUTEX_INITIALIZER;

static uint32_t get(const uint8_t *p, int n) { return n ? get(p, n - 1) << 8 | p[n - 1] : 0; }

static bool for_odd(const uint8_t *p)
{
	const uint8_t *h = p + 34;
	if (get(p + 12, 2) != 0x0800 || p[23] != IPPROTO_TCP || get(h + 2, 2) != ODD) return false;
	const size_t head = (size_t)(h[12] >> 4) * 4, n = get(p + 16, 2) - 20 - head;
	pthread_mutex_lock(&odd_lock);
	const uint32_t at = get(h + 4, 4) - odd.start;
	if (h[13] & TH_SYN) odd.start = get(h + 4, 4) + 1;
	else if (n && at == odd.n && n <= sizeof odd.data - at) {
		memcpy(odd.data + at, h + head, n);
		odd.n += n;
	}
	odd.ack = get(h + 8, 4);
	pthread_mutex_unlock(&odd_lock);
	return true;
}

/* The router had no room and said so.  Its word that it has room again gets lost, once.  Linux
 * then asks, with a segment without data one byte back, and has to get an answer. */
static bool no_word;

static bool word_lost(const uint8_t *p)
{
	static uint32_t before = 1;
	if (get(p + 12, 2) != 0x0800 || p[23] != IPPROTO_TCP) return false;
	const uint32_t room = p[34 + 13] & (TH_SYN | TH_RST) ? 1 : get(p + 34 + 14, 2);
	const bool again = !before && room;
	before = room;
	return again && __atomic_exchange_n(&no_word, false, __ATOMIC_RELAXED);
}

bool net_receive(const uint8_t *frame, size_t n)
{
	return for_odd(frame) || word_lost(frame) || lost() || write(card, frame, n) == (ssize_t)n;
}

static uint8_t mac[6];

static void *from_card(void *unused)
{
	uint8_t p[2000];
	ssize_t n;
	while ((n = read(card, p, sizeof p)) > 0) {
		memcpy(mac, p + 6, 6);
		if (!lost()) net_send(p, (size_t)n);
	}
	return unused;
}

static double seconds(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}

static uint8_t byte(size_t i) { return (uint8_t)(i * 31 + (i >> 11) * 7 + (i >> 20)); }

/* ---- servers ----------------------------------------------------------- */

enum { GIVE = 7101, TAKE, ECHO, SLOW, BREAK, UDP };

static void put_all(int fd, size_t n)
{
	uint8_t b[8192];
	for (size_t i = 0; i < n; ) {
		size_t k = n - i < sizeof b ? n - i : sizeof b;
		for (size_t j = 0; j < k; j++) b[j] = byte(i + j);
		for (size_t j = 0; j < k; ) {
			ssize_t w = send(fd, b + j, k - j, MSG_NOSIGNAL);
			if (w <= 0) return;
			j += (size_t)w;
		}
		i += k;
	}
}

/* How many right bytes come before the end, or -1. */
static long take_all(int fd)
{
	uint8_t b[8192];
	long all = 0;
	ssize_t n;
	while ((n = recv(fd, b, sizeof b, 0)) > 0)
		for (ssize_t i = 0; i < n; i++) if (b[i] != byte((size_t)all++)) return -1;
	return n < 0 ? -1 : all;
}

static void *serve_one(void *arg)
{
	int fd = (int)(intptr_t)arg, on;
	struct sockaddr_in me;
	socklen_t size = sizeof me;
	uint8_t b[4096];
	getsockname(fd, (void *)&me, &size);
	switch (ntohs(me.sin_port)) {
	case GIVE:
		put_all(fd, BIG);
		break;
	case SLOW:
		sleep(2);		/* fall through */
	case TAKE: {
		long n = take_all(fd);
		send(fd, &n, sizeof n, MSG_NOSIGNAL);
		break; }
	case ECHO:
		for (ssize_t n; (n = recv(fd, b, sizeof b, 0)) > 0; ) send(fd, b, (size_t)n, MSG_NOSIGNAL);
		break;
	case BREAK:
		on = (int)recv(fd, b, 1, 0);
		setsockopt(fd, SOL_SOCKET, SO_LINGER, &(struct linger){ on, 0 }, sizeof(struct linger));
		break;
	}
	close(fd);
	return NULL;
}

static void *serve(void *arg)
{
	for (;;) {
		pthread_t t;
		int fd = accept((int)(intptr_t)arg, NULL, NULL);
		if (fd < 0) return NULL;
		pthread_create(&t, NULL, serve_one, (void *)(intptr_t)fd);
		pthread_detach(t);
	}
}

static void *serve_udp(void *arg)
{
	uint8_t b[2000];
	struct sockaddr_in a;
	for (;;) {
		socklen_t size = sizeof a;
		ssize_t n = recvfrom((int)(intptr_t)arg, b, sizeof b, 0, (void *)&a, &size);
		if (n > 0) sendto((int)(intptr_t)arg, b, (size_t)n, 0, (void *)&a, size);
	}
	return NULL;
}

static void servers(void)
{
	for (int port = GIVE; port <= UDP; port++) {
		int on = 1, fd = socket(AF_INET, port == UDP ? SOCK_DGRAM : SOCK_STREAM, 0);
		struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port),
		                         .sin_addr = { htonl(INADDR_LOOPBACK) } };
		pthread_t t;
		setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
		if (bind(fd, (void *)&a, sizeof a) || (port != UDP && listen(fd, 100))) {
			perror("test-net: bind");
			exit(1);
		}
		pthread_create(&t, NULL, port == UDP ? serve_udp : serve, (void *)(intptr_t)fd);
	}
}

/* The clients' side has these servers: what comes in from outside gets there.  FTP's port gives back
 * what it gets, and nobody is at telnet's. */
static void *serve_inside(void *unused)
{
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(21) }, who;
	socklen_t size = sizeof who;
	uint8_t b[4096];
	if (bind(fd, (void *)&a, sizeof a) || listen(fd, 100)) { perror("test-net: 21"); exit(1); }
	for (int c; (c = accept(fd, (void *)&who, &size)) >= 0; close(c)) {
		for (ssize_t n; (n = recv(c, b, sizeof b, 0)) > 0; ) send(c, b, (size_t)n, MSG_NOSIGNAL);
		size = sizeof who;
	}
	return unused;
}

/* The first of FTP's data ports reads nothing for a second, so it has no room and the router asks
 * it with a byte.  Then it sends, and only after that it reads. */
static void *serve_full(void *unused)
{
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(30000) };
	if (bind(fd, (void *)&a, sizeof a) || listen(fd, 100)) { perror("test-net: 30000"); exit(1); }
	for (int c; (c = accept(fd, NULL, NULL)) >= 0; close(c)) {
		sleep(1);
		put_all(c, FULL);
		take_all(c);
	}
	return unused;
}

/* ---- clients ------------------------------------------------------------- */

static int call(int type, int protocol, uint32_t ip, unsigned port)
{
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port),
	                         .sin_addr = { htonl(ip) } };
	struct timeval wait = { 20, 0 };
	int fd = socket(AF_INET, type, protocol);
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &wait, sizeof wait);
	if (connect(fd, (void *)&a, sizeof a) == 0) return fd;
	close(fd);
	return -1;
}

static bool give(unsigned port, size_t n)
{
	long got = -2;
	int fd = call(SOCK_STREAM, 0, ROUTER, port);
	if (fd < 0) return false;
	put_all(fd, n);
	shutdown(fd, SHUT_WR);
	bool ok = recv(fd, &got, sizeof got, MSG_WAITALL) == sizeof got && got == (long)n;
	ok = ok && recv(fd, &got, 1, 0) == 0;
	close(fd);
	return ok;
}

static bool take(unsigned wait)
{
	int fd = call(SOCK_STREAM, 0, ROUTER, GIVE);
	if (fd < 0) return false;
	sleep(wait);
	bool ok = take_all(fd) == BIG;
	close(fd);
	return ok;
}

struct pair { int fd; size_t n; };
static void *giver(void *arg)
{
	struct pair *p = arg;
	put_all(p->fd, p->n);
	shutdown(p->fd, SHUT_WR);
	return NULL;
}

static bool echo_at(uint32_t ip, unsigned port, size_t n)
{
	struct pair p = { call(SOCK_STREAM, 0, ip, port), n };
	pthread_t t;
	if (p.fd < 0) return false;
	pthread_create(&t, NULL, giver, &p);
	bool ok = take_all(p.fd) == (long)n;
	pthread_join(t, NULL);
	close(p.fd);
	return ok;
}

static bool echo(size_t n) { return echo_at(ROUTER, ECHO, n); }

/* A full kappara still sends, and the router has to confirm that with a number that kappara
 * accepts.  After its byte that asked for room its number was one too high, and Linux throws
 * such a segment away with what it confirms (ADR-0016).  Then nothing comes for 5 seconds. */
static bool full(uint32_t ip)
{
	struct pair p = { call(SOCK_STREAM, 0, ip, 30000), 2 * FULL };
	struct timeval wait = { 5, 0 };
	pthread_t t;
	if (p.fd < 0) return false;
	setsockopt(p.fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
	pthread_create(&t, NULL, giver, &p);
	bool ok = take_all(p.fd) == (long)FULL;
	if (!ok) shutdown(p.fd, SHUT_RDWR);		/* so that the giver ends */
	pthread_join(t, NULL);
	close(p.fd);
	return ok;
}

static void *echoes(void *arg)
{
	for (int i = 0; i < 25; i++) if (!echo(3000)) return NULL;
	return arg;
}

static bool many(void)
{
	pthread_t t[20];
	bool ok = true;
	for (int i = 0; i < 20; i++) pthread_create(&t[i], NULL, echoes, &t[i]);
	for (int i = 0; i < 20; i++) { void *r; pthread_join(t[i], &r); ok = ok && r; }
	return ok;
}

static bool broken(void)
{
	char c = 1;
	int fd = call(SOCK_STREAM, 0, ROUTER, BREAK);
	if (fd < 0 || send(fd, &c, 1, 0) != 1) return false;
	bool ok = recv(fd, &c, 1, 0) < 0 && errno == ECONNRESET;
	close(fd);
	return ok;
}

static bool refused(void)
{
	return call(SOCK_STREAM, 0, ROUTER, 7999) < 0 && errno == ECONNREFUSED;
}

static bool udp(size_t n)
{
	uint8_t b[2000], c[2000];
	int fd = call(SOCK_DGRAM, 0, ROUTER, UDP);
	for (size_t i = 0; i < n; i++) b[i] = byte(i);
	bool ok = send(fd, b, n, 0) == (ssize_t)n && recv(fd, c, sizeof c, 0) == (ssize_t)n
	       && !memcmp(b, c, n);
	close(fd);
	return ok;
}

static bool ping(void)
{
	uint8_t p[8 + 56] = { 8, 0, 0, 0, 0x12, 0x34, 0, 1 }, r[200];
	uint32_t s = 0;
	int fd = call(SOCK_RAW, IPPROTO_ICMP, ROUTER, 0);
	for (size_t i = 0; i < sizeof p; i += 2) s += (uint32_t)p[i] << 8 | p[i + 1];
	s = (s & 0xffff) + (s >> 16);
	p[2] = (uint8_t)(~s >> 8);
	p[3] = (uint8_t)~s;
	bool ok = send(fd, p, sizeof p, 0) == sizeof p && recv(fd, r, sizeof r, 0) == 20 + sizeof p
	       && r[20] == 0 && !memcmp(r + 24, p + 4, sizeof p - 4);
	close(fd);
	return ok;
}

/* Asks for the address of a name.  Returns the error in the answer, or -1; 0 with *ip. */
static int ask(const char *name, uint32_t *ip)
{
	uint8_t q[300] = { 0xab, 0xcd, 1, 0, 0, 1 }, r[600];
	size_t n = 12;
	int fd = call(SOCK_DGRAM, 0, ROUTER + 1, 53);
	while (*name) {
		size_t k = strcspn(name, ".");
		q[n++] = (uint8_t)k;
		memcpy(q + n, name, k);
		n += k;
		name += k + (name[k] == '.');
	}
	q[n + 2] = q[n + 4] = 1;
	n += 5;
	ssize_t got = send(fd, q, n, 0) == (ssize_t)n ? recv(fd, r, sizeof r, 0) : -1;
	close(fd);
	if (got < (ssize_t)n || r[0] != 0xab || r[1] != 0xcd || !(r[2] & 0x80)) return -1;
	if (r[7] && got >= (ssize_t)n + 16) {
		memcpy(ip, r + n + 12, 4);
		*ip = ntohl(*ip);
	}
	return r[3] & 15;
}

static void put(uint8_t *p, uint32_t v, int n) { while (n--) { p[n] = (uint8_t)v; v >>= 8; } }

static void check(uint8_t *at, uint32_t s, const uint8_t *p, size_t n)
{
	for (size_t i = 0; i < n; i++) s += i & 1 ? p[i] : (uint32_t)p[i] << 8;
	while (s >> 16) s = (s & 0xffff) + (s >> 16);
	put(at, ~s, 2);
}

static void odd_send(unsigned flags, uint32_t seq, const char *data, size_t n)
{
	uint8_t p[14 + 40 + 64] = { 0 }, *ip = p + 14, *h = ip + 20;
	memcpy(p + 6, mac, 6);
	put(p + 12, 0x0800, 2);
	ip[0] = 0x45;
	put(ip + 2, 40 + (uint32_t)n, 2);
	ip[8] = 64;
	ip[9] = IPPROTO_TCP;
	put(ip + 12, 0x0a00020f, 4);
	put(ip + 16, ROUTER, 4);
	check(ip + 10, 0, ip, 20);
	put(h, ODD, 2);
	put(h + 2, ECHO, 2);
	put(h + 4, seq, 4);
	pthread_mutex_lock(&odd_lock);
	if (flags & TH_ACK) put(h + 8, odd.start, 4);
	odd.ack = 0;
	pthread_mutex_unlock(&odd_lock);
	h[12] = 5 << 4;
	h[13] = (uint8_t)flags;
	put(h + 14, 60000, 2);
	memcpy(h + 20, data, n);
	check(h + 16, IPPROTO_TCP + 20 + (uint32_t)n, ip + 12, 28 + n);
	net_send(p, 54 + n);
}

/* Does the answer come that all before `ack` is there, and so many bytes in all? */
static bool odd_hears(uint32_t ack, size_t n)
{
	bool there = false;
	for (int i = 0; i < 2000 && !there; i++, usleep(1000)) {
		pthread_mutex_lock(&odd_lock);
		there = odd.ack == ack && odd.n == n;
		pthread_mutex_unlock(&odd_lock);
	}
	return there;
}

/* Pieces of four bytes in a wrong order, two of them twice, and the end with the last one.  Each must
 * get an answer at once, and all must be kept: then the one that is missing closes the gap. */
static bool order(void)
{
	static const char text[] = "0123456789abcdefghijklmnopqrstuvwxyz";
	const uint32_t first = 101;
	odd_send(TH_SYN, first - 1, "", 0);
	bool ok = odd_hears(first, 0);
	for (const char *c = "826432671"; *c; c++) {	/* not 0 and 5 */
		const uint32_t at = 4 * (uint32_t)(*c - '0');
		odd_send(TH_ACK | (*c == '8' ? TH_FIN : 0), first + at, text + at, 4);
		ok = ok && odd_hears(first, 0);
	}
	odd_send(TH_ACK, first, text, 4);
	ok = ok && odd_hears(first + 20, 20);
	odd_send(TH_ACK, first + 20, text + 20, 4);
	ok = ok && odd_hears(first + 36 + 1, 36) && !memcmp(odd.data, text, 36);
	odd_send(TH_RST, first + 36 + 1, "", 0);
	return ok;
}

/* Garbage, which must do nothing but be ignored. */
static bool garbage(void)
{
	uint8_t p[1514];
	unsigned x = 7;
	for (int i = 0; i < 200000; i++) {
		size_t n = 14 + (size_t)(x % 200);
		for (size_t j = 0; j < n; j++) p[j] = (uint8_t)((x = x * 1103515245 + 12345) >> 16);
		p[6] &= 0xfe;
		p[12] = 8;
		p[13] = x >> 20 & 3 ? 0 : 6;
		p[14] = 0x45 + (x >> 24 & 1);
		if (n >= 34) {
			uint32_t s = 0;
			p[16] = 0; p[17] = (uint8_t)(n - 14);
			p[20] = p[21] = 0;
			p[23] = (const uint8_t[]){ 1, 6, 17, 17 }[x >> 18 & 3];
			memcpy(p + 30, (const uint8_t[]){ 10, 0, 2, (uint8_t)(2 + (x >> 22 & 1)) }, 4);
			if (n > 38 && p[23] == 17) p[36] = 0, p[37] = x >> 21 & 1 ? 53 : 67;
			p[24] = p[25] = 0;
			for (size_t j = 14; j < 14u + (p[14] & 15) * 4 && j + 1 < n; j += 2)
				s += (uint32_t)p[j] << 8 | p[j + 1];
			while (s >> 16) s = (s & 0xffff) + (s >> 16);
			p[24] = (uint8_t)(~s >> 8);
			p[25] = (uint8_t)~s;
			if (p[23] == 17 && n > 42) p[40] = p[41] = 0;	/* no checksum */
		}
		net_send(p, n);
		if (i % 200 == 0) usleep(500);
	}
	usleep(100000);
	return echo(1000);
}

static void set(int s, unsigned long what, struct ifreq *r, uint32_t ip)
{
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_addr = { htonl(ip) } };
	memcpy(&r->ifr_addr, &a, sizeof a);
	if (ioctl(s, what, r) < 0) { perror("test-net: ioctl"); exit(1); }
}

static void *clients(void *unused)
{
	struct ifreq r = { .ifr_name = "kappara0" };
	pthread_t t;
	if (unshare(CLONE_NEWNET)) { perror("test-net: a new network needs root"); exit(1); }
	/* Linux remembers how bad the way to an address was.  Each connection is to begin anew. */
	int s = open("/proc/sys/net/ipv4/tcp_no_metrics_save", O_WRONLY);
	if (s >= 0 && write(s, "1", 1) < 0) { }
	close(s);
	s = socket(AF_INET, SOCK_DGRAM, 0);
	card = open("/dev/net/tun", O_RDWR);
	r.ifr_flags = IFF_TAP | IFF_NO_PI;
	if (card < 0 || ioctl(card, TUNSETIFF, &r) < 0) { perror("test-net: tun"); exit(1); }
	set(s, SIOCSIFADDR, &r, 0x0a00020f);
	set(s, SIOCSIFNETMASK, &r, 0xffffff00);
	r.ifr_flags = IFF_UP | IFF_RUNNING;
	if (ioctl(s, SIOCSIFFLAGS, &r) < 0) { perror("test-net: up"); exit(1); }
	pthread_create(&t, NULL, from_card, NULL);

	pthread_create(&t, NULL, serve_inside, NULL);
	pthread_create(&t, NULL, serve_full, NULL);
	uint32_t ip = 0;
	double at = seconds();
	CHECK("ping", ping());
	CHECK("UDP, 1 and 1400 bytes", udp(1) && udp(1400));
	CHECK("a name", ask("localhost", &ip) == 0 && ip == INADDR_LOOPBACK);
	CHECK("a name that does not exist", ask("nobody.invalid", &ip) > 0);
	CHECK("a port where nobody is", refused());
	CHECK("a connection that breaks", broken());
	CHECK("pieces in the wrong order", order());
	at = seconds();
	CHECK("24 MB to kappara", take(0));
	printf("  %.0f MB/s\n", BIG / 1e6 / (seconds() - at));
	at = seconds();
	CHECK("24 MB from kappara", give(TAKE, BIG));
	printf("  %.0f MB/s\n", BIG / 1e6 / (seconds() - at));
	CHECK("kappara reads only after 2 seconds", take(2));
	CHECK("the server reads only after 2 seconds", give(SLOW, BIG));
	__atomic_store_n(&no_word, true, __ATOMIC_RELAXED);
	at = seconds();
	CHECK("and the router's word that it has room again is lost", give(SLOW, BIG));
	printf("  %.1f s%s\n", seconds() - at,
	       __atomic_exchange_n(&no_word, false, __ATOMIC_RELAXED) ? ", but it always had room" : "");
	CHECK("both directions at once", echo(BIG / 4));
	CHECK("500 connections, 20 at a time", many());
	CHECK("garbage", garbage());
	__atomic_store_n(&lose, 20, __ATOMIC_RELAXED);
	at = seconds();
	CHECK("1 MB there and back, 2 % of the packets lost", echo(1 << 20));
	printf("  %.1f s\n", seconds() - at);
	return unused;
}

/* The other way round: a connection from outside into kappara. */
static void guests(void)
{
	const uint32_t here = INADDR_LOOPBACK;
	char c = 0;
	__atomic_store_n(&lose, 0, __ATOMIC_RELAXED);
	CHECK("from outside: nobody gets in before it is allowed", call(SOCK_STREAM, 0, here, 2121) < 0);
	CHECK("allowed", net_let_in(here) == 0);
	CHECK("6 MB in and back", echo_at(here, 2121, BIG / 4));
	double at = seconds();
	CHECK("kappara is full, and what it sends is confirmed", full(here));
	printf("  %.1f s\n", seconds() - at);
	bool ok = true;
	for (int i = 0; i < 200; i++) ok = ok && echo_at(here, 2121, 100);
	CHECK("200 connections", ok);
	int fd = call(SOCK_STREAM, 0, here, 2323);
	CHECK("a port of kappara where nobody is", fd >= 0 && recv(fd, &c, 1, 0) <= 0);
	close(fd);
	__atomic_store_n(&lose, 20, __ATOMIC_RELAXED);
	CHECK("1 MB in and back, 2 % of the packets lost", echo_at(here, 2121, 1 << 20));
	__atomic_store_n(&lose, 0, __ATOMIC_RELAXED);
	fd = call(SOCK_STREAM, 0, here, 2121);
	ok = fd >= 0 && send(fd, "x", 1, 0) == 1 && recv(fd, &c, 1, 0) == 1 && c == 'x';
	CHECK("again allowed: the connection stays", net_let_in(here) == 0 && ok
	      && send(fd, "y", 1, 0) == 1 && recv(fd, &c, 1, 0) == 1 && c == 'y');
	net_let_in(0);
	CHECK("no longer allowed: it ends", recv(fd, &c, 1, 0) <= 0 && errno != EAGAIN);
	close(fd);
	CHECK("and nobody gets in", call(SOCK_STREAM, 0, here, 2121) < 0);
}

int main(void)
{
	pthread_t t;
	setvbuf(stdout, NULL, _IOLBF, 0);
	servers();
	if (net_start()) { perror("test-net"); return 1; }
	pthread_create(&t, NULL, clients, NULL);
	pthread_join(t, NULL);
	guests();
	net_stop();
	puts(bad ? "test-net: FAILED" : "test-net: all right");
	return bad != 0;
}
