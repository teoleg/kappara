/*
 * cmd/load.c -- put kappara under load, and check that every answer is still right
 *
 *     load all                           each scenario once, 2 seconds each
 *     load cpu -t 10                     threads that compute, one for each core
 *     load fs -t 30 -j 8 -s 1m           files: 8 threads for 30 seconds, pieces of 1 MB
 *     load net -t 60 -j 8                TCP: 8 connections of kappara to itself
 *     load net -h 192.168.1.5 -p 7777    TCP to another machine, which only takes the data
 *     load mix -t 120                    all scenarios at the same time
 *     load sched                         who gets how much of the cores
 *
 * The scenarios: cpu, mem (pages mapped, written and given back), fs (files written, read
 * back and removed), net (TCP), proc (programs, pipes, signals), mix and all, which are these
 * five, and sched (threads that want more time than there is).  Every scenario checks what it
 * gets back.  A wrong byte or number is WRONG, and load then ends with 1.
 *
 * Each scenario is a program of its own (fork), whose first thread starts the others,
 * watches them and stops them.  So a fault in one scenario ends only that one, and each
 * has all the threads that kappara gives a program: 31 at one time beside the first
 * (SPAWN_MAX in uts/os/user/user.c).
 *
 * load is written with the C library that the SDK has (docs/DEVELOP.md).  Two things it
 * takes from kappara's source, because the SDK has no threads and no messages of TCP yet:
 * sys_spawn from user/syscall.h, and include/kappara/net/tcp.h.  So `make` builds it into
 * the kernel file, and in kappara's source directory the SDK builds it as well:
 *
 *     build/sdk/bin/kappara-cc -Iinclude cmd/load.c -o load
 */

#include <netdb.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stropts.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include "../user/syscall.h"
#include "kappara/net/tcp.h"

#define MAX_J		31	/* threads of one program */
#define NET_J		15	/* connections: each has a thread that sends and one that reads */
#define STUCK_MS	30000	/* nothing has moved for so long: something hangs */
#define PAGE		4096ul

/* What the command line said.  0: the scenario chooses. */
static unsigned      opt_t, opt_j, opt_n, opt_port = 7777, opt_q;
static unsigned long opt_s;
static uint32_t      opt_host;
static const char   *opt_dir = "/home/load";

static unsigned cores;
static int in_mix;		/* the scenarios run at the same time */

/* One for each thread of a scenario.  A thread writes only its own. */
static struct work {
	volatile uint64_t rounds, out, in;
	volatile int      ended;	/* 1: ended, 2: ended and something was wrong */
	char              why[160];
} w[MAX_J + 1];
static long tid_of[MAX_J + 1];
static volatile int stop;	/* the time is up, or Ctrl-C */
static unsigned limit;		/* rounds of a thread; 0: until the time is up */
static unsigned long piece;	/* bytes in one write, one block, one message */

/* ---- small things ------------------------------------------------------- */

static uint64_t now_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static unsigned now_ms(void) { return (unsigned)(now_us() / 1000u); }

/* kappara has no call to sleep.  A read with a time limit, from a pipe that nobody writes
 * to, is one.  A signal ends it early; then the loop gives the CPU away until the time. */
static void nap(unsigned ms)
{
	static int quiet = -1;
	unsigned t0 = now_ms();
	char c;
	if (quiet < 0) {
		int p[2];
		if (pipe(p) == 0) quiet = p[0];
	}
	if (quiet >= 0 && ioctl(quiet, I_SRDTMO, (long)ms) == 0) (void)read(quiet, &c, 1);
	while (now_ms() - t0 < ms) sys_yield();
}

static long number_after(const char *file, const char *name)
{
	static char text[4096];
	int fd = open(file, 0), n = 0, r;
	if (fd < 0) return -1;
	while (n < (int)sizeof(text) - 1 && (r = (int)read(fd, text + n, sizeof(text) - 1 - (size_t)n)) > 0)
		n += r;
	close(fd);
	text[n] = 0;
	const char *p = strstr(text, name);
	return p ? atol(p + strlen(name)) : -1;
}

static long free_kb(void) { return number_after("/proc/meminfo", "pmm_free_KiB:"); }

/* The first thing that went wrong in a thread is kept; the thread then ends. */
static void wrong(long me, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	if (!w[me].why[0]) vsnprintf(w[me].why, sizeof(w[me].why), fmt, ap);
	va_end(ap);
}

static void end(long me)
{
	w[me].ended = w[me].why[0] ? 2 : 1;
	sys_exit(0);
}

static int more(long me, unsigned round)
{
	return !stop && !w[me].why[0] && (!limit || round < limit);
}

/* What byte number `at` of stream `who` has to be.  Cheap, and a byte that is one place,
 * one piece or one stream off does not fit. */
static unsigned char pattern(unsigned who, uint64_t at)
{
	return (unsigned char)((at * 31u + (at >> 9) * 7u + who * 131u) ^ (at >> 17));
}

static void fill(unsigned char *p, unsigned long n, unsigned who, uint64_t at)
{
	for (unsigned long i = 0; i < n; i++) p[i] = pattern(who, at + i);
}

/* -1: all as it has to be.  Else the first place that is not. */
static long differs(const unsigned char *p, unsigned long n, unsigned who, uint64_t at)
{
	for (unsigned long i = 0; i < n; i++)
		if (p[i] != pattern(who, at + i)) return (long)i;
	return -1;
}

