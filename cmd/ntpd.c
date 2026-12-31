/*
 * cmd/ntpd.c -- keep the clock right, with the help of a time server (ADR-0041)
 *
 *     ntpd                  runs in the background.  /etc/ntp.conf names the servers
 *     ntpdate SERVER        corrects the clock once
 *     ntpdate -q SERVER     only shows how far off it is
 *
 * NTP version 4 is RFC 5905.  This is its simple form, SNTP (section 14), for a computer that nobody
 * else asks for the time.  A question and its answer give four times:
 *
 *              T2  T3        by the server's clock
 *     server ---+---+---
 *              /     \
 *     here ---+-------+---
 *            T1       T4     by ours
 *
 * If both ways took equally long, our clock is behind by ((T2 - T1) + (T3 - T4)) / 2.  If they did
 * not, that is wrong by at most half the time that the packets were on the way.
 */

#include <ctype.h>
#include <netdb.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stropts.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include "kappara/net/udp.h"
#include "../user/syscall.h"

#define CONF	"/etc/ntp.conf"
#define NEW	CONF ".new"

#define NSEC	1000000000L
#define FIRST	64L			/* seconds between two questions, at first and at most: */
#define LAST	1024L			/* the limits that section 7.3 suggests */
#define NEVER	131072L			/* and with a server that wants to be asked less, MAXPOLL */
#define STEP	(128 * NSEC / 1000)	/* a clock that is as wrong as this is set, STEPT */
#define PANIC	(1000 * NSEC)		/* and with this somebody has to look, PANICT */
#define WAIT	(2 * NSEC)		/* for an answer */

static int complain(const char *who, const char *what)
{
	printf("%s: %s\n", who, what);
	return 1;
}

/* ---- times ---- */

static int64_t clock_ns(clockid_t which)
{
	struct timespec t;
	(void)clock_gettime(which, &t);
	return t.tv_sec * NSEC + t.tv_nsec;
}

