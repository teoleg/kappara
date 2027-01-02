/*
 * cmd/load.c -- one test for each kind of work that kappara does
 *
 *     load                               the names of all tests
 *     load net                           those of the network
 *     load net open                      open TCP connections and close them, 5 seconds
 *     load fs write -t 30 -j 8           write files: 8 threads for 30 seconds
 *     load net send -h 192.168.1.5       send data to another machine
 *     load all                           each test, one after the other, 2 seconds each
 *     load mix net send fs write         these two at the same time
 *
 * A test does one kind of work and nothing else.  Before it starts it says what it will do, with
 * how many threads, what it checks and for how long (about()).  What it has to do first, such as
 * writing the file that it is going to read, stands there too.  A wrong byte or number is WRONG,
 * and load then ends with 1.
 *
 * Each test is a program of its own (fork), whose first thread starts the others, watches them and
 * stops them.  So a fault in one test ends only that one, and each has all the threads that kappara
 * gives a program: 31 at one time beside the first (SPAWN_MAX in uts/os/user/user.c).
 *
 * load is written with the C library that the SDK has (docs/DEVELOP.md).  Two things it
 * takes from kappara's source, because the SDK has no threads and no messages of TCP yet:
 * sys_spawn from user/syscall.h, and include/kappara/net/tcp.h.  So `make` builds it into
 * the kernel file, and in kappara's source directory the SDK builds it as well:
 *
 *     build/sdk/bin/kappara-cc -Iinclude cmd/load.c -o load
 */

#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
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
#define PAIRS		15	/* two threads work together: one that sends and one that reads */
#define STUCK_MS	30000	/* nothing has moved for so long: something hangs */
#define PAGE		4096ul

/* What the command line said.  0: the test chooses. */
static unsigned      opt_t, opt_j, opt_n, opt_port = 7777, opt_q;
static unsigned long opt_s;
static uint32_t      opt_host;
static const char   *opt_dir = "/home/load";

static unsigned cores;
static int in_mix;		/* several tests run at the same time */

/* One for each thread of a test.  A thread writes only its own. */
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

/* A signal ends a sleep early.  Then the rest of it is slept. */
static void nap(unsigned ms)
{
	const unsigned t0 = now_ms();
	for (unsigned slept = 0; slept < ms; slept = now_ms() - t0)
		(void)poll(NULL, 0, (int)(ms - slept));
}

/* Is there something to read within `ms` milliseconds?  The tests ask this only after a read of a
 * file with O_NONBLOCK has said that there is nothing yet.  So they do not count the work of poll
 * where they measure something else. */