static void *pages(unsigned long bytes)
{
	void *p = mmap(0, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	return p == MAP_FAILED ? 0 : p;
}

/* "1 thread", "4 threads" */
static const char *s_of(unsigned n) { return n == 1 ? "" : "s"; }

/* "12.3" from a number that is ten times as big. */
static const char *tenths(uint64_t x10)
{
	static char text[4][24];
	static unsigned turn;
	char *t = text[turn++ % 4];
	snprintf(t, sizeof(text[0]), "%lu.%lu", (unsigned long)(x10 / 10), (unsigned long)(x10 % 10));
	return t;
}

/* Ten times the megabytes a second. */
static uint64_t mb_s10(uint64_t bytes, uint64_t us)
{
	return us ? bytes * 10u * 1000000u / us / (1024u * 1024u) : 0;
}

static uint64_t a_second(uint64_t count, uint64_t us)
{
	return us ? count * 1000000u / us : 0;
}

/* The result of a scenario, in one write: scenarios of a mix write at the same time.
 * Further lines of the text are moved in, below the first.  Returns what the scenario
 * ends with: 0 when all was right, 1 when something was wrong. */
static int say(const char *name, const char *why, const char *text)
{
	char out[480];
	int n = snprintf(out, sizeof(out), "%-5s %s", name, why ? "WRONG  " : "ok  ");
	for (const char *t = why ? why : text; *t && n < (int)sizeof(out) - 12; t++) {
		out[n++] = *t;
		if (*t == '\n') {
			memcpy(out + n, "          ", 10);
			n += 10;
		}
	}
	out[n++] = '\n';
	(void)write(1, out, (size_t)n);
	return why != 0;
}

/* ---- Ctrl-C, and Ctrl-Z with fg ------------------------------------------- */

/* Ctrl-C reaches load and the scenarios, which are programs of the same job.  In each the
 * first thread tells the others to end their round.  Each scenario still says what it
 * found.  A signal that comes from kill reaches load alone, so load passes it on. */
#define BELOW	8
static long below[BELOW];	/* the programs that this one has started and waits for */
static volatile int ctrl_c, went_on;
static volatile unsigned stops;		/* so often it went on after a Ctrl-Z */

static void interrupted(int sig)
{
	(void)sig;
	stop = ctrl_c = 1;
	for (unsigned k = 0; k < BELOW; k++)
		if (below[k] > 0) sys_kill((int)below[k], SIGINT);
}

static void continued(int sig)
{
	(void)sig;
	went_on = 1;
	stops++;
}

static void listen_to_signals(void)
{
	struct sigaction sa = { .sa_handler = interrupted };
	memset(below, 0, sizeof(below));
	sys_sigaction(SIGINT, &sa, 0);
	sa.sa_handler = continued;
	sys_sigaction(SIGCONT, &sa, 0);
}

/* wait() comes back with -1 when Ctrl-C arrives: the wait has ended and not the program,
 * which has been told.  So it is waited for again.  A program that did end with -1 gives
 * that at once each time. */
static int wait_for(long pid)
{
	int rc = wait((int)pid);
	for (int again = 0; rc == -1 && stop && again < 100; again++) rc = wait((int)pid);
	return rc;
}

/* ---- the threads of a scenario --------------------------------------------- */

/*
 * Start n threads with fn(0) .. fn(n-1), say after `ms` milliseconds that the time is up
 * (0: never, the threads have a number of rounds), and wait until the threads 0 .. n-1 have
 * ended.  Returns the microseconds from the start to the end of the last one, or 0 when
 * nothing moved any more; the threads are then killed.
 */
static uint64_t run(void (*fn)(long), unsigned n, uint64_t ms)
{
	uint64_t t0 = now_us(), last = t0, seen = 0, took = 0;
	unsigned moved = now_ms();

	memset(w, 0, sizeof(w));
	for (unsigned i = 0; i <= MAX_J; i++) tid_of[i] = -1;
	for (unsigned i = 0; i < n; i++) {
		tid_of[i] = sys_spawn(fn, (long)i);
		if (tid_of[i] < 0) {
			wrong(i, "kappara did not start thread %u", i);
			w[i].ended = 2;
		}
	}
	for (;;) {
		nap(20);
		uint64_t now = now_us();
		if (went_on) {		/* the time between Ctrl-Z and fg does not count */
			went_on = 0;
			t0    += now - last;
			moved += (unsigned)((now - last) / 1000u);
		}
		last = now;
		if (!stop && ms && now - t0 >= ms * 1000u) stop = 1;
		uint64_t sum = 0;
		unsigned ended = 0;
		for (unsigned i = 0; i <= MAX_J; i++) {
			sum += w[i].rounds + w[i].out + w[i].in;
			if (i < n && w[i].ended) ended++;
		}
		if (ended == n) {
			took = now_us() - t0;
			break;
		}
		if (sum != seen) {
			seen = sum;
			moved = now_ms();
		} else if (now_ms() - moved > STUCK_MS) {
			break;
		}
	}
	for (unsigned i = 0; i <= MAX_J; i++) {
		if (tid_of[i] < 0) continue;
		if (took) sys_wait((int)tid_of[i]);
		else if (!w[i].ended) sys_kill((int)tid_of[i], SIGKILL);
	}
	if (!took) nap(200);
	return took;
}

/* What was wrong in the threads of a scenario; 0 when nothing was. */
static const char *verdict(uint64_t took, unsigned threads)
{
	if (!took) return "nothing moved for 30 seconds: something hangs";
	for (unsigned i = 0; i <= MAX_J; i++)
		if (w[i].why[0]) return w[i].why;
	for (unsigned i = 0; i < threads; i++)
		if (w[i].ended != 1) return "a thread did not end";
	return 0;
}

/* ---- cpu: threads that compute ------------------------------------------ */

#define CPU_STEPS	1000000u

static uint64_t cpu_want[MAX_J];

static uint64_t cpu_steps(uint64_t x, unsigned n)
{
	while (n--) x = x * 6364136223846793005u + 1442695040888963407u;
	return x;
}

static void cpu_thread(long me)
{
	for (unsigned r = 0; more(me, r); r++) {
		if (cpu_steps((uint64_t)me + 1, CPU_STEPS) != cpu_want[me])
			wrong(me, "thread %ld computed a wrong number in round %u", me, r);
		else
			w[me].rounds++;
	}
	end(me);
}

static int load_cpu(unsigned seconds)
{
	unsigned n = opt_j ? opt_j : cores;
	char text[200];

	/* One thread alone does the rounds first: what is right, and, in a fifth of a second,
	 * how fast one is. */
	for (unsigned i = 0; i < n; i++) cpu_want[i] = cpu_steps((uint64_t)i + 1, CPU_STEPS);
	uint64_t t0 = now_us(), alone, alone_rounds = 0;
	volatile uint64_t sum = 0;
	do {
		sum += cpu_steps(1, CPU_STEPS);
		alone_rounds++;
	} while (!in_mix && !stop && now_us() - t0 < 200000u);
	alone = now_us() - t0;

	limit = opt_n;
	uint64_t took = run(cpu_thread, n, opt_n ? 0 : seconds * 1000u), rounds = 0;
	for (unsigned i = 0; i < n; i++) rounds += w[i].rounds;
	uint64_t times10 = took && rounds ? rounds * alone * 10u / (alone_rounds * took) : 0;
	unsigned long millions = (unsigned long)a_second(rounds * (CPU_STEPS / 1000u), took) / 1000u;
	/* In a mix the others took a part of the time in which one thread was measured, and
	 * a run of less than half a second is mostly the start of its threads. */
	if (in_mix || took < 500000u) snprintf(text, sizeof(text), "%u thread%s\n%lu million steps a second", n, s_of(n), millions);
	else snprintf(text, sizeof(text), "%u thread%s\n%s times one thread\n%lu million steps a second",
	              n, s_of(n), tenths(times10), millions);
	return say("cpu", verdict(took, n), text);
}

/* ---- sched: who gets how much of the cores (ADR-0034) --------------------- */

#define SCHED_LOOKS	1000u	/* in one round */
#define SCHED_WORKS_MS	40	/* the last thread computes for so long, naps and goes on */

/* How long each thread had a core, and how long it waited for one at most, in ticks of the clock. */
static struct { uint64_t had, waited; } sched_got[MAX_J];
static long sched_naps;		/* the number of the thread that naps */

static uint64_t ticks(void)
{
	uint64_t t;
	__asm__ volatile ("isb; mrs %0, cntvct_el0" : "=r"(t));
	return t;
}

static uint64_t ticks_a_second(void)
{
	uint64_t hz;
	__asm__ volatile ("mrs %0, cntfrq_el0" : "=r"(hz));
	return hz;
}

/* It computes, and looks at the clock all the time.  A jump of a millisecond says that others had
 * the core.  Asking the kernel for the time would be a system call each time. */
static void sched_thread(long me)
{
	const uint64_t ms = ticks_a_second() / 1000u;
	const int naps = me == sched_naps;
	uint64_t had = 0, waited = 0, rests = SCHED_WORKS_MS * ms, last = ticks();
	unsigned seen = stops;
	int p[2] = { -1, -1 };

	if (naps && (pipe(p) < 0 || ioctl(p[0], I_SRDTMO, 10L) < 0)) wrong(me, "no pipe to nap with");
	while (more(me, 0)) {
		uint64_t x = (uint64_t)me + 1;
		unsigned i;
		for (i = 0; i < SCHED_LOOKS && !stop; i++) {
			x = cpu_steps(x, CPU_STEPS / SCHED_LOOKS);
			const uint64_t now = ticks(), took = now - last;
			last = now;
			if (took < ms) had += took;
			else if (took > waited && stops == seen) waited = took;
			seen = stops;
			if (naps && had >= rests) {
				char c;
				(void)read(p[0], &c, 1);
				last  = ticks();
				rests = had + SCHED_WORKS_MS * ms;
			}
		}
		if (i == SCHED_LOOKS && x != cpu_want[me]) wrong(me, "thread %ld computed a wrong number", me);
		w[me].rounds++;
	}
	sched_got[me].had    = had;
	sched_got[me].waited = waited;
	end(me);
}

/* "2.24", seconds from ticks. */
static const char *seconds_of(uint64_t t)
{
	static char text[4][24];
	static unsigned turn;
	char *s = text[turn++ % 4];
	const unsigned long x100 = (unsigned long)(t * 100u / ticks_a_second());
	snprintf(s, sizeof(text[0]), "%lu.%02lu", x100 / 100, x100 % 100);
	return s;
}

/* Twice as many threads as cores that only compute, and one that naps now and then. */
static int load_sched(unsigned seconds)
{
	unsigned n = opt_j ? opt_j : 2 * cores;
	char text[240], name[PC_CLNMSZ] = "?";
	if (n > MAX_J - 1) n = MAX_J - 1;
	sched_naps = (long)n;
	for (unsigned i = 0; i <= n; i++) cpu_want[i] = cpu_steps((uint64_t)i + 1, CPU_STEPS);
	(void)sys_priocntl(0, 0, PC_GETDFLCL, name);

	uint64_t took = run(sched_thread, n + 1, seconds * 1000u);
	uint64_t least = ~0ull, most = 0, waited = 0;
	for (unsigned i = 0; i < n; i++) {
		if (sched_got[i].had < least) least = sched_got[i].had;
		if (sched_got[i].had > most)  most  = sched_got[i].had;
		if (sched_got[i].waited > waited) waited = sched_got[i].waited;
	}
	snprintf(text, sizeof(text), "%s: %u busy thread%s\n"
	         "%s to %s s of a core each\n"
	         "one that naps: %s s\n"
	         "longest wait: %lu ms", name, n, s_of(n), seconds_of(least), seconds_of(most),
	         seconds_of(sched_got[n].had), (unsigned long)(waited * 1000u / ticks_a_second()));
	return say("sched", verdict(took, n + 1), text);
}

/* ---- mem: pages mapped, written, checked and given back ------------------ */

#define MEM_HELD	4		/* blocks that a thread has at the same time */
/* The addresses that a program has for mmap at one time.  What it gives back with munmap
 * it can take again (ADR-0021), so the scenario stays in one program however long it
 * runs.  Before, it went on in a new program for every 96 MB. */
#define MEM_WINDOW	(128ul << 20)

/* Eight numbers in each page.  Returns 0 when a page of a new block was not empty. */
static int mem_write(unsigned char *p, unsigned long len, unsigned who, unsigned round)
{
	for (unsigned long at = 0; at < len; at += PAGE / 8) {
		uint64_t *x = (uint64_t *)(void *)(p + at);
		if (*x) return 0;
		*x = ((uint64_t)who << 48 | (uint64_t)round << 24 | at / (PAGE / 8)) + 1;
	}
	return 1;
}

static long mem_differs(const unsigned char *p, unsigned long len, unsigned who, unsigned round)
{
	for (unsigned long at = 0; at < len; at += PAGE / 8)
		if (*(const uint64_t *)(const void *)(p + at)
		    != ((uint64_t)who << 48 | (uint64_t)round << 24 | at / (PAGE / 8)) + 1)
			return (long)at;
	return -1;
}

static void mem_thread(long me)
{
	unsigned char *held[MEM_HELD] = { 0 };
	unsigned r;

	for (r = 0; more(me, r); r++) {
		unsigned k = r % MEM_HELD;
		if (held[k]) {
			long at = mem_differs(held[k], piece, (unsigned)me, r - MEM_HELD);
			if (at >= 0) {
				wrong(me, "thread %ld: memory changed by itself, block %u at %ld", me, r - MEM_HELD, at);
				break;
			}
			if (munmap(held[k], piece) < 0) {
				wrong(me, "thread %ld: munmap said no", me);
				break;
			}
		}
		held[k] = pages(piece);
		if (!held[k]) {
			wrong(me, "thread %ld: no memory for block %u of %lu KB", me, r, piece >> 10);
			break;
		}
		if (!mem_write(held[k], piece, (unsigned)me, r)) {
			wrong(me, "thread %ld: a new page was not empty, block %u", me, r);
			break;
		}
		w[me].rounds++;
		w[me].out += piece;
	}
	for (unsigned k = 0; k < MEM_HELD; k++)
		if (held[k]) munmap(held[k], piece);
	end(me);
}

static int load_mem(unsigned seconds)
{
	unsigned n = opt_j ? opt_j : cores;
	uint64_t blocks = 0, bytes = 0;
	char text[200];

	/* All threads together hold at most half of the addresses that a program has, and
	 * at most half of the memory that is free. */
	long room = free_kb();
	unsigned long most = MEM_WINDOW / 2 / (n * MEM_HELD);
	if (room > 0 && most > (unsigned long)room * 1024 / 2 / (n * MEM_HELD))
		most = (unsigned long)room * 1024 / 2 / (n * MEM_HELD);
	piece = opt_s ? opt_s : 256 * 1024;
	if (piece > most) piece = most;
	piece = piece / PAGE * PAGE;
	if (!piece) piece = PAGE;

	limit = opt_n;
	uint64_t took = run(mem_thread, n, opt_n ? 0 : seconds * 1000u);
	for (unsigned i = 0; i < n; i++) {
		blocks += w[i].rounds;
		bytes  += w[i].out;
	}
	snprintf(text, sizeof(text), "%u thread%s, blocks of %lu KB\n%lu blocks a second, %s MB/s",
	         n, s_of(n), piece >> 10, (unsigned long)a_second(blocks, took), tenths(mb_s10(bytes, took)));
	return say("mem", verdict(took, n), text);
}

/* ---- fs: files written, read back and removed ---------------------------- */

#define FS_PIECES	4	/* in a file */

static void fs_thread(long me)
{
	char dir[64], path[80];
	unsigned char *buf = pages((piece + PAGE - 1) / PAGE * PAGE);
	unsigned r;

	snprintf(dir, sizeof(dir), "%s/load-t%ld", opt_dir, me);
	snprintf(path, sizeof(path), "%s/load-data", dir);
	if (!buf) wrong(me, "thread %ld: no memory for a piece of %lu KB", me, piece >> 10);
	else if (mkdir(dir) < 0) wrong(me, "thread %ld: cannot make %s", me, dir);

	for (r = 0; more(me, r); r++) {
		unsigned who = (unsigned)me * 1000u + r;
		if (creat(path) < 0) { wrong(me, "cannot create %s, round %u", path, r); break; }
		int fd = open(path, 2);
		if (fd < 0) { wrong(me, "cannot open %s, round %u", path, r); break; }
		for (unsigned p = 0; p < FS_PIECES && !w[me].why[0]; p++) {
			fill(buf, piece, who, (uint64_t)p * piece);
			long n = write(fd, buf, piece);
			if (n != (long)piece)
				wrong(me, "%s: wrote %ld of %lu bytes, piece %u, round %u", path, n, piece, p, r);
			else
				w[me].out += piece;
		}
		close(fd);
		if (w[me].why[0]) break;

		fd = open(path, 0);
		if (fd < 0) { wrong(me, "cannot open %s again, round %u", path, r); break; }
		for (unsigned p = 0; p < FS_PIECES && !w[me].why[0]; p++) {
			unsigned long got = 0;
			long n;
			while (got < piece && (n = read(fd, buf + got, piece - got)) > 0) got += (unsigned long)n;
			long at = got < piece ? (long)got : differs(buf, piece, who, (uint64_t)p * piece);
			if (got < piece)
				wrong(me, "%s ends after %lu bytes of piece %u, round %u", path, got, p, r);
			else if (at >= 0)
				wrong(me, "%s: byte %lu is %u and not %u, round %u", path,
				      (unsigned long)p * piece + (unsigned long)at, buf[at],
				      pattern(who, (uint64_t)p * piece + (uint64_t)at), r);
			else
				w[me].in += piece;
		}
		if (!w[me].why[0] && read(fd, buf, 1) > 0) wrong(me, "%s is longer than what was written, round %u", path, r);
		close(fd);
		if (w[me].why[0]) break;
		if (unlink(path) < 0) { wrong(me, "cannot remove %s, round %u", path, r); break; }
		w[me].rounds++;
	}
	unlink(path);
	rmdir(dir);
	end(me);
}

/* What a run that was cut off has left: the directories of the threads, with one file each. */
static void fs_sweep(void)
{
	char path[80];
	for (unsigned i = 0; i < MAX_J; i++) {
		snprintf(path, sizeof(path), "%s/load-t%u/load-data", opt_dir, i);
		unlink(path);
		snprintf(path, sizeof(path), "%s/load-t%u", opt_dir, i);
		rmdir(path);
	}
}

/* The kilobytes that are free where `dir` is: the line of /proc/mounts whose directory
 * is the longest start of it.  -1 when no disk is there. */
static long fs_free_kb(const char *dir)
{
	static char text[2048];
	int fd = open("/proc/mounts", 0), n = 0, r;
	long best = -1;
	size_t best_len = 0;
	if (fd < 0) return -1;
	while (n < (int)sizeof(text) - 1 && (r = (int)read(fd, text + n, sizeof(text) - 1 - (size_t)n)) > 0)
		n += r;
	close(fd);
	text[n] = 0;
	for (char *line = text, *nl; line && *line; line = nl ? nl + 1 : 0) {
		nl = strchr(line, '\n');
		if (nl) *nl = 0;
		char *on = strstr(line, "  on  "), *type = on ? strstr(on, "  type ") : 0;
		char *kb = type ? strstr(type, " KB, ") : 0;
		if (!kb) continue;
		char *mp = on + 6;
		size_t len = (size_t)(type - mp);
		if (len >= best_len && !strncmp(dir, mp, len) && (len == 1 || dir[len] == '/' || !dir[len])) {
			best_len = len;
			best = atol(kb + 5);
		}
	}
	return best;
}

static int load_fs(unsigned seconds)
{
	unsigned n = opt_j ? opt_j : cores;
	char text[200];
	long room = fs_free_kb(opt_dir);
	int made = mkdir(opt_dir) == 0;

	if (room < 0) {
		if (made) rmdir(opt_dir);
		snprintf(text, sizeof(text), "%s is not on a disk (see mount)", opt_dir);
		return say("fs", text, 0);
	}
	fs_sweep();
	/* All files together take at most half of what is free. */
	piece = opt_s ? opt_s : 4096;
	unsigned long most = (unsigned long)room * 1024 / 2 / (n * FS_PIECES);
	if (piece > most) piece = most / 512 * 512;
	if (!piece) {
		if (made) rmdir(opt_dir);
		snprintf(text, sizeof(text), "%s has no room: %ld KB free", opt_dir, room);
		return say("fs", text, 0);
	}

	limit = opt_n;
	uint64_t took = run(fs_thread, n, opt_n ? 0 : seconds * 1000u), files = 0, out = 0, in = 0;
	for (unsigned i = 0; i < n; i++) {
		files += w[i].rounds;
		out   += w[i].out;
		in    += w[i].in;
	}
	fs_sweep();
	if (made) rmdir(opt_dir);
	snprintf(text, sizeof(text), "%u thread%s, files of %lu KB\n%lu files a second\n%s MB/s written and read",
	         n, s_of(n), piece * FS_PIECES >> 10, (unsigned long)a_second(files, took), tenths(mb_s10(out + in, took)));
	return say("fs", verdict(took, n), text);
}

/* ---- net: TCP ------------------------------------------------------------ */

/* No step of making or ending a connection waits longer than this. */
#define NET_WAIT_MS	15000

static int tcp_put(int fd, const void *prim, unsigned len, const void *data, unsigned long dlen)
{
	struct strbuf c = { .maxlen = 0, .len = (int)len, .buf = (void *)prim };
	struct strbuf d = { .maxlen = 0, .len = (int)dlen, .buf = (void *)data };
	return putmsg(fd, &c, data ? &d : NULL, 0);
}

/* The next message: which it is, and how much data came with it.  -1: none came. */
static int tcp_get(int fd, void *data, unsigned long cap, unsigned long *got)
{
	uint8_t ctl[32];
	char none[8];
	struct strbuf c = { .maxlen = sizeof(ctl), .len = 0, .buf = ctl };
	struct strbuf d = { .maxlen = data ? (int)cap : (int)sizeof(none), .len = 0, .buf = data ? data : none };
	int flags = 0;
	if (getmsg(fd, &c, &d, &flags) < 0) return -1;
	if (got) *got = d.len > 0 ? (unsigned long)d.len : 0;
	return c.len > 0 ? ctl[0] : 0;
}

static int tcp_wait(int fd, int want)
{
	for (;;) {
		int prim = tcp_get(fd, 0, 0, 0);
		if (prim == want) return 0;
		if (prim < 0 || prim == T_TCP_DISCON_IND) return -1;
	}
}

/* A stream of /dev/tcp, with a port of its own when `port` is there.  -1: kappara gave no
 * stream.  -2: it gave no port. */
static int tcp_open(unsigned *port)
{
	int fd = open("/dev/tcp", 2);
	if (fd < 0) return -1;
	ioctl(fd, I_SRDTMO, NET_WAIT_MS);
	if (!port) return fd;
	struct t_tcp_bind_req req = { .prim = T_TCP_BIND_REQ, .port = (uint16_t)*port };
	struct t_tcp_bind_ack ack = { 0 };
	struct strbuf c = { .maxlen = sizeof(ack), .len = 0, .buf = &ack };
	int flags = 0;
	if (tcp_put(fd, &req, sizeof(req), 0, 0) < 0 || getmsg(fd, &c, NULL, &flags) < 0
	 || ack.prim != T_TCP_BIND_ACK) {
		close(fd);
		return -2;
	}
	*port = ack.port;
	return fd;
}

static int tcp_listen(unsigned *port)
{
	struct t_tcp_listen_req req = { .prim = T_TCP_LISTEN_REQ };
	int fd = tcp_open(port);
	if (fd >= 0 && tcp_put(fd, &req, sizeof(req), 0, 0) < 0) {
		close(fd);
		fd = -1;
	}
	return fd < 0 ? -1 : fd;
}

static int tcp_connect(int fd, uint32_t ip, unsigned port)
{
	struct t_tcp_conn_req req = { .prim = T_TCP_CONN_REQ, .dst_ip = ip, .dst_port = (uint16_t)port };
	return tcp_put(fd, &req, sizeof(req), 0, 0) < 0 ? -1 : tcp_wait(fd, T_TCP_CONN_CON);
}

static int tcp_say_end(int fd)
{
	struct t_tcp_ordrel_req req = { .prim = T_TCP_ORDREL_REQ };
	return tcp_put(fd, &req, sizeof(req), 0, 0);
}

/* Where the making of a connection can stop, for the message. */
static const char *const pair_step[] = {
	0,
	"kappara gave no TCP stream for it (man load: how many it has)",
	"kappara gave no port for it (man load: how many it has)",
	"the listening end did not hear the request",
	"the listening end could not take the request",
	"the end that asked was not told that it stands",
	"the end that was asked was not told that it stands",
};

/*
 * A connection of kappara to itself through `listener`: `to` is the end that asked, `from`
 * the end that was asked.  0 when it stands, else the step of pair_step[].  The connection
 * does not need the listener any more once it stands (ADR-0022).
 */
static int tcp_pair(int listener, unsigned port, int *to, int *from)
{
	struct t_tcp_conn_req ask = { .prim = T_TCP_CONN_REQ, .dst_ip = 0x7f000001u, .dst_port = (uint16_t)port };
	unsigned mine = 0;
	int step;

	*from = -1;
	*to = tcp_open(&mine);
	if (*to < 0) return *to == -2 ? 2 : 1;
	*from = tcp_open(0);
	struct t_tcp_conn_res take = { .prim = T_TCP_CONN_RES, .responding_fd = *from };
	if (*from < 0) step = 1;
	else if (tcp_put(*to, &ask, sizeof(ask), 0, 0) < 0 || tcp_wait(listener, T_TCP_CONN_IND) < 0) step = 3;
	else if (tcp_put(listener, &take, sizeof(take), 0, 0) < 0) step = 4;
	else if (tcp_wait(*to, T_TCP_CONN_CON) < 0) step = 5;
	else if (tcp_wait(*from, T_TCP_CONN_CON) < 0) step = 6;
	else return 0;
	close(*to);
	if (*from >= 0) close(*from);
	return step;
}

/* All connections come in through one listening end, as at a server.  One thread at a
 * time makes its connection, so that each takes the request that is its own: the one that
 * has read the byte of the pipe net_turn, which it writes back when it stands. */
static int net_listener, net_turn[2];
static unsigned net_port;
static volatile int net_broken;
static struct conn { int to, from; } conn[NET_J];

/* The end that was asked: it reads until the other end has finished, and checks. */
static void net_reader(long me)
{
	long c = me - NET_J;
	unsigned char *buf = pages(64 * 1024);
	uint64_t at = 0;

	if (!buf) wrong(me, "connection %ld: no memory", c);
	while (!w[me].why[0]) {
		unsigned long got = 0;
		int prim = tcp_get(conn[c].from, buf, 64 * 1024, &got);
		if (prim == T_TCP_ORDREL_IND) break;
		if (prim != T_TCP_DATA_IND) {
			wrong(me, "connection %ld was cut off after %lu bytes", c, (unsigned long)at);
			break;
		}
		long bad = differs(buf, got, (unsigned)c, at);
		if (bad >= 0) {
			wrong(me, "connection %ld: byte %lu is %u and not %u", c, (unsigned long)at + (unsigned long)bad,
			      buf[bad], pattern((unsigned)c, at + (uint64_t)bad));
			break;
		}
		at += got;
		w[me].in = at;
	}
	if (!w[me].why[0]) tcp_say_end(conn[c].from);
	end(me);
}

/* The end that asked: it makes the connection, starts the reader and sends. */
static void net_writer(long me)
{
	struct t_tcp_data_req data = { .prim = T_TCP_DATA_REQ };
	struct conn *c = &conn[me];
	unsigned char *buf = pages((piece + PAGE - 1) / PAGE * PAGE);
	uint64_t at = 0;
	int step = 0;
	char turn = 0;

	if (read(net_turn[0], &turn, 1) != 1) {
		wrong(me, "connection %ld: the pipe that says whose turn\nit is gave nothing", me);
		step = -1;
	} else {
		if (!buf) wrong(me, "connection %ld: no memory", me);
		else if (net_broken) step = -1;		/* another one has said why */
		else if ((step = tcp_pair(net_listener, net_port, &c->to, &c->from)))
			wrong(me, "connection %ld could not be made:\n%s", me, pair_step[step]);
		if (step > 0) net_broken = 1;
		(void)write(net_turn[1], &turn, 1);
	}

	if (buf && !step) {
		/* The reader waits for data as long as it takes; run() sees it when nothing moves. */
		ioctl(c->from, I_SRDTMO, 0);
		long reader = tid_of[me + NET_J] = sys_spawn(net_reader, me + NET_J);
		if (reader < 0) wrong(me, "kappara did not start the reader of connection %ld", me);
		for (unsigned r = 0; reader >= 0 && more(me, r) && !w[me + NET_J].why[0]; r++) {
			fill(buf, piece, (unsigned)me, at);
			if (tcp_put(c->to, &data, sizeof(data), buf, piece) < 0) {
				wrong(me, "connection %ld: cannot send after %lu bytes", me, (unsigned long)at);
				break;
			}
			at += piece;
			w[me].out = at;
			w[me].rounds++;
		}
		if (reader >= 0) {
			int ended = tcp_say_end(c->to) == 0 && tcp_wait(c->to, T_TCP_ORDREL_IND) == 0;
			if (!ended) {
				/* The reader may wait for ever now.  A reset ends that. */
				struct t_tcp_discon_req cut = { .prim = T_TCP_DISCON_REQ };
				tcp_put(c->to, &cut, sizeof(cut), 0, 0);
			}
			sys_wait((int)reader);
			while (!w[me + NET_J].ended) sys_yield();
			if (w[me].why[0] || w[me + NET_J].why[0]) ;
			else if (!ended) wrong(me, "connection %ld did not end in 15 seconds", me);
			else if (w[me + NET_J].in != at)
				wrong(me, "connection %ld: %lu bytes sent, %lu arrived", me, (unsigned long)at,
				      (unsigned long)w[me + NET_J].in);
		}
		close(c->to);
		close(c->from);
	}
	end(me);
}

/* To another machine: only what TCP takes is counted.  nc -l PORT > /dev/null is enough
 * on the other side; it does not send the data back, so nothing can be checked. */
static void net_away(long me)
{
	struct t_tcp_data_req data = { .prim = T_TCP_DATA_REQ };
	unsigned char *buf = pages((piece + PAGE - 1) / PAGE * PAGE);
	unsigned mine = 0;
	int fd = tcp_open(&mine);

	if (!buf) {
		wrong(me, "connection %ld: no memory", me);
	} else if (fd < 0) {
		wrong(me, "connection %ld could not be made:\n%s", me, pair_step[fd == -2 ? 2 : 1]);
	} else if (tcp_connect(fd, opt_host, opt_port) < 0) {
		wrong(me, "connection %ld: nobody answers at port %u there", me, opt_port);
	} else {
		for (unsigned r = 0; more(me, r); r++) {
			fill(buf, piece, (unsigned)me, w[me].out);
			if (tcp_put(fd, &data, sizeof(data), buf, piece) < 0) {
				wrong(me, "connection %ld: cannot send after %lu bytes", me, (unsigned long)w[me].out);
				break;
			}
			w[me].out += piece;
			w[me].rounds++;
		}
		/* All of it has arrived when the other side has finished too. */
		if (!w[me].why[0] && (tcp_say_end(fd) < 0 || tcp_wait(fd, T_TCP_ORDREL_IND) < 0))
			wrong(me, "connection %ld: the other side did not finish after %lu bytes", me, (unsigned long)w[me].out);
	}
	if (fd >= 0) close(fd);
	end(me);
}

static int load_net(unsigned seconds)
{
	unsigned n = opt_j ? opt_j : opt_host ? 1 : cores, made = 0;
	char text[240];

	piece = opt_s ? opt_s : 1024;
	if (piece > 32 * 1024) piece = 32 * 1024;	/* one message of TCP */
	limit = opt_n;

	if (opt_host) {
		uint64_t took = run(net_away, n, opt_n ? 0 : seconds * 1000u), out = 0;
		for (unsigned i = 0; i < n; i++) out += w[i].out;
		snprintf(text, sizeof(text), "%u connection%s to %u.%u.%u.%u\nport %u, %s MB/s\n%lu bytes sent, not checked",
		         n, s_of(n), opt_host >> 24, opt_host >> 16 & 255, opt_host >> 8 & 255, opt_host & 255, opt_port,
		         tenths(mb_s10(out, took)), (unsigned long)out);
		return say("net", verdict(took, n), text);
	}

	/* First, for a quarter of the time: connections made and ended, one after the other. */
	if (n > NET_J) n = NET_J;
	uint64_t t0 = now_us(), quarter = (uint64_t)seconds * 250000u, made_us;
	net_listener = tcp_listen(&net_port);
	if (net_listener < 0) return say("net", "kappara gave no port to listen at (man load: how many it has)", 0);
	while (!stop && (opt_n ? made < opt_n : now_us() - t0 < quarter)) {
		int to, from, step = tcp_pair(net_listener, net_port, &to, &from);
		if (step) {
			snprintf(text, sizeof(text), "connection %u could not be made:\n%s", made, pair_step[step]);
			close(net_listener);
			return say("net", text, 0);
		}
		int ok = tcp_say_end(to) == 0 && tcp_wait(from, T_TCP_ORDREL_IND) == 0
		      && tcp_say_end(from) == 0 && tcp_wait(to, T_TCP_ORDREL_IND) == 0;
		close(to);
		close(from);
		if (!ok) {
			snprintf(text, sizeof(text), "connection %u did not end as it has to", made);
			close(net_listener);
			return say("net", text, 0);
		}
		made++;
	}
	made_us = now_us() - t0;

	if (pipe(net_turn) < 0 || write(net_turn[1], "t", 1) != 1) {
		close(net_listener);
		return say("net", "no pipe", 0);
	}
	uint64_t took = run(net_writer, n, opt_n ? 0 : seconds * 750u), bytes = 0;
	close(net_listener);
	for (unsigned i = 0; i < n; i++) bytes += w[i + NET_J].in;
	snprintf(text, sizeof(text), "%u connection%s at once, %s MB/s\n%lu connections a second\nmade and ended",
	         n, s_of(n), tenths(mb_s10(bytes, took)), (unsigned long)a_second(made, made_us));
	return say("net", verdict(took, n), text);
}

/* ---- proc: programs, pipes and signals ------------------------------------ */

static void proc_caught(int sig) { (void)sig; _exit(42); }

/* Each round starts four programs. */
static void proc_thread(long me)
{
	for (unsigned r = 0; more(me, r); r++) {
		/* A copy of this program, which ends with a number of its own. */
		int want = 1 + (int)((unsigned)me * 7 + r) % 100, p[2], rc;
		long pid = fork();
		if (pid == 0) _exit(want);
		if (pid < 0) { wrong(me, "thread %ld: fork said no, round %u", me, r); break; }
		if ((rc = wait((int)pid)) != want) {
			wrong(me, "thread %ld: a program ended with %d and not %d, round %u", me, rc, want, r);
			break;
		}

		/* A program that is started, and what it writes comes back through a pipe. */
		char word[24], got[32];
		const char *argv[] = { "echo", word, 0 };
		int n = 0, k;
		snprintf(word, sizeof(word), "load-%ld-%u", me, r);
		if (pipe(p) < 0) { wrong(me, "thread %ld: pipe said no, round %u", me, r); break; }
		pid = fork();
		if (pid == 0) {
			dup2(p[1], 1);
			close(p[0]);
			close(p[1]);
			int echo = execve("/usr/bin/echo", argv);
			_exit(echo < 0 ? 99 : wait(echo));
		}
		close(p[1]);
		while (pid > 0 && n < (int)sizeof(got) - 1 && (k = (int)read(p[0], got + n, sizeof(got) - 1 - (size_t)n)) > 0)
			n += k;
		close(p[0]);
		got[n] = 0;
		if (n && got[n - 1] == '\n') got[n - 1] = 0;
		if (pid < 0) { wrong(me, "thread %ld: fork said no, round %u", me, r); break; }
		if ((rc = wait((int)pid)) != 0 || strcmp(got, word)) {
			wrong(me, "echo %s wrote \"%s\" and ended with %d", word, got, rc);
			break;
		}

		/* A program that waits is told to end by a signal, and ends as its handler says.
		 * It waits in sigsuspend in one round and in a read in the next. */
		char c;
		if (pipe(p) < 0) { wrong(me, "thread %ld: pipe said no, round %u", me, r); break; }
		pid = fork();
		if (pid == 0) {
			struct sigaction sa = { .sa_handler = proc_caught };
			int q[2];
			sys_sigaction(SIGTERM, &sa, 0);
			if (r & 1 && pipe(q) < 0) _exit(98);
			(void)write(p[1], "r", 1);
			for (;;)
				if (r & 1) (void)read(q[0], &c, 1);
				else       sys_sigsuspend(0);
		}
		close(p[1]);		/* or this would wait for ever for a program that Ctrl-C ended */
		if (pid < 0) wrong(me, "thread %ld: fork said no, round %u", me, r);
		else if (read(p[0], &c, 1) != 1) wrong(me, "thread %ld: a program did not say that it is ready, round %u", me, r);
		else if (sys_kill((int)pid, SIGTERM) < 0) wrong(me, "thread %ld: kill said no, round %u", me, r);
		close(p[0]);
		if (pid > 0 && (rc = wait((int)pid)) != 42 && !w[me].why[0])
			wrong(me, "thread %ld: a program ended with %d after the signal and not with 42, round %u", me, rc, r);
		if (w[me].why[0]) break;
		w[me].rounds++;
	}
	end(me);
}

static int load_proc(unsigned seconds)
{
	unsigned n = opt_j ? opt_j : cores;
	char text[200];

	limit = opt_n;
	uint64_t took = run(proc_thread, n, opt_n ? 0 : seconds * 1000u), rounds = 0;
	for (unsigned i = 0; i < n; i++) {
		rounds += w[i].rounds;
		if (!ctrl_c) continue;
		/* It ended the program that this thread was waiting for, too. */
		w[i].why[0] = 0;
		w[i].ended  = 1;
	}
	snprintf(text, sizeof(text), "%u thread%s\n%lu programs a second\nstarted and ended", n, s_of(n),
	         (unsigned long)a_second(rounds * 4, took));
	return say("proc", verdict(took, n), text);
}

/* ---- the command ---------------------------------------------------------- */

static const struct scenario {
	const char *name;
	int       (*fn)(unsigned seconds);
} scenarios[] = {
	{ "cpu", load_cpu }, { "mem", load_mem }, { "fs", load_fs }, { "net", load_net }, { "proc", load_proc },
	{ "sched", load_sched },
};
#define N_SCENARIOS	(sizeof(scenarios) / sizeof(scenarios[0]))
#define N_ALL		5	/* the first ones: mix and all run them */

/* A scenario as a program of its own. */
static void start(unsigned k, unsigned seconds)
{
	long pid = fork();
	if (pid == 0) {
		listen_to_signals();
		_exit(scenarios[k].fn(seconds));
	}
	below[k] = pid;
}

/* 0: it was right.  A scenario that ends in another way than by itself is wrong too. */
static int finish(unsigned k)
{
	char text[80];
	long pid = below[k];
	int rc = pid > 0 ? wait_for(pid) : -1;
	below[k] = 0;
	if (rc == 0 || rc == 1) return rc;
	snprintf(text, sizeof(text), "the scenario itself ended with %d", rc);
	return say(scenarios[k].name, pid < 0 ? "fork said no" : text, 0);
}

static unsigned long size(const char *s)
{
	char *end;
	unsigned long n = (unsigned long)strtol(s, &end, 10);
	return *end == 'k' || *end == 'K' ? n << 10 : *end == 'm' || *end == 'M' ? n << 20 : n;
}

static int usage(void)
{
	puts("usage: load [-t seconds] [-j threads]\n"
	     "            [-s size] [-n rounds]\n"
	     "            [-h address] [-p port]\n"
	     "            [-d directory] [-q]\n"
	     "            scenario ...\n"
	     "scenarios: cpu mem fs net proc sched\n"
	     "  mix  the first five, all at once\n"
	     "  all  the first five, one by one\n"
	     "man load tells more.");
	return 1;
}

int main(int argc, char **argv)
{
	int chosen[N_SCENARIOS] = { 0 }, mix = 0, any = 0, bad = 0, i;
	const char *err;

	for (i = 1; i < argc; i++) {
		const char *a = argv[i];
		if (a[0] == '-' && a[1] && !a[2] && a[1] != 'q') {
			if (++i >= argc) return usage();
			switch (a[1]) {
			case 't': opt_t = (unsigned)atoi(argv[i]); break;
			case 'j': opt_j = (unsigned)atoi(argv[i]); break;
			case 'n': opt_n = (unsigned)atoi(argv[i]); break;
			case 's': opt_s = size(argv[i]); break;
			case 'p': opt_port = (unsigned)atoi(argv[i]); break;
			case 'd': opt_dir = argv[i]; break;
			case 'h':
				if (host_to_ip(argv[i], &opt_host, &err) < 0) {
					printf("load: %s: %s\n", argv[i], err);
					return 1;
				}
				break;
			default: return usage();
			}
		} else if (!strcmp(a, "-q")) {
			opt_q = 1;
		} else if (!strcmp(a, "mix")) {
			mix = any = 1;
		} else if (!strcmp(a, "all")) {
			for (unsigned k = 0; k < N_ALL; k++) chosen[k] = 1;
			any = 1;
			if (!opt_t) opt_t = 2;
		} else {
			unsigned k;
			for (k = 0; k < N_SCENARIOS && strcmp(a, scenarios[k].name); k++)
				;
			if (k == N_SCENARIOS) return usage();
			chosen[k] = any = 1;
		}
	}
	if (!any) return usage();
	if (strlen(opt_dir) > 40) {
		puts("load: the name of the directory is too long");
		return 1;
	}

	cores = (unsigned)number_after("/proc/cpuload", "cores online: ");
	if (!cores || cores > MAX_J) cores = 1;
	if (opt_j > MAX_J) {
		printf("load: %u threads, the most that kappara gives a program\n", MAX_J);
		opt_j = MAX_J;
	}
	unsigned seconds = opt_t ? opt_t : 5;
	long before = free_kb();
	listen_to_signals();
	if (!opt_q) {
		if (opt_n) printf("load: %u cores, %u rounds each\n", cores, opt_n);
		else       printf("load: %u cores, %u seconds each\n", cores, seconds);
	}

	for (unsigned k = 0; k < N_SCENARIOS && !stop; k++)
		if (chosen[k]) {
			start(k, seconds);
			if (finish(k)) bad++;
		}
	if (mix && !stop) {
		if (!opt_q) puts("load: all at the same time");
		in_mix = 1;
		for (unsigned k = 0; k < N_ALL; k++) start(k, seconds);
		for (unsigned k = 0; k < N_ALL; k++)
			if (finish(k)) bad++;
	}

	long after = free_kb();
	if (!opt_q) printf("load: memory free: %ld MB before,\n      %ld MB after\n", before >> 10, after >> 10);
	if (stop) puts("load: stopped");
	if (bad) printf("load: %d WRONG\n", bad);
	else     puts("load: all ok");
	return bad != 0;
}