static uint32_t get(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void put(uint8_t *p, uint32_t v)
{
	for (int i = 3; i >= 0; i--, v >>= 8) p[i] = (uint8_t)v;
}

/* NTP counts the seconds from 1900, with 32 bits for the part of a second.  In 2036 the seconds begin
 * again with 0: without the top bit it is a time after that. */
#define FROM_1900	2208988800L

static int64_t time_at(const uint8_t *p)
{
	const int64_t s = get(p) + (*p & 0x80 ? 0 : 1L << 32) - FROM_1900;
	return s * NSEC + (int64_t)((uint64_t)get(p + 4) * NSEC >> 32);
}

static void put_time(uint8_t *p, int64_t ns)
{
	put(p, (uint32_t)(ns / NSEC + FROM_1900));
	put(p + 4, (uint32_t)(((uint64_t)(ns % NSEC) << 32) / NSEC));
}

/* 16 bits of seconds and 16 of a part of one. */
static int64_t short_time(const uint8_t *p) { return get(p) * NSEC >> 16; }

/* ---- a question and its answer ---- */

struct answer {
	uint32_t ip;
	int64_t  offset, delay;		/* our clock is behind by this; how long the packets took */
	int      stratum;		/* 1: the server has a reference clock, 2: it asks such a one */
	char     kiss[5];
};
enum {
	NOTHING,			/* no answer came */
	NO_TIME,			/* the server does not know the time itself */
	KISS,				/* instead of the time a word: RATE, DENY, RSTR ... */
	TIME
};

/* A UDP port of our own, any that is free. */
static int udp_port(void)
{
	struct t_bind_req req = { .prim = T_BIND_REQ };
	struct t_bind_ack ack = { 0 };
	struct strbuf to = { .len = sizeof req, .buf = &req };
	struct strbuf from = { .maxlen = sizeof ack, .buf = &ack };
	int flags = 0;
	const int fd = open("/dev/udp", 2);
	if (fd < 0) return -1;
	if (putmsg(fd, &to, NULL, 0) >= 0 && getmsg(fd, &from, NULL, &flags) >= 0 &&
	    ack.prim == T_BIND_ACK) return fd;
	close(fd);
	return -1;
}

/* Wait until a packet comes, or until `end` by the clock that nobody can set.  Its length, or -1. */
static int packet(int fd, int64_t end, struct t_unitdata_ind *from, uint8_t *data, int room)
{
	const int64_t more = end - clock_ns(CLOCK_MONOTONIC);
	struct strbuf c = { .maxlen = sizeof *from, .buf = from }, d = { .maxlen = room, .buf = data };
	int flags = 0;
	memset(from, 0, sizeof *from);
	if (more <= 0) return -1;
	(void)ioctl(fd, I_SRDTMO, more / 1000000 + 1);
	return getmsg(fd, &c, &d, &flags) < 0 ? -1 : d.len > 0 ? d.len : 0;
}

/* Sleep.  kappara has no call for that, but the wait for a packet has an end, and to this port nobody
 * sends one. */
static int rest(long secs)
{
	const int64_t end = clock_ns(CLOCK_MONOTONIC) + secs * NSEC;
	const int fd = udp_port();
	struct t_unitdata_ind from;
	uint8_t data[64];
	if (fd < 0) return -1;
	while (packet(fd, end, &from, data, sizeof data) >= 0) continue;
	close(fd);
	return 0;
}

/* What an answer says, when it is one to the question q. */
static int judge(const uint8_t *q, const uint8_t *r, int64_t t1, int64_t t4, struct answer *a)
{
	static uint8_t last[8];		/* T3 of the last answer */
	const int version = r[0] >> 3 & 7, mode = r[0] & 7, leap = r[0] >> 6;
	if (version < 1 || version > 4 || mode != 4) return NOTHING;
	/* The server sends T1 back.  With another one it is the answer to an older question, or from
	 * somebody who has never seen this one (section 8). */
	if (memcmp(r + 24, q + 40, 8)) return NOTHING;
	a->stratum = r[1];
	if (!a->stratum) {
		for (int i = 0; i < 4 && isupper(r[12 + i]); i++) a->kiss[i] = (char)r[12 + i];
		return *a->kiss ? KISS : NO_TIME;	/* the times in it mean nothing (section 7.4) */
	}
	if (!memcmp(r + 40, last, 8)) return NOTHING;		/* a copy */
	memcpy(last, r + 40, 8);
	const int64_t t2 = time_at(r + 32), t3 = time_at(r + 40);
	a->offset = (t2 - t1) / 2 + (t3 - t4) / 2;
	a->delay  = (t4 - t1) - (t3 - t2);
	if (a->delay < 0) a->delay = 0;
	/* How wrong can it be?  A server that may be a second off is not taken (MAXDIST), and not one
	 * that says so itself or was set in the future. */
	const int64_t off = (short_time(r + 4) + a->delay) / 2 + short_time(r + 8);
	const int later = get(r + 16) && time_at(r + 16) > t3;
	return leap == 3 || a->stratum > 15 || off >= NSEC || later ? NO_TIME : TIME;
}

static int ask(struct answer *a)
{
	uint8_t q[48] = { 4 << 3 | 3 }, r[512];		/* version 4, "I am a client" */
	struct t_unitdata_req to = { .prim = T_UNITDATA_REQ, .dst_ip = a->ip, .dst_port = 123 };
	struct strbuf qc = { .len = sizeof to, .buf = &to }, qd = { .len = sizeof q, .buf = q };
	struct t_unitdata_ind from;
	int said = NOTHING, n;
	const int fd = udp_port();
	if (fd < 0) return NOTHING;
	const int64_t began = clock_ns(CLOCK_MONOTONIC), t1 = clock_ns(CLOCK_REALTIME);
	put_time(q + 40, t1);
	if (putmsg(fd, &qc, &qd, 0) >= 0)
		while (!said && (n = packet(fd, began + WAIT, &from, r, sizeof r)) >= 0) {
			const int64_t t4 = clock_ns(CLOCK_REALTIME);
			/* When somebody has set the clock meanwhile, T1 and T4 do not belong together. */
			if (labs(t4 - t1 - (clock_ns(CLOCK_MONOTONIC) - began)) > NSEC / 100) break;
			if (from.src_ip == a->ip && from.src_port == 123 && n >= (int)sizeof q)
				said = judge(q, r, t1, t4, a);
		}
	close(fd);
	return said;
}

/* Ask the server of this name.  A packet may get lost, so up to three times. */
static int ask_name(const char *name, struct answer *a, const char **why)
{
	memset(a, 0, sizeof *a);
	if (host_to_ip(name, &a->ip, why) < 0) return NOTHING;
	int said = NOTHING;
	for (int i = 0; i < 3 && !said; i++) said = ask(a);
	*why = said == NO_TIME ? "the server does not know the time" : "no answer";
	return said;
}

/* Is the clock only a little wrong?  Then it goes faster or slower until it is right, and never jumps.
 * Otherwise it is set. */
static int correct(int64_t by)
{
	if (by > -STEP && by < STEP) {
		const struct timeval t = { by / NSEC, by % NSEC / 1000 };
		return adjtime(&t, NULL);
	}
	const int64_t now = clock_ns(CLOCK_REALTIME) + by;
	const struct timespec t = { now / NSEC, now % NSEC };
	return clock_settime(CLOCK_REALTIME, &t);
}

/* ---- ntpdate ---- */

static const char *seconds(char *to, size_t size, int64_t ns)
{
	const int64_t us = (ns < 0 ? -ns : ns) / 1000;
	snprintf(to, size, "%s%ld.%06ld", ns < 0 ? "-" : "", us / 1000000, us % 1000000);
	return to;
}

static int ntpdate(int argc, char **argv)
{
	const int show = argc == 3 && !strcmp(argv[1], "-q");
	const char *server = argv[argc - 1], *why = "";
	char off[24], delay[24];
	struct answer a;
	if (argc != 2 + show || *server == '-') {
		puts("usage: ntpdate [-q] server");
		return 2;
	}
	const int said = ask_name(server, &a, &why);
	if (said == KISS) printf("ntpdate: the server gives no time, it says %s\n", a.kiss);
	if (said == KISS) return 1;
	if (said != TIME) return complain("ntpdate", why);
	const unsigned ip = a.ip;
	printf("server %u.%u.%u.%u, stratum %d\noffset %s, delay %s sec\n", ip >> 24, ip >> 16 & 255,
	       ip >> 8 & 255, ip & 255, a.stratum, seconds(off, sizeof off, a.offset),
	       seconds(delay, sizeof delay, a.delay));
	if (show) return 0;
	if (correct(a.offset) < 0) return complain("ntpdate", "cannot set the clock");
	puts(labs(a.offset) < STEP ? "adjust: it gets there little by little" : "step: the clock is set");
	return 0;
}

/* ---- ntpd ---- */

static const char first_conf[] =
	"# Time servers for ntpd, one in each line.\n"
	"# When one does not answer, the next is asked.\n"
	"server time.cloudflare.com\n";

/* The file is whole before it gets its name. */
static void make_conf(void)
{
	(void)unlink(NEW);
	const int fd = creat(NEW) < 0 ? -1 : open(NEW, 0);
	const long n = sizeof first_conf - 1;
	const int ok = fd >= 0 && write(fd, first_conf, (size_t)n) == n;
	if (fd >= 0) close(fd);
	if (!ok || rename(NEW, CONF) < 0) (void)unlink(NEW);
}

#define MOST	8
static char *server[MOST];		/* NULL: never ask this one again */
static int   servers;

/* The words after "server" at the beginning of a line. */
static void read_conf(void)
{
	static char text[4096];
	int fd = open(CONF, 0);
	if (fd < 0) {			/* the first start; on a full disk every start */
		make_conf();
		memcpy(text, first_conf, sizeof first_conf);
	} else {
		size_t n = 0;
		ssize_t r;
		while ((r = read(fd, text + n, sizeof text - 1 - n)) > 0) n += (size_t)r;
		close(fd);
	}
	for (char *line = text, *next; line; line = next) {
		if ((next = strchr(line, '\n'))) *next++ = 0;
		const char *word = strtok(line, " \t\r");
		char *name = word && !strcmp(word, "server") ? strtok(NULL, " \t\r") : NULL;
		if (name && servers < MOST) server[servers++] = name;
	}
}

/* Is there an ntpd already?  In the table of programs the name is the last word of a line, the number
 * the first. */
static int runs_already(void)
{
	char line[160];
	int yes = 0;
	FILE *f = fopen("/proc/ps", "r");
	while (f && fgets(line, sizeof line, f)) {
		const char *name = strrchr(line, ' ');
		if (name && !strcmp(name, " ntpd\n") && atoi(line) != getpid()) yes = 1;
	}
	if (f) fclose(f);
	return yes;
}

static int ntpd(void)
{
	if (runs_already()) return complain("ntpd", "runs already");
	read_conf();
	if (!servers) return 0;
	/* Whoever started this one goes on, and a Ctrl-C at the terminal is not for the copy. */
	const pid_t copy = fork();
	if (copy) return copy < 0 ? complain("ntpd", "no memory") : 0;
	(void)sys_setsid();
	long pause = FIRST, least = FIRST;
	for (int at = 0, left = servers, set = 0; ; ) {
		struct answer a;
		const char *why;
		int said = NOTHING;
		for (int i = 0; i < servers && said != TIME; i++) {
			if (i) at = (at + 1) % servers;		/* the one before gave no time */
			if (!server[at]) continue;
			said = ask_name(server[at], &a, &why);
			if (said != KISS) continue;
			/* The RFC wants both obeyed (section 7.4).  Other words mean nothing here. */
			if (!strcmp(a.kiss, "RATE") && least < NEVER) least = pause *= 2;
			if (!strcmp(a.kiss, "DENY") || !strcmp(a.kiss, "RSTR")) {
				server[at] = NULL;
				left--;
			}
		}
		if (said == TIME && set && (a.offset > PANIC || a.offset < -PANIC)) {
			printf("ntpd: the clock is suddenly %ld seconds off, so ntpd ends.\n"
			       "Look at it (man date), then start ntpd again.\n", labs(a.offset / NSEC));
			return 1;
		}
		if (said == TIME && correct(a.offset) == 0) {
			set = 1;
			if (labs(a.offset) >= STEP) pause = least;
		}
		if (!left) return complain("ntpd", "no server wants to be asked");
		if (rest(pause) < 0) return complain("ntpd", "no memory");
		pause = pause * 2 < LAST ? pause * 2 : least > LAST ? least : LAST;
	}
}

int main(int argc, char **argv)
{
	const char *slash = strrchr(argv[0], '/'), *name = slash ? slash + 1 : argv[0];
	if (!strcmp(name, "ntpdate")) return ntpdate(argc, argv);
	if (argc > 1) {
		puts("usage: ntpd");
		return 2;
	}
	return ntpd();
}