static int comes(int fd, int ms)
{
	struct pollfd in = { .fd = fd, .events = POLLIN };
	return poll(&in, 1, ms) > 0 && (in.revents & POLLIN);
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

/* ---- what a test says ---------------------------------------------------- */

/* A line of a phone has some 45 places.  Everything goes out in one write, because the tests of a
 * mix write at the same time. */
#define WIDE	44
#define HEAD	8
struct text { char s[700]; int n; };

static void put(struct text *t, char c) { if (t->n < (int)sizeof(t->s)) t->s[t->n++] = c; }

static void add(struct text *t, const char *head, const char *words)
{
	int at = 0, n;
	for (; *head; at++) put(t, *head++);
	for (; at < HEAD; at++) put(t, ' ');
	while (*words) {
		for (n = 0; words[n] && words[n] != ' '; n++) ;
		if (at > HEAD && at + 1 + n > WIDE)
			for (put(t, '\n'), at = 0; at < HEAD; at++) put(t, ' ');
		else if (at > HEAD) { put(t, ' '); at++; }
		for (; n; n--, at++) put(t, *words++);
		while (*words == ' ') words++;
	}
	put(t, '\n');
}

static const struct kind {
	const char *of, *type;		/* load net open.  A subsystem with one test has no type. */
	int       (*fn)(unsigned seconds);
	const char *list;		/* in the list of all */
	const char *does, *checks;	/* before it starts */
} *kind;				/* the one that runs */
static unsigned number, numbers;	/* it is the third of 16 */
static const char *does, *checks;	/* else than usual, because of an option */

static char with[160];		/* with how many threads, and so on */

/* So many threads as -j says, or `usual`, and `most` at most. */
static unsigned how_many(unsigned usual, unsigned most, const char *what)
{
	const unsigned want = opt_j ? opt_j : usual, n = want < most ? want : most;
	snprintf(with, sizeof(with), "%u %s%s%s", n, what, s_of(n), want > most ? ", the most there can be" : "");
	return n;
}

static void also(const char *fmt, ...)
{
	const size_t n = strlen(with);
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(with + n, sizeof(with) - n, fmt, ap);
	va_end(ap);
}

static const char *name_of(const struct kind *k)
{
	static char name[24];
	snprintf(name, sizeof(name), "%s%s%s", k->of, *k->type ? " " : "", k->type);
	return name;
}

/* What the test is about to do.  It says so before it starts. */
static void about(unsigned seconds)
{
	struct text t = { .n = 0 };
	char line[80];
	if (opt_q) return;
	if (numbers > 1) snprintf(line, sizeof(line), "%s, %u of %u", name_of(kind), number, numbers);
	else             snprintf(line, sizeof(line), "%s", name_of(kind));
	if (number > 1 && !in_mix) put(&t, '\n');
	add(&t, "Test:", line);
	add(&t, "Does:", does ? does : kind->does);
	add(&t, "With:", with);
	add(&t, "Checks:", checks ? checks : kind->checks);
	if (opt_n) snprintf(line, sizeof(line), "%u round%s each. Ctrl-C ends it", opt_n, s_of(opt_n));
	else       snprintf(line, sizeof(line), "%u second%s. Ctrl-C ends it", seconds, s_of(seconds));
	add(&t, "Time:", line);
	(void)write(1, t.s, (size_t)t.n);
}

/* The result.  Returns what the test ends with: 0 when all was right, 1 when something was
 * wrong.  In a mix the name stands in front, because the results come in any order. */
static int say(const char *why, const char *fmt, ...)
{
	struct text t = { .n = 0 };
	char line[300];
	int n = opt_q || in_mix ? snprintf(line, sizeof(line), "%s: ", name_of(kind)) : 0;
	n += snprintf(line + n, sizeof(line) - (size_t)n, why ? "WRONG, " : "ok, ");
	va_list ap;
	va_start(ap, fmt);
	if (why) snprintf(line + n, sizeof(line) - (size_t)n, "%s", why);
	else     vsnprintf(line + n, sizeof(line) - (size_t)n, fmt, ap);
	va_end(ap);
	if (opt_q || in_mix) {
		for (const char *c = line; *c; c++) put(&t, *c);
		put(&t, '\n');
	} else {
		add(&t, "Result:", line);
	}
	(void)write(1, t.s, (size_t)t.n);
	return why != 0;
}

/* ---- Ctrl-C, and Ctrl-Z with fg ------------------------------------------- */

/* Ctrl-C reaches load and the tests, which are programs of the same job.  In each the
 * first thread tells the others to end their round.  Each test still says what it
 * found.  A signal that comes from kill reaches load alone, so load passes it on. */
#define BELOW	20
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

/* ---- the threads of a test ------------------------------------------------- */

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

/* What was wrong in the threads of a test; 0 when nothing was. */
static const char *verdict(uint64_t took, unsigned threads)
{
	if (!took) return "nothing moved for 30 seconds: something hangs";
	for (unsigned i = 0; i <= MAX_J; i++)
		if (w[i].why[0]) return w[i].why;
	for (unsigned i = 0; i < threads; i++)
		if (w[i].ended != 1) return "a thread did not end";
	return 0;
}


static uint64_t rounds_of(unsigned n)
{
	uint64_t rounds = 0;
	for (unsigned i = 0; i < n; i++) rounds += w[i].rounds;
	return rounds;
}

static uint64_t ms_of(unsigned seconds) { return opt_n ? 0 : seconds * 1000u; }

/* The bytes of one piece: what -s says or `usual`, and `most` at most. */
static void piece_of(unsigned long usual, unsigned long most)
{
	const unsigned long want = opt_s ? opt_s : usual;
	const char *more = opt_s > most ? ", the most there can be" : "";
	piece = want < most ? want : most;
	if (piece < 1024) also(" of %lu bytes%s", piece, more);
	else              also(" of %lu KB%s", piece >> 10, more);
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

static int test_cpu(unsigned seconds)
{
	const unsigned n = how_many(cores, MAX_J, "thread");
	also(" on %u core%s", cores, s_of(cores));
	if (in_mix) does = "each thread computes";	/* the others work too: nothing to compare */
	about(seconds);

	for (unsigned i = 0; i < n; i++) cpu_want[i] = cpu_steps((uint64_t)i + 1, CPU_STEPS);
	uint64_t t0 = now_us(), alone_rounds = 0;
	volatile uint64_t sum = 0;
	while (!in_mix && !stop && now_us() - t0 < 200000u) {
		sum += cpu_steps(1, CPU_STEPS);
		alone_rounds++;
	}
	const uint64_t alone = now_us() - t0;

	const uint64_t took = run(cpu_thread, n, ms_of(seconds)), rounds = rounds_of(n);
	const unsigned long speed = (unsigned long)a_second(rounds * (CPU_STEPS / 1000u), took) / 1000u;
	if (!alone_rounds) return say(verdict(took, n), "%lu million steps a second", speed);
	return say(verdict(took, n), "%s times as much as one thread, %lu million steps a second",
	           tenths(took ? rounds * alone * 10u / (alone_rounds * took) : 0), speed);
}

/* ---- sched: who gets how much of the cores, and how fast they change -------- */

#define SCHED_LOOKS	1000u	/* in one round */
#define SCHED_WORKS_MS	40	/* the last thread computes for so long, naps and goes on */

/* How long each thread had a core, and how long it waited for one at most, in ticks of the clock. */
static struct { uint64_t had, waited; } sched_got[MAX_J];
static long sched_naps;		/* the number of the thread that naps; -1: none does */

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
				(void)poll(NULL, 0, 10);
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

/* "System V" is what the phone app calls the class TS. */
static const char *scheduler(void)
{
	char name[PC_CLNMSZ] = "?";
	(void)sys_priocntl(0, 0, PC_GETDFLCL, name);
	return strcmp(name, "TS") ? "EEVDF" : "System V";
}

/* n busy threads, and one more that naps when `naps` is set. */
static uint64_t sched_run(unsigned n, int naps, unsigned seconds, uint64_t *least, uint64_t *most, uint64_t *waited)
{
	for (unsigned i = 0; i <= n; i++) cpu_want[i] = cpu_steps((uint64_t)i + 1, CPU_STEPS);
	sched_naps = naps ? (long)n : -1;
	const uint64_t took = run(sched_thread, n + (unsigned)naps, seconds * 1000u);
	*least = ~0ull;
	*most = *waited = 0;
	for (unsigned i = 0; i < n; i++) {
		if (sched_got[i].had < *least)     *least  = sched_got[i].had;
		if (sched_got[i].had > *most)      *most   = sched_got[i].had;
		if (sched_got[i].waited > *waited) *waited = sched_got[i].waited;
	}
	return took;
}

static int test_share(unsigned seconds)
{
	const unsigned n = how_many(2 * cores, MAX_J, "thread");
	uint64_t least, most, waited;
	also(" on %u core%s, scheduler %s", cores, s_of(cores), scheduler());
	about(seconds);
	const uint64_t took = sched_run(n, 0, seconds, &least, &most, &waited);
	return say(verdict(took, n), "each thread had a core for %s to %s seconds, and the longest wait was %lu ms",
	           seconds_of(least), seconds_of(most), (unsigned long)(waited * 1000u / ticks_a_second()));
}

static int test_nap(unsigned seconds)
{
	const unsigned n = how_many(2 * cores, MAX_J - 1, "busy thread");
	uint64_t least, most, waited;
	also(" and 1 that naps, on %u core%s, scheduler %s", cores, s_of(cores), scheduler());
	about(seconds);
	const uint64_t took = sched_run(n, 1, seconds, &least, &most, &waited);
	return say(verdict(took, n + 1), "the one that naps had a core for %s seconds, each of the others for %s to %s",
	           seconds_of(sched_got[n].had), seconds_of(least), seconds_of(most));
}

/* Two threads work together.  The first, number me, makes the pipes and starts the second, number
 * me + PAIRS.  A thread that is started gets a copy of the open files. */
static int pair_pipe[PAIRS][2][2];	/* there and back */

static int start_other(long me, void (*fn)(long))
{
	tid_of[me + PAIRS] = sys_spawn(fn, me + PAIRS);
	if (tid_of[me + PAIRS] < 0) wrong(me, "kappara did not start the second thread of pair %ld", me);
	return tid_of[me + PAIRS] >= 0;
}

static void wait_for_other(long me)
{
	sys_wait((int)tid_of[me + PAIRS]);
	while (!w[me + PAIRS].ended) sys_yield();
}

static void switch_back(long me)
{
	const long k = me - PAIRS;
	unsigned char c;
	close(pair_pipe[k][0][1]);		/* so that the read ends when the other one has ended */
	while (read(pair_pipe[k][0][0], &c, 1) == 1) {
		c++;
		if (write(pair_pipe[k][1][1], &c, 1) != 1) break;
	}
	end(me);
}

static void switch_thread(long me)
{
	unsigned char c = 0, back = 0;
	if (pipe(pair_pipe[me][0]) < 0 || pipe(pair_pipe[me][1]) < 0) {
		wrong(me, "pair %ld got no pipe", me);
	} else if (start_other(me, switch_back)) {
		for (unsigned r = 0; more(me, r); r++) {
			if (write(pair_pipe[me][0][1], &c, 1) != 1 || read(pair_pipe[me][1][0], &back, 1) != 1)
				wrong(me, "pair %ld: the byte did not come back, pass %u", me, r);
			else if (back != (unsigned char)(c + 1))
				wrong(me, "pair %ld: %u went and %u came back, pass %u", me, c, back, r);
			else
				w[me].rounds++;
			c = back;
		}
		close(pair_pipe[me][0][1]);
		wait_for_other(me);
	}
	end(me);
}

static int test_switch(unsigned seconds)
{
	const unsigned n = how_many(cores, PAIRS, "pair");
	also(" of threads, scheduler %s", scheduler());
	about(seconds);
	const uint64_t took = run(switch_thread, n, ms_of(seconds));
	return say(verdict(took, n), "%lu wake-ups a second", (unsigned long)a_second(2 * rounds_of(n), took));
}

/* ---- mem: pages of memory --------------------------------------------------- */

/* All threads together hold at most half of the addresses that a program has for mmap at one
 * time, and at most half of the memory that is free. */
#define MEM_WINDOW	(128ul << 20)

static void mem_piece(unsigned n, unsigned long usual)
{
	const long room = free_kb();
	unsigned long most = MEM_WINDOW / 2 / n;
	if (room > 0 && most > (unsigned long)room * 1024 / 2 / n) most = (unsigned long)room * 1024 / 2 / n;
	most = most / PAGE * PAGE;
	if (opt_s) opt_s = (opt_s + PAGE - 1) / PAGE * PAGE;
	also(", block%s", s_of(n));
	piece_of(usual, most);
}

/* A number is left in each page, so that a page that comes again without being emptied shows. */
static void take_thread(long me)
{
	for (unsigned r = 0; more(me, r); r++) {
		volatile uint64_t *p = pages(piece);
		if (!p) { wrong(me, "thread %ld: no memory for block %u", me, r); break; }
		for (unsigned long at = 0; at < piece / 8; at += PAGE / 8) {
			if (p[at]) wrong(me, "thread %ld: a page of block %u was not empty", me, r);
			p[at] = ~0ull;
		}
		if (munmap((void *)p, piece) < 0) wrong(me, "thread %ld: block %u could not be given back", me, r);
		w[me].rounds++;
	}
	end(me);
}

static int test_take(unsigned seconds)
{
	const unsigned n = how_many(cores, MAX_J, "thread");
	mem_piece(n, 256 * 1024);
	about(seconds);
	const uint64_t took = run(take_thread, n, ms_of(seconds));
	return say(verdict(took, n), "%lu blocks a second", (unsigned long)a_second(rounds_of(n), took));
}

static void mem_thread(long me)
{
	volatile uint64_t *p = pages(piece);
	if (!p) wrong(me, "thread %ld: no memory for its block", me);
	for (unsigned r = 0; more(me, r); r++) {
		const uint64_t first = ((uint64_t)me << 48) + ((uint64_t)r << 24);
		for (unsigned long i = 0; i < piece / 8; i++) p[i] = first + i;
		for (unsigned long i = 0; i < piece / 8; i++)
			if (p[i] != first + i) {
				wrong(me, "thread %ld: number %lu changed by itself, round %u", me, i, r);
				break;
			}
		w[me].rounds++;
	}
	if (p) munmap((void *)p, piece);
	end(me);
}

static int test_write(unsigned seconds)
{
	const unsigned n = how_many(cores, MAX_J, "thread");
	mem_piece(n, 1024 * 1024);
	about(seconds);
	const uint64_t took = run(mem_thread, n, ms_of(seconds));
	return say(verdict(took, n), "%s MB/s written, and as much read back", tenths(mb_s10(rounds_of(n) * piece, took)));
}

/* ---- fs: files --------------------------------------------------------------- */

#define FILE_MOST	256	/* pieces of a file */
static unsigned file_pieces;
static int fs_made;		/* opt_dir was not there */

/* Each thread has a directory of its own, with one file. */
static void fs_names(long me, char *dir, char *path)
{
	snprintf(dir, 64, "%s/load-t%ld", opt_dir, me);
	snprintf(path, 80, "%s/load-data", dir);
}

/* Also what a run that was cut off has left. */
static void fs_sweep(void)
{
	char dir[64], path[80];
	for (long i = 0; i < MAX_J; i++) {
		fs_names(i, dir, path);
		unlink(path);
		rmdir(dir);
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

/* The directories of the threads, and how big a file may be: all together take half of what is
 * free at most.  Returns what is wrong, or 0. */
static const char *fs_begin(unsigned n, unsigned long usual, unsigned pieces)
{
	static char text[100];
	char dir[64], path[80];
	const long room = fs_free_kb(opt_dir);
	fs_made = mkdir(opt_dir) == 0;
	if (room < 0) {
		snprintf(text, sizeof(text), "%s is not on a disk (see mount)", opt_dir);
		return text;
	}
	fs_sweep();
	piece = opt_s ? opt_s : usual;
	const unsigned long most = (unsigned long)room * 1024 / 2 / n;
	if (piece > most) piece = most / 512 * 512;
	file_pieces = piece ? (unsigned)(most / piece) : 0;
	if (file_pieces > pieces) file_pieces = pieces;
	for (unsigned i = 0; file_pieces && i < n; i++) {
		fs_names(i, dir, path);
		if (mkdir(dir) == 0) continue;
		snprintf(text, sizeof(text), "cannot make %s", dir);
		return text;
	}
	if (file_pieces) return 0;
	snprintf(text, sizeof(text), "%s has no room: %ld KB free", opt_dir, room);
	return text;
}

static void fs_end(void)
{
	fs_sweep();
	if (fs_made) rmdir(opt_dir);
}

static void create_thread(long me)
{
	char dir[64], path[80], list[80];
	fs_names(me, dir, path);
	for (unsigned r = 0; more(me, r); r++) {
		if (creat(path) < 0) wrong(me, "cannot create %s, round %u", path, r);
		else if (ls(dir, list, sizeof(list)) <= 0) wrong(me, "%s was created and is not there, round %u", path, r);
		else if (unlink(path) < 0) wrong(me, "cannot remove %s, round %u", path, r);
		else if (ls(dir, list, sizeof(list)) != 0) wrong(me, "%s was removed and is still there, round %u", path, r);
		w[me].rounds++;
	}
	end(me);
}

static int test_create(unsigned seconds)
{
	const unsigned n = how_many(cores, MAX_J, "thread");
	const char *why = fs_begin(n, 4096, 1);
	also(", in %s", opt_dir);
	about(seconds);
	const uint64_t took = why ? 0 : run(create_thread, n, ms_of(seconds));
	fs_end();
	return say(why ? why : verdict(took, n), "%lu files a second", (unsigned long)a_second(rounds_of(n), took));
}

/* Piece number p of the file, as it has to be when it was written for the who-th time. */
static int write_piece(long me, int fd, unsigned char *buf, unsigned long len, unsigned who, uint64_t at)
{
	fill(buf, len, who, at);
	const long n = write(fd, buf, len);
	if (n != (long)len) wrong(me, "thread %ld: %ld of %lu bytes were written, at %lu", me, n, len, (unsigned long)at);
	return n == (long)len;
}

/* The whole file is read once, and each byte compared. */
static void read_file(long me, const char *path, unsigned char *buf, unsigned long len, unsigned who, int count)
{
	const uint64_t all = (uint64_t)piece * file_pieces;
	uint64_t at = 0;
	long n = 0;
	const int fd = open(path, 0);
	if (fd < 0) { wrong(me, "cannot open %s", path); return; }
	while (at < all && (n = read(fd, buf, all - at < len ? all - at : len)) > 0) {
		const long bad = differs(buf, (unsigned long)n, who, at);
		if (bad >= 0) {
			wrong(me, "%s: byte %lu is %u and not %u", path, (unsigned long)(at + (uint64_t)bad), buf[bad],
			      pattern(who, at + (uint64_t)bad));
			break;
		}
		at += (uint64_t)n;
		if (count) w[me].in += (uint64_t)n;
	}
	if (at < all && !w[me].why[0]) wrong(me, "%s ends after %lu of %lu bytes", path, (unsigned long)at, (unsigned long)all);
	else if (!w[me].why[0] && read(fd, buf, 1) > 0) wrong(me, "%s is longer than what was written", path);
	close(fd);
}

static void write_thread(long me)
{
	char dir[64], path[80];
	unsigned char *buf = pages((piece + PAGE - 1) / PAGE * PAGE);
	unsigned r;
	fs_names(me, dir, path);
	if (!buf) wrong(me, "thread %ld: no memory for a piece", me);
	else if (creat(path) < 0) wrong(me, "cannot create %s", path);
	for (r = 0; more(me, r); r++) {
		const int fd = open(path, O_TRUNC);
		if (fd < 0) { wrong(me, "cannot open %s, round %u", path, r); break; }
		for (unsigned p = 0; p < file_pieces; p++) {
			if (!write_piece(me, fd, buf, piece, (unsigned)me * 1000u + r, (uint64_t)p * piece)) break;
			w[me].out += piece;
		}
		close(fd);
	}
	if (r && !w[me].why[0]) read_file(me, path, buf, piece, (unsigned)me * 1000u + r - 1, 0);
	end(me);
}

static void file_text(void)
{
	const unsigned long all = piece * file_pieces;
	also(", in %s", opt_dir);
	if (!all) return;			/* fs_begin says why */
	also(", each with a file of %lu KB, in pieces of ", (all + 1023) >> 10);
	if (piece < 1024) also("%lu bytes", piece);
	else              also("%lu KB", piece >> 10);
}

static uint64_t sum_of(unsigned n, int in)
{
	uint64_t sum = 0;
	for (unsigned i = 0; i < n; i++) sum += in ? w[i].in : w[i].out;
	return sum;
}

static int test_fwrite(unsigned seconds)
{
	const unsigned n = how_many(cores, MAX_J, "thread");
	const char *why = fs_begin(n, 4096, FILE_MOST);
	file_text();
	about(seconds);
	const uint64_t took = why ? 0 : run(write_thread, n, ms_of(seconds));
	fs_end();
	return say(why ? why : verdict(took, n), "%s MB/s written", tenths(mb_s10(sum_of(n, 0), took)));
}

static void read_thread(long me)
{
	char dir[64], path[80];
	unsigned char *buf = pages((piece + PAGE - 1) / PAGE * PAGE);
	fs_names(me, dir, path);
	if (!buf) wrong(me, "thread %ld: no memory for a piece", me);
	for (unsigned r = 0; more(me, r); r++) read_file(me, path, buf, piece, (unsigned)me * 1000u, 1);
	end(me);
}

/* The files are there before the clock runs.  Big pieces: a write waits for the disk. */
static const char *files_to_read(unsigned n)
{
	const unsigned long all = piece * file_pieces, big = 64 * 1024;
	unsigned char *buf = pages(big);
	char dir[64], path[80];
	memset(w, 0, sizeof(w));
	for (unsigned i = 0; buf && i < n && !stop; i++) {
		fs_names(i, dir, path);
		int fd = creat(path) < 0 ? -1 : open(path, 2);
		if (fd < 0) return "cannot write the files that it is going to read";
		for (unsigned long at = 0; at < all; at += big)
			if (!write_piece(i, fd, buf, all - at < big ? all - at : big, i * 1000u, at)) break;
		close(fd);
		if (w[i].why[0]) return w[i].why;
	}
	return buf ? 0 : "no memory for the files that it is going to read";
}

static int test_fread(unsigned seconds)
{
	const unsigned n = how_many(cores, MAX_J, "thread");
	const char *why = fs_begin(n, 4096, FILE_MOST);
	file_text();
	about(seconds);
	if (!why) why = files_to_read(n);
	const uint64_t took = why ? 0 : run(read_thread, n, ms_of(seconds));
	fs_end();
	return say(why ? why : verdict(took, n), "%s MB/s read", tenths(mb_s10(sum_of(n, 1), took)));
}

/* ---- net: TCP ------------------------------------------------------------ */

/* No step of making or ending a connection waits longer than this.  The stream has O_NONBLOCK for so
 * long.  While data goes through it, it has not: then each call waits as long as it takes, and run()
 * sees it when nothing moves. */
#define NET_WAIT_MS	15000

static int tcp_next(int fd, struct strbuf *c, struct strbuf *d)
{
	int flags = 0;
	while (getmsg(fd, c, d, &flags) < 0)
		if (!comes(fd, NET_WAIT_MS)) return -1;
	return 0;
}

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
	if (tcp_next(fd, &c, &d) < 0) return -1;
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
	int fd = open("/dev/tcp", 2 | O_NONBLOCK);
	if (fd < 0) return -1;
	if (!port) return fd;
	struct t_tcp_bind_req req = { .prim = T_TCP_BIND_REQ, .port = (uint16_t)*port };
	struct t_tcp_bind_ack ack = { 0 };
	struct strbuf c = { .maxlen = sizeof(ack), .len = 0, .buf = &ack };
	if (tcp_put(fd, &req, sizeof(req), 0, 0) < 0 || tcp_next(fd, &c, NULL) < 0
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
static struct conn { int to, from; } conn[PAIRS];

/* The end that was asked: it reads until the other end has finished, and checks. */
static void net_reader(long me)
{
	long c = me - PAIRS;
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
		wrong(me, "connection %ld: the pipe that says whose turn it is gave nothing", me);
		step = -1;
	} else {
		if (!buf) wrong(me, "connection %ld: no memory", me);
		else if (net_broken) step = -1;		/* another one has said why */
		else if ((step = tcp_pair(net_listener, net_port, &c->to, &c->from)))
			wrong(me, "connection %ld could not be made: %s", me, pair_step[step]);
		if (step > 0) net_broken = 1;
		(void)write(net_turn[1], &turn, 1);
	}

	if (buf && !step) {
		(void)fcntl(c->to, F_SETFL, 0);
		(void)fcntl(c->from, F_SETFL, 0);
		long reader = tid_of[me + PAIRS] = sys_spawn(net_reader, me + PAIRS);
		if (reader < 0) wrong(me, "kappara did not start the reader of connection %ld", me);
		for (unsigned r = 0; reader >= 0 && more(me, r) && !w[me + PAIRS].why[0]; r++) {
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
			int ended = tcp_say_end(c->to) == 0 && fcntl(c->to, F_SETFL, O_NONBLOCK) == 0
			         && tcp_wait(c->to, T_TCP_ORDREL_IND) == 0;
			if (!ended) {
				/* The reader may wait for ever now.  A reset ends that. */
				struct t_tcp_discon_req cut = { .prim = T_TCP_DISCON_REQ };
				tcp_put(c->to, &cut, sizeof(cut), 0, 0);
			}
			sys_wait((int)reader);
			while (!w[me + PAIRS].ended) sys_yield();
			if (w[me].why[0] || w[me + PAIRS].why[0]) ;
			else if (!ended) wrong(me, "connection %ld did not end in 15 seconds", me);
			else if (w[me + PAIRS].in != at)
				wrong(me, "connection %ld: %lu bytes sent, %lu arrived", me, (unsigned long)at,
				      (unsigned long)w[me + PAIRS].in);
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
		wrong(me, "connection %ld could not be made: %s", me, pair_step[fd == -2 ? 2 : 1]);
	} else if (tcp_connect(fd, opt_host, opt_port) < 0) {
		wrong(me, "connection %ld: nobody answers at port %u there", me, opt_port);
	} else {
		(void)fcntl(fd, F_SETFL, 0);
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
		if (!w[me].why[0] && (tcp_say_end(fd) < 0 || fcntl(fd, F_SETFL, O_NONBLOCK) < 0
		                      || tcp_wait(fd, T_TCP_ORDREL_IND) < 0))
			wrong(me, "connection %ld: the other side did not finish after %lu bytes", me, (unsigned long)w[me].out);
	}
	if (fd >= 0) close(fd);
	end(me);
}

/* Each thread has a listening end of its own, so nobody waits for another one. */
static void open_thread(long me)
{
	unsigned port = 0;
	const int listener = tcp_listen(&port);
	if (listener < 0) wrong(me, "thread %ld: kappara gave no port to listen at (man load: how many it has)", me);
	for (unsigned r = 0; more(me, r); r++) {
		int to, from;
		const int step = tcp_pair(listener, port, &to, &from);
		if (step) {
			wrong(me, "connection %u of thread %ld could not be made: %s", r, me, pair_step[step]);
			break;
		}
		if (tcp_say_end(to) < 0 || tcp_wait(from, T_TCP_ORDREL_IND) < 0
		 || tcp_say_end(from) < 0 || tcp_wait(to, T_TCP_ORDREL_IND) < 0)
			wrong(me, "connection %u of thread %ld did not end as it has to", r, me);
		close(to);
		close(from);
		w[me].rounds++;
	}
	if (listener >= 0) close(listener);
	end(me);
}

static int test_open(unsigned seconds)
{
	const unsigned n = how_many(cores, PAIRS, "thread");
	about(seconds);
	const uint64_t took = run(open_thread, n, ms_of(seconds));
	return say(verdict(took, n), "%lu connections a second", (unsigned long)a_second(rounds_of(n), took));
}

/* To another machine.  nc -l PORT > /dev/null is enough there; it does not send the data back. */
static int send_away(unsigned seconds)
{
	const unsigned n = how_many(1, MAX_J, "connection");
	static char text[120];
	also(", pieces");
	piece_of(1024, 32 * 1024);
	snprintf(text, sizeof(text), "sends data through TCP to %u.%u.%u.%u, port %u", opt_host >> 24, opt_host >> 16 & 255,
	         opt_host >> 8 & 255, opt_host & 255, opt_port);
	does = text;
	checks = "the other side takes all of it";
	about(seconds);
	const uint64_t took = run(net_away, n, ms_of(seconds)), out = sum_of(n, 0);
	return say(verdict(took, n), "%s MB/s, %lu bytes sent", tenths(mb_s10(out, took)), (unsigned long)out);
}

static int test_send(unsigned seconds)
{
	if (opt_host) return send_away(seconds);
	const unsigned n = how_many(cores, PAIRS, "connection");
	also(", pieces");
	piece_of(1024, 32 * 1024);		/* one message of TCP at most */
	about(seconds);
	net_listener = tcp_listen(&net_port);
	if (net_listener < 0) return say("kappara gave no port to listen at (man load: how many it has)", 0);
	if (pipe(net_turn) < 0 || write(net_turn[1], "t", 1) != 1) return say("no pipe", 0);
	const uint64_t took = run(net_writer, n, ms_of(seconds));
	uint64_t bytes = 0;
	close(net_listener);
	for (unsigned i = 0; i < n; i++) bytes += w[i + PAIRS].in;
	return say(verdict(took, n), "%s MB/s", tenths(mb_s10(bytes, took)));
}

/* ---- streams: a pipe is a stream in kappara, as in System V ------------------- */

static void pipe_reader(long me)
{
	const long k = me - PAIRS;
	unsigned char *buf = pages(64 * 1024);
	uint64_t at = 0;
	long n;
	close(pair_pipe[k][0][1]);
	if (!buf) wrong(me, "pipe %ld: no memory", k);
	while (!w[me].why[0] && (n = read(pair_pipe[k][0][0], buf, 64 * 1024)) > 0) {
		const long bad = differs(buf, (unsigned long)n, (unsigned)k, at);
		if (bad >= 0) wrong(me, "pipe %ld: byte %lu is %u and not %u", k, (unsigned long)(at + (uint64_t)bad),
		                    buf[bad], pattern((unsigned)k, at + (uint64_t)bad));
		at += (uint64_t)n;
		w[me].in = at;
	}
	end(me);
}

static void pipe_writer(long me)
{
	unsigned char *buf = pages((piece + PAGE - 1) / PAGE * PAGE);
	uint64_t at = 0;
	if (!buf || pipe(pair_pipe[me][0]) < 0) {
		wrong(me, "pipe %ld: kappara gave none", me);
	} else if (start_other(me, pipe_reader)) {
		close(pair_pipe[me][0][0]);
		for (unsigned r = 0; more(me, r) && !w[me + PAIRS].why[0]; r++) {
			fill(buf, piece, (unsigned)me, at);
			const long n = write(pair_pipe[me][0][1], buf, piece);
			if (n != (long)piece) wrong(me, "pipe %ld took %ld of %lu bytes", me, n, piece);
			if (n > 0) at += (uint64_t)n;
			w[me].out = at;
		}
		close(pair_pipe[me][0][1]);
		wait_for_other(me);
		if (!w[me].why[0] && !w[me + PAIRS].why[0] && w[me + PAIRS].in != at)
			wrong(me, "pipe %ld: %lu bytes went in, %lu came out", me, (unsigned long)at,
			      (unsigned long)w[me + PAIRS].in);
	}
	end(me);
}

static int test_pipe(unsigned seconds)
{
	const unsigned n = how_many(cores, PAIRS, "pipe");
	also(", pieces");
	piece_of(4096, 1024 * 1024);
	about(seconds);
	const uint64_t took = run(pipe_writer, n, ms_of(seconds));
	return say(verdict(took, n), "%s MB/s", tenths(mb_s10(sum_of(n, 0), took)));
}

/* A letter goes through the stream and comes back from the driver loop. */
static int through(int fd, char c)
{
	char back = 0;
	if (write(fd, &c, 1) != 1) return -1;
	long n = read(fd, &back, 1);
	if (n < 0 && comes(fd, 2000)) n = read(fd, &back, 1);
	return n == 1 ? back : -1;
}

static void push_thread(long me)
{
	const long upper = (long)(unsigned long)"upper";
	const int fd = open("/dev/loop", 2 | O_NONBLOCK);
	if (fd < 0) wrong(me, "thread %ld: cannot open /dev/loop", me);
	for (unsigned r = 0; more(me, r); r++) {
		const char c = (char)('a' + r % 26);
		int back;
		if (ioctl(fd, I_PUSH, upper) < 0) wrong(me, "thread %ld: the module did not go on, round %u", me, r);
		else if ((back = through(fd, c)) != c - 'a' + 'A') wrong(me, "with the module %c came back as %d, round %u", c, back, r);
		else if (ioctl(fd, I_POP, 0) < 0) wrong(me, "thread %ld: the module did not come off, round %u", me, r);
		else if ((back = through(fd, c)) != c) wrong(me, "without the module %c came back as %d, round %u", c, back, r);
		w[me].rounds++;
	}
	if (fd >= 0) close(fd);
	end(me);
}

static int test_push(unsigned seconds)
{
	const unsigned n = how_many(cores, MAX_J, "thread");
	also(", each with its own stream");
	about(seconds);
	const uint64_t took = run(push_thread, n, ms_of(seconds));
	return say(verdict(took, n), "%lu times a second on and off", (unsigned long)a_second(rounds_of(n), took));
}

/* ---- proc: programs and signals -------------------------------------------------- */

/* Ctrl-C reaches the programs that were started too, and ends them. */
static const char *proc_verdict(uint64_t took, unsigned n)
{
	for (unsigned i = 0; ctrl_c && i < n; i++) {
		w[i].why[0] = 0;
		w[i].ended  = 1;
	}
	return verdict(took, n);
}

static void fork_thread(long me)
{
	for (unsigned r = 0; more(me, r); r++) {
		const int want = 1 + (int)((unsigned)me * 7 + r) % 100;
		const long pid = fork();
		if (pid == 0) _exit(want);
		if (pid < 0) { wrong(me, "thread %ld: fork said no, round %u", me, r); break; }
		const int rc = wait((int)pid);
		if (rc != want) wrong(me, "thread %ld: a copy ended with %d and not %d, round %u", me, rc, want, r);
		w[me].rounds++;
	}
	end(me);
}

static int test_fork(unsigned seconds)
{
	const unsigned n = how_many(cores, MAX_J, "thread");
	about(seconds);
	const uint64_t took = run(fork_thread, n, ms_of(seconds));
	return say(proc_verdict(took, n), "%lu copies a second", (unsigned long)a_second(rounds_of(n), took));
}

/* The program gets this thread's open files, so what it writes goes into the pipe. */
static void exec_thread(long me)
{
	for (unsigned r = 0; more(me, r); r++) {
		char word[24], got[32];
		const char *argv[] = { "echo", word, 0 };
		int p[2], n = 0, k;
		snprintf(word, sizeof(word), "load-%ld-%u", me, r);
		if (pipe(p) < 0) { wrong(me, "thread %ld: no pipe, round %u", me, r); break; }
		dup2(p[1], 1);
		close(p[1]);
		const int pid = execve("/usr/bin/echo", argv);
		dup2(2, 1);			/* the pipe ends when echo does */
		while (pid >= 0 && n < (int)sizeof(got) - 1 && (k = (int)read(p[0], got + n, sizeof(got) - 1 - (size_t)n)) > 0)
			n += k;
		close(p[0]);
		got[n] = 0;
		if (n && got[n - 1] == '\n') got[n - 1] = 0;
		if (pid < 0) { wrong(me, "thread %ld: echo did not start, round %u", me, r); break; }
		const int rc = wait(pid);
		if (rc || strcmp(got, word)) wrong(me, "echo %s wrote \"%s\" and ended with %d", word, got, rc);
		w[me].rounds++;
	}
	end(me);
}

static int test_exec(unsigned seconds)
{
	const unsigned n = how_many(cores, MAX_J, "thread");
	about(seconds);
	const uint64_t took = run(exec_thread, n, ms_of(seconds));
	return say(proc_verdict(took, n), "%lu programs a second", (unsigned long)a_second(rounds_of(n), took));
}

/* SIGPIPE, which nobody else sends here: both ends of the two pipes stay open. */
#ifndef SIG_IGN
#define SIG_IGN		((void (*)(int))1)	/* <signal.h> */
#endif
static int answer_to;
static void answers(int sig) { char c = (char)sig; (void)write(answer_to, &c, 1); }

static void signal_thread(long me)
{
	int to[2], from[2];	/* the program waits at `to`, and its handler writes into `from` */
	long pid = -1;
	char c = 0;
	if (pipe(to) < 0 || pipe(from) < 0) {
		wrong(me, "thread %ld: no pipe", me);
		end(me);
	}
	pid = fork();
	if (pid == 0) {
		struct sigaction sa = { .sa_handler = answers };
		answer_to = from[1];
		close(to[1]);
		sys_sigaction(SIGPIPE, &sa, 0);
		sa.sa_handler = SIG_IGN;
		sys_sigaction(SIGINT, &sa, 0);
		(void)write(from[1], "r", 1);
		while (read(to[0], &c, 1) != 0) ;	/* a signal ends the read.  0: the other end is closed */
		_exit(42);
	}
	close(to[0]);
	close(from[1]);
	if (pid < 0) wrong(me, "thread %ld: fork said no", me);
	else if (read(from[0], &c, 1) != 1 || c != 'r') wrong(me, "thread %ld: the program did not say that it is ready", me);
	for (unsigned r = 0; more(me, r); r++) {
		if (sys_kill((int)pid, SIGPIPE) < 0) wrong(me, "thread %ld: signal %u could not be sent", me, r);
		else if (read(from[0], &c, 1) != 1 || c != SIGPIPE) wrong(me, "thread %ld: signal %u got no answer", me, r);
		w[me].rounds++;
	}
	close(to[1]);
	if (pid > 0) {
		const int rc = wait((int)pid);
		if (rc != 42) wrong(me, "thread %ld: the program ended with %d and not 42", me, rc);
	}
	end(me);
}

static int test_signal(unsigned seconds)
{
	const unsigned n = how_many(cores, MAX_J, "thread");
	also(", each with its own program");
	about(seconds);
	const uint64_t took = run(signal_thread, n, ms_of(seconds));
	return say(proc_verdict(took, n), "%lu signals a second", (unsigned long)a_second(rounds_of(n), took));
}

/* ---- the command ------------------------------------------------------------------ */

static const struct kind kinds[] = {
	{ "cpu",     "",       test_cpu,    "threads compute",
	  "each thread computes. First one alone, 0.2 seconds, to compare",
	  "each thread gets the right number" },
	{ "sched",   "share",  test_share,  "more threads than cores",
	  "more threads compute than there are cores, so they share",
	  "each thread gets the right number" },
	{ "sched",   "nap",    test_nap,    "a thread that naps",
	  "threads compute. One naps for 10 ms after each 40 ms of work",
	  "each thread gets the right number" },
	{ "sched",   "switch", test_switch, "threads wake each other",
	  "two threads wake each other in turn, with a byte",
	  "the byte comes back one higher" },
	{ "mem",     "take",   test_take,   "take memory, give it back",
	  "takes a block of memory and gives it back",
	  "each page of a new block is empty" },
	{ "mem",     "write",  test_write,  "write and read memory",
	  "fills a block of memory and reads it back",
	  "each number is what was written" },
	{ "fs",      "create", test_create, "create and remove files",
	  "creates an empty file and removes it",
	  "it is there, and then it is gone" },
	{ "fs",      "write",  test_fwrite, "write files",
	  "writes a file, again and again",
	  "the last one is read back, each byte" },
	{ "fs",      "read",   test_fread,  "read files",
	  "reads a file that it wrote before the start",
	  "each byte" },
	{ "net",     "open",   test_open,   "open and close TCP",
	  "opens and closes TCP connections to kappara itself",
	  "both ends see it open and close" },
	{ "net",     "send",   test_send,   "send data through TCP",
	  "sends data through open TCP connections to kappara itself",
	  "each byte, at the other end" },
	{ "streams", "pipe",   test_pipe,   "send data through a pipe",
	  "one thread writes into a pipe, another reads",
	  "each byte, at the other end" },
	{ "streams", "push",   test_push,   "put a module on and off",
	  "puts the module upper on a stream and takes it off",
	  "a letter comes back as a capital with it, unchanged without" },
	{ "proc",    "fork",   test_fork,   "copy a program",
	  "copies itself with fork. The copy ends at once",
	  "each copy ends with its own number" },
	{ "proc",    "exec",   test_exec,   "start a program",
	  "starts the program echo and waits for its end",
	  "what echo writes, and how it ends" },
	{ "proc",    "signal", test_signal, "send signals to a program",
	  "sends signals to a program that waits for them",
	  "its handler answers each one" },
};
#define KINDS	(sizeof(kinds) / sizeof(kinds[0]))

static unsigned chosen[BELOW], n_chosen;

/* A test as a program of its own. */
static void start(unsigned k, unsigned seconds)
{
	kind   = &kinds[chosen[k]];
	number = k + 1;
	limit  = opt_n;
	long pid = fork();
	if (pid == 0) {
		listen_to_signals();
		_exit(kind->fn(seconds));
	}
	below[k] = pid;
}

/* 0: it was right.  A test that ends in another way than by itself is wrong too. */
static int finish(unsigned k)
{
	char text[80];
	const long pid = below[k];
	const int rc = pid > 0 ? wait_for(pid) : -1;
	below[k] = 0;
	kind = &kinds[chosen[k]];
	if (rc == 0 || rc == 1) return rc;
	snprintf(text, sizeof(text), "the test itself ended with %d", rc);
	return say(pid < 0 ? "fork said no" : text, 0);
}

static unsigned long size(const char *s)
{
	char *end;
	unsigned long n = (unsigned long)strtol(s, &end, 10);
	return *end == 'k' || *end == 'K' ? n << 10 : *end == 'm' || *end == 'M' ? n << 20 : n;
}

/* The names of the tests: all, or those of one subsystem.  Nothing runs. */
static int names(const char *of, const char *unknown)
{
	if (of)           printf("load %s needs one of these:\n\n", of);
	else if (unknown) printf("load: there is no test %s. The names:\n\n", unknown);
	else              puts("load NAME runs one test. The names:\n");
	for (unsigned k = 0; k < KINDS; k++)
		if (!of || !strcmp(of, kinds[k].of)) printf("%-13s %s\n", name_of(&kinds[k]), kinds[k].list);
	if (!of) puts("all           each of them, one by one\n\n"
	              "man load tells the options.");
	return 1;
}

static int wrong_option(const char *a, const char *what)
{
	printf("load: %s %s\nman load tells the options.\n", a, what);
	return 1;
}

/* The tests that the words name.  net open is one, cpu is one, all is all of them. */
static int choose(const char **word, unsigned n)
{
	for (unsigned i = 0; i < n; i++) {
		const char *of = 0;
		unsigned k;
		if (!strcmp(word[i], "all")) {
			for (k = 0; k < KINDS && n_chosen < BELOW; k++) chosen[n_chosen++] = k;
			if (!opt_t) opt_t = 2;
			continue;
		}
		for (k = 0; k < KINDS; k++) {
			if (strcmp(word[i], kinds[k].of)) continue;
			of = kinds[k].of;
			if (!*kinds[k].type || (i + 1 < n && !strcmp(word[i + 1], kinds[k].type))) break;
		}
		if (k == KINDS) return names(of, word[i]);
		if (*kinds[k].type) i++;
		if (n_chosen == BELOW) {
			printf("load: %u tests at one time at most\n", BELOW);
			return 1;
		}
		chosen[n_chosen++] = k;
	}
	return n_chosen ? 0 : names(0, 0);
}

int main(int argc, char **argv)
{
	const char *word[BELOW * 2], *err;
	unsigned n_words = 0;
	int bad = 0;

	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
		if (!strcmp(a, "-q")) {
			opt_q = 1;
		} else if (a[0] == '-') {
			if (!a[1] || a[2] || !strchr("tjnspdh", a[1])) return wrong_option(a, "is no option");
			if (++i >= argc) return wrong_option(a, "needs a value");
			if (strchr("tjnsp", a[1]) && !size(argv[i])) return wrong_option(a, "needs a number");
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
			}
		} else if (!n_words && !in_mix && !strcmp(a, "mix")) {
			in_mix = 1;
		} else if (n_words < BELOW * 2) {
			word[n_words++] = a;
		}
	}
	if (choose(word, n_words)) return 1;
	if (strlen(opt_dir) > 40) {
		puts("load: the name of the directory is too long");
		return 1;
	}

	cores = (unsigned)number_after("/proc/cpuload", "cores online: ");
	if (!cores || cores > MAX_J) cores = 1;
	const unsigned seconds = opt_t ? opt_t : 5;
	const long before = free_kb();
	listen_to_signals();
	numbers = n_chosen;
	if (!opt_q && numbers > 1) printf("load: %u tests, %s\n", numbers, in_mix ? "all at the same time" : "one after the other");

	for (unsigned k = 0; k < n_chosen && !stop; k++) {
		start(k, seconds);
		if (!in_mix && finish(k)) bad++;
	}
	for (unsigned k = 0; in_mix && k < n_chosen; k++)
		if (below[k] && finish(k)) bad++;

	if (!opt_q) printf("Memory: %ld MB free before, %ld MB after\n", before >> 10, free_kb() >> 10);
	if (stop) puts("load: stopped");
	if (numbers > 1 && bad) printf("load: %d WRONG\n", bad);
	else if (numbers > 1)   puts("load: all ok");
	return bad != 0;
}
