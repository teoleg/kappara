/*
 * cmd/ping.c -- send ICMP echo requests via /dev/icmp
 *
 * Usage:  ping [host] [count]
 *         ping -s [host]
 *   host   IPv4 address or name (default: 127.0.0.1)
 *   count  number of pings (default: 4), each after the answer to the one before
 *   -s     one every second until Ctrl-C, and then the sums, as in Solaris
 *
 * Protocol: write struct icmp_ping_req to /dev/icmp,
 *           read  struct icmp_ping_rep back.
 *
 * The time when a request went out is its data, and the other machine sends that back.  So ping
 * need not remember it, and a late answer gets its right time too.  BSD's ping does it this way.
 */

#include <netdb.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "kappara/net/icmp.h"

/* A request or its answer can be lost, and the first one often is: ARP has to find the other
 * machine before. */
#define ANSWER_MS	3000
#define EVERY_MS	1000		/* with -s */

/* 13,520 microseconds are 13.52 ms. */
#define MS(us)		(unsigned)((us) / 1000), (unsigned)((us) % 1000 / 10)

static struct {
	unsigned sent, received;
	unsigned timed;			/* answers that had a time, */
	uint64_t least, most, all;	/* and their times, in microseconds */
} sum;

static volatile int stopped;		/* by Ctrl-C, or nothing can be read any more */

static void stop(int sig)
{
	(void)sig;
	stopped = 1;
}

static uint64_t now_us(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000 + (uint64_t)t.tv_nsec / 1000;
}

static int ask(int fd, uint32_t dst_ip, uint16_t seq)
{
	struct icmp_ping_req req = { .dst_ip = dst_ip, .seq = seq, .data = now_us() };
	sum.sent++;
	if (write(fd, &req, sizeof(req)) == (ssize_t)sizeof(req)) return 1;
	puts("ping: write failed");
	return 0;
}

static void answered(const struct icmp_ping_rep *rep)
{
	const uint32_t s = rep->src_ip;
	const uint64_t took = now_us() - rep->data;
	sum.received++;
	printf("PONG from %u.%u.%u.%u: seq=%u",
	       (s >> 24) & 0xff, (s >> 16) & 0xff,
	       (s >>  8) & 0xff,  s        & 0xff, (unsigned)rep->seq);
	if (rep->data) {
		if (!sum.timed++ || took < sum.least) sum.least = took;
		if (took > sum.most) sum.most = took;
		sum.all += took;
		printf(" rtt=%u.%02ums", MS(took));
	}
	putchar('\n');
}

/* Shows every answer that comes in the next `ms`.  For a `seq` it returns as soon as that one is
 * there, with 1. */
static int wait_for(int fd, uint16_t seq, unsigned ms)
{
	struct icmp_ping_rep rep;
	struct pollfd in = { .fd = fd, .events = POLLIN };
	uint64_t now = now_us();
	const uint64_t end = now + ms * 1000;
	for (; !stopped && now < end; now = now_us()) {
		if (poll(&in, 1, (int)((end - now + 999) / 1000)) <= 0) continue;
		if (read(fd, &rep, sizeof(rep)) != (ssize_t)sizeof(rep)) {
			puts("ping: read failed");
			stopped = 1;
			break;
		}
		answered(&rep);
		if (seq && rep.seq == seq) return 1;
	}
	return 0;
}

int main(int argc, char **argv)
{
	uint32_t dst = 0x7f000001u;	/* 127.0.0.1 */
	int count = 4;
	const int on_and_on = argc >= 2 && !strcmp(argv[1], "-s");
	if (on_and_on) argc--, argv++;
	if (argc > (on_and_on ? 2 : 3)) {
		puts("usage: ping [host] [count], or ping -s [host]");
		return 1;
	}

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

	uint32_t s = dst;
	printf("PING %u.%u.%u.%u\n",
	       (s >> 24) & 0xff, (s >> 16) & 0xff,
	       (s >>  8) & 0xff,  s        & 0xff);

	if (on_and_on) {
		const struct sigaction sa = { .sa_handler = stop };
		sigaction(SIGINT, &sa, NULL);
		for (uint16_t seq = 1; !stopped; seq++) {
			ask(fd, dst, seq);
			wait_for(fd, 0, EVERY_MS);
		}
	} else {
		for (int i = 1; i <= count && !stopped; i++)
			if (ask(fd, dst, (uint16_t)i)
			 && !wait_for(fd, (uint16_t)i, ANSWER_MS) && !stopped)
				puts("ping: no reply (timeout)");
	}

	printf("%u transmitted, %u received\n", sum.sent, sum.received);
	if (on_and_on && sum.timed)
		printf("rtt min/avg/max = %u.%02u/%u.%02u/%u.%02ums\n",
		       MS(sum.least), MS(sum.all / sum.timed), MS(sum.most));
	close(fd);
	return on_and_on ? !sum.received : sum.received < sum.sent;
}
