/*
 * tools/test-status.c -- does the app's dashboard understand kappara?  (`make check-status`)
 *
 * Starts kappara in the emulator, asks it as the app does, reads the answers with
 * ios/app/status.c, switches it off and on again, and asks once more.  Who runs and who waits, and what
 * the scheduler did in a second, is drawn with ios/app/runq.c, as on the screen Scheduler.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../ios/app/runq.h"
#include "../ios/app/status.h"
#include "../ios/emu/emu.h"

static void output(uint8_t c) { (void)c; }

static int ask(struct status *s, const char *file, int (*parse)(struct status *, const char *))
{
	char *text = monitor_ask(file);
	int ok = text && parse(s, text);
	free(text);
	return ok;
}

static int ask_all(struct status *s)
{
	return ask(s, "ps", status_ps) && ask(s, "cpuload", status_cpuload)
	    && ask(s, "meminfo", status_meminfo) && ask(s, "mounts", status_mounts)
	    && ask(s, "netif", status_netif) && ask(s, "tcp", status_tcp)
	    && ask(s, "slabinfo", status_slabinfo) && ask(s, "tellme", status_tellme)
	    && ask(s, "streams", status_streams) && ask(s, "arp", status_arp);
}

static void *run(void *unused) { machine_run(); return unused; }

#define CHECK(x) do { if (!(x)) { printf("check-status: no: %s\n", #x); exit(1); } } while (0)

/* The kind of open stream with this name: those that programs have open, or the kernel's own. */
enum { PROGRAM, KERNEL };
static const struct status_stream *stream(const struct status *s, const char *name, int kernel)
{
	for (int i = 0; i < s->streams; i++)
		if (!strcmp(s->stream[i].name, name) && s->stream[i].kernel == kernel) return &s->stream[i];
	printf("check-status: no open stream %s%s\n", name, kernel ? " of the kernel" : "");
	exit(1);
}

/* kappara's list with more in it than a table of a fixed length would take, before the streams
 * that it has: a thousand connections, and a stream with 40 modules in a line of 700 bytes.
 * Every line counts, the long one keeps its driver, and what the network card is linked under is
 * still found, at the end of it all.  Then 40 kinds in front, more than there is room for: the
 * streams of the kinds without room are counted. */
static void long_list(const char *real)
{
	enum { MORE = 1000, DEEP = 40, KINDS = 40 };
	static const char open[] = "open streams:\n";
	const char *at = strstr(real, open);
	struct status was = { 0 }, s = { 0 };
	CHECK(at && status_streams(&was, real));
	at += sizeof open - 1;
	char *text = malloc(strlen(real) + MORE * 64 + DEEP * 20 + KINDS * 64 + 200), *p = text;
	CHECK(text);
	memcpy(p, real, (size_t)(at - real));
	p += at - real;
	char *list = p;
	for (int i = 0; i < MORE; i++)
		p += sprintf(p, "  tcp        refs= 1 dev=19,%d  stack: strhead -> tcp -> ip\n", 100 + i);
	p += sprintf(p, "  deep       refs= 1 dev=5,0  stack: strhead");
	for (int i = 0; i < DEEP; i++) p += sprintf(p, " -> mod_number_%d", i);
	p += sprintf(p, " -> loop  [EOF]\n");
	strcpy(p, at);
	CHECK(status_streams(&s, text) && !s.streams_cut && !s.more_streams);
	CHECK(s.open_streams == was.open_streams + MORE + 1 && s.streams == was.streams + 1);
	CHECK(stream(&s, "tcp", PROGRAM)->count == stream(&was, "tcp", PROGRAM)->count + MORE);
	const struct status_stream *deep = stream(&s, "deep", PROGRAM);
	CHECK(deep->count == 1 && deep->pieces == STATUS_PIECES && deep->left_out == DEEP + 2 - STATUS_PIECES);
	CHECK(!strcmp(deep->piece[0], "strhead") && !strcmp(deep->piece[1], "mod_number_0"));
	CHECK(!strcmp(deep->piece[STATUS_PIECES - 1], "loop") && !strcmp(deep->note, "EOF") && !deep->group);
	const struct status_stream *card = stream(&s, "eth0_drv", KERNEL);
	int linked = 0;
	const char *mux = status_multiplexor(&s, card->group, &linked);
	CHECK(card->below && mux && !strcmp(mux, "ip") && linked == 2);
	CHECK(stream(&s, "tcp", PROGRAM)->group == card->group && stream(&s, "ip_ctl", KERNEL)->group == card->group);

	p = list;
	for (int i = 0; i < KINDS; i++)
		p += sprintf(p, "  kind%d     refs= 1  stack: strhead -> driver%d\n", i, i);
	strcpy(p, at);
	CHECK(status_streams(&s, text) && !s.streams_cut);
	CHECK(s.streams == STATUS_STREAMS && s.open_streams == was.open_streams + KINDS);
	CHECK(s.more_streams == s.open_streams - STATUS_STREAMS);	/* each kind that has room is one stream */
	free(text);
}

/* The list of connections, with 100 more at the port of a service, which comes after them.  Some have
 * room, the others are counted, and the service knows of all that are connected to it. */
static void many_connections(void)
{
	static const char head[] = "EXTRAS\n";
	char *real = monitor_ask("tcp"), *at = real ? strstr(real, head) : NULL;
	struct status was = { 0 }, s = { 0 };
	CHECK(at && status_tcp(&was, real));
	at += sizeof head - 1;
	char *text = malloc(strlen(real) + 101 * 120), *p = text;
	CHECK(text);
	p += sprintf(p, "%.*s", (int)(at - real), real);
	for (int i = 0; i <= 100; i++)
		p += sprintf(p, "%-12s  %5d  10.0.2.2:%d  sbuf=0  swnd=0 rwnd=65535  cwnd=1072 ssthresh=65535"
		                "  srtt=3ms rto=0ms\n", i == 100 ? "LISTEN" : i % 10 ? "ESTABLISHED" : "TIME_WAIT",
		             7000, 50000 + i);
	strcpy(p, at);
	CHECK(status_tcp(&s, text) && s.segments_in == was.segments_in);
	CHECK(s.peers == STATUS_PEERS && s.more_peers == was.peers + 100 - STATUS_PEERS);
	CHECK(s.ports == was.ports + 1);
	for (int i = 0; i < s.ports; i++) CHECK(s.connected[i] == (s.port[i] == 7000 ? 90 : 0));
	free(text);
	free(real);
}

/* The interface with this name. */
static const struct status_net *net(const struct status *s, const char *name)
{
	for (int i = 0; i < s->nets; i++)
		if (!strcmp(s->net[i].name, name)) return &s->net[i];
	printf("check-status: no interface %s\n", name);
	exit(1);
}

/* The file system that is mounted there. */
static const struct status_disk *disk(const struct status *s, const char *where)
{
	for (int i = 0; i < s->disks; i++)
		if (!strcmp(s->disk[i].where, where)) return &s->disk[i];
	printf("check-status: nothing is mounted on %s\n", where);
	exit(1);
}

/* Threads of the program load. */
static int loads(void)
{
	struct status s = { 0 };
	int n = 0;
	CHECK(ask(&s, "ps", status_ps));
	for (int i = 0; i < s.threads; i++) n += !strncmp(s.thread[i].name, "load", 4);
	return n;
}

/* ---- the screen Scheduler -------------------------------------------- */

static struct runq f;			/* the drawing: what is now goes on from where a replay ended */
static struct runq was;			/* and the picture before */
static struct runq_record r;		/* who runs and who waits now */
static int eevdf;			/* the scheduler that the programs have */

/* The threads of ps, as the screen hands them to runq.c. */
static int threads_of(struct runq_thread *all)
{
	struct status s = { 0 };
	int n = 0;
	CHECK(ask(&s, "ps", status_ps));
	for (int i = 0; i < s.threads; i++)
		if (!s.thread[i].idle)
			all[n++] = (struct runq_thread){ .tid = s.thread[i].tid, .kernel = s.thread[i].kernel };
	return n;
}

static const struct runq_ball *ball(int tid)
{
	for (int i = 0; i < RUNQ_BALLS; i++)
		if (f.ball[i].tid == tid) return &f.ball[i];
	return NULL;
}

/* The lanes of System V have the priorities as their names. */
static int lane_with(int priority)
{
	for (int i = 0; i < RUNQ_LANES; i++)
		if (atoi(runq_lane_name(0, i)) == priority) return i;
	printf("check-status: a thread has priority %d, and the drawing has no lane for that\n", priority);
	exit(1);
}

/* Those of EEVDF, but for the first: the one whose number is nearest to the time that is left to the thread's
 * deadline.  "later" begins as far below 20 as 20 does below 16.  Where two are as near, it is the one that
 * the drawing took. */
static int lane_due(double due, const struct runq_ball *b)
{
	static const double left[RUNQ_LANES] = { 1e9, 0, 4, 8, 12, 16, 20, 24 };
	int best = 1;
	for (int i = 2; i < RUNQ_LANES; i++)
		if (fabs(left[i] - due) < fabs(left[best] - due)) best = i;
	return b && fabs(fabs(left[b->place.where] - due) - fabs(left[best] - due)) < 0.03 ? b->place.where : best;
}

/* The most that a ball goes in a ms.  It starts slowly, is twice as fast in the middle, and ends slowly. */
static double speed(const struct runq_ball *b)
{
	return b->moves ? 2 * b->way.at[b->way.points - 1] / b->takes : 0;
}

/* And how far the handler of an interrupt has pushed it aside since the picture before. */
static double pushed(const struct runq_ball *b)
{
	if (b->place.kind != RUNQ_RUNS) return 0;
	return 19.5 * fabs(f.core[b->place.where].handles - was.core[b->place.where].handles);
}

/* The next picture, a sixtieth of a second later.  In it every ball is inside the drawing and as near to
 * where it was in the one before as its way lets it be, none is there twice, and no two rest on each
 * other.  Only the first core runs the kernel, so only there is one of the kernel's own threads.  When all
 * rest, there is one for each thread, but for those that a number stands for.
 * Returns whether they do. */
static int picture(void)
{
	int rests = 1, runs = 0, waits = 0, sleeps = 0;
	memcpy(&was, &f, sizeof was);
	runq_go(&f, 1000 / 60.0);
	for (int i = 0; i < RUNQ_BALLS; i++) {
		const struct runq_ball *b = &f.ball[i], *old = &was.ball[i];
		if (!b->tid) continue;
		CHECK(b->x >= 17 && b->x <= RUNQ_WIDE - 14 && b->y >= 17 && b->y <= RUNQ_HIGH - 14);
		CHECK(b->size > 0.5 && b->size <= 1 && b->shown >= 0 && b->shown <= 1 && b->light >= 0 && b->light <= 1);
		CHECK(b->tid != old->tid || hypotf(b->x - old->x, b->y - old->y)
		                            <= (speed(b) + speed(old)) * (f.now - was.now) + pushed(b) + 0.1);
		for (int k = 0; k < i; k++) {
			const struct runq_ball *o = &f.ball[k];
			CHECK(o->tid != b->tid);
			CHECK(!o->tid || o->moves || b->moves || hypotf(b->x - o->x, b->y - o->y) > 15);
		}
		if (b->moves) rests = 0;
		else if (b->place.kind == RUNQ_RUNS) {
			CHECK(b->kind != RUNQ_KERNEL || !b->place.where);
			runs++;
		}
		waits  += b->place.kind == RUNQ_WAITS;
		sleeps += b->place.kind == RUNQ_ASLEEP;
	}
	for (int i = 0; i < RUNQ_LANES; i++) waits += f.lane[i].more;
	CHECK(f.running <= 4);
	if (rests) CHECK(runs == f.running && waits == f.waiting && sleeps + f.unseen == f.asleep);
	return rests;
}

/* ---- a snapshot (ADR-0074, ADR-0076) --------------------------------- */

static const char *const kinds[RUNQ_SOURCES] = { "clock", "network", "model", "console", "cores" };

static const struct runq_second *s;	/* a second, as the app has read it */

/* One step of the scheduler, or an interrupt that came.  The same second stands in two records: in that of ftrace, and in
 * the scheduler's own, /proc/dispq, which ends after 2,048 of them.  Both are read here with other code than the app's. */
enum { QUEUE, RUN, SLEEP, END, INTR, FRONT };		/* FRONT: into a queue too, but before the others there */
struct step { double us; int what, tid, core, kind, woke, leads, caller; };
static struct step *in_ftrace, in_dispq[2048 + RUNQ_STEPS];
static int ftraces, dispqs;
static int rests;			/* so often an interrupt ended the rest of a core */
static int stays;			/* so many of the clock's left their core to its thread */
static int calls;			/* so many calls from core to core */

static int event(const struct ftrace_step *e) { return e->kind - FTRACE_EVENT; }

static void add(struct step x)
{
	if (!(ftraces & 4095)) in_ftrace = realloc(in_ftrace, (size_t)(ftraces + 4096) * sizeof *in_ftrace);
	in_ftrace[ftraces++] = x;
}

static void read_ftrace(void)
{
	int last[RUNQ_CORES] = { -1, -1, -1, -1 };	/* the interrupt that came last to this core, until the core goes on */
	ftraces = rests = stays = calls = 0;
	for (int i = 0; i < s->lines; i++) {
		const struct ftrace_step *e = &s->line[i];
		const double us = (double)(e->ts - s->head->from) * 1e6 / (double)s->head->hz;
		const int c = e->cpu, came = last[c];
		CHECK(!i || e->ts >= s->line[0].ts);
		switch (event(e)) {
		case IRQ_HANDLER_ENTRY:
			last[c] = ftraces;
			add((struct step){ us, INTR, (int)e->tid, c, (int)e->a[0], 0, 0, 0 });
			break;
		case IRQ_HANDLER_EXIT:
			CHECK(came >= 0 && in_ftrace[came].kind == (int)e->a[0]);
			break;
		case SCHED_WAKEUP:
		case SCHED_WAKEUP_NEW:
		case SCHED_CHANGE_PRI:
			if (e->irq) in_ftrace[came].woke++;
			add((struct step){ us, QUEUE, (int)e->from, c, e->irq ? in_ftrace[came].kind : -1, 0, 0, 0 });
			break;
		case SCHED_SWITCH:
			if (e->irq) in_ftrace[came].leads = 1;
			if (e->tid) add((struct step){ us, e->state == 'R' ? e->front ? FRONT : QUEUE
			                                                   : e->state == 'X' ? END : SLEEP,
			                               (int)e->tid, c, -1, 0, 0, 0 });
			if (e->from) add((struct step){ us, RUN, (int)e->from, c, -1, 0, 0, 0 });
			break;
		case IPI_SEND_CPU:
			calls++;
			break;
		}
	}
	for (int i = 0; i < ftraces; i++) {
		rests += in_ftrace[i].what == INTR && !in_ftrace[i].tid && in_ftrace[i].leads;
		stays += in_ftrace[i].what == INTR && !in_ftrace[i].kind && in_ftrace[i].tid && !in_ftrace[i].leads;
	}
}

static void read_dispq(const char *text)
{
	static const char *const what[] = { "queue", "run", "sleep", "end", "intr", "front" };
	const char *at = strstr(text, "USED  MODE");
	int on[RUNQ_CORES] = { 0 };
	dispqs = 0;
	while (at && (at = strchr(at, '\n')) && *++at == ' ') {
		char line[128], name[8], core[8], who[16];
		struct step x = { .what = -1, .kind = -1 };
		snprintf(line, sizeof line, "%.*s", (int)strcspn(at, "\n"), at);
		CHECK(sscanf(line, "%lf %7s %d %*s %7s", &x.us, name, &x.tid, core) == 4);
		x.core = atoi(core);
		for (int i = 0; i < 6; i++) if (!strcmp(name, what[i])) x.what = i;
		CHECK(x.what >= 0 && dispqs < (int)(sizeof in_dispq / sizeof in_dispq[0]));
		if (x.what == INTR) {
			CHECK(sscanf(line, "%*d intr %*d - %*d %*d %15s %d", who, &x.woke) == 2);
			for (int i = 0; i < RUNQ_SOURCES; i++) if (!strcmp(who, kinds[i])) x.kind = i;
			x.leads = strstr(line, " switch") != NULL;
		} else if (x.what == RUN) {
			if (on[x.core] == x.tid) continue;	/* the clock has looked what it does */
			on[x.core] = x.tid;
		} else {
			for (int i = 0; i < RUNQ_CORES; i++) if (on[i] == x.tid) on[i] = 0;
		}
		in_dispq[dispqs++] = x;
	}
}

/* Steps of the same thread, or interrupts of the same core, one after the other: both records have the same. */
static int same_row(const struct step *a, const struct step *b)
{
	return (a->what == INTR) == (b->what == INTR) && (a->what == INTR ? a->core == b->core : a->tid == b->tid);
}
static int same(const struct step *a, const struct step *b)
{
	return same_row(a, b) && a->what == b->what && a->tid == b->tid && (a->what != RUN || a->core == b->core)
	    && (a->what != INTR || a->kind == b->kind);
}

/* The two began at different times.  That far are they apart where the first 40 steps of ftrace find most others. */
static double between(void)
{
	double best = 0;
	int most = 0;
	for (int i = 0; i < dispqs; i++) {
		if (!same(&in_dispq[i], &in_ftrace[0])) continue;
		const double d = in_dispq[i].us - in_ftrace[0].us;
		int n = 0;
		for (int k = 0; k < ftraces && k < 40; k++)
			for (int j = i > 40 ? i - 40 : 0; j < dispqs && j < i + 120; j++)
				if (same(&in_dispq[j], &in_ftrace[k]) && fabs(in_dispq[j].us - in_ftrace[k].us - d) < 40) {
					n++;
					break;
				}
		if (n > most) most = n, best = d;
	}
	return best;
}

/* As long as both wrote, they say the same of each thread and of the interrupts of each core: the same steps, one after
 * the other, none more and none less.  And where it is complete in both, the same came of each interrupt. */
static void compare(void)
{
	static int next[sizeof in_dispq / sizeof in_dispq[0]];
	const double d = between(), ends = in_dispq[dispqs - 1].us - 300;
	int found = 0;
	CHECK(ftraces > 1 && dispqs > 1);
	for (int i = dispqs - 1; i >= 0; i--) {			/* the next one of the same row; 0: there is none */
		next[i] = 0;
		for (int k = i + 1; k < dispqs && !next[i]; k++) if (same_row(&in_dispq[i], &in_dispq[k])) next[i] = k;
	}
	char *done = calloc((size_t)ftraces, 1);
	for (int i = 0; i < ftraces; i++) {
		if (done[i]) continue;
		int k = 0;					/* the first step of this row */
		while (k < dispqs && !(same_row(&in_dispq[k], &in_ftrace[i]) && in_dispq[k].us > in_ftrace[i].us + d - 40)) k++;
		if (k == dispqs) k = 0;
		for (int j = i; j < ftraces; j++) {		/* and all of them */
			const struct step *a = &in_ftrace[j], *b = &in_dispq[k];
			if (!same_row(a, &in_ftrace[i])) continue;
			done[j] = 1;
			if (!k || a->us + d > ends) {		/* the other record had no room any more, or ended before */
				CHECK(a->us + d > ends);
				continue;
			}
			/* Of the last interrupts of each record it is not known what came of them. */
			const int whole = a->what == INTR && a->us + d < ends - 2000 && a->us < s->lasts * 1000 - 2000;
			if (!same(a, b) || (whole && (a->woke != b->woke || a->leads != b->leads)))
				printf("check-status: %.0f: ftrace: %d of %d, core %d, kind %d, %d, %d.  %.0f: dispq: %d of %d, core %d,"
				       " kind %d, %d, %d\n", a->us + d, a->what, a->tid, a->core, a->kind, a->woke, a->leads,
				       b->us, b->what, b->tid, b->core, b->kind, b->woke, b->leads);
			CHECK(same(a, b));
			if (whole) CHECK(a->woke == b->woke && a->leads == b->leads);
			found++;
			k = next[k];
		}
		CHECK(!k || in_dispq[k].us > s->lasts * 1000 + d - 300 || in_dispq[k].us > ends);
	}
	free(done);
	printf("check-status: ftrace and the scheduler's own record: %d steps, one after the other, are the same in both\n", found);
	CHECK(found > 20);
}

/* /proc/cpuload, read before the record and after it, has counted all that are in the record, and their time. */
static void agrees(const struct status *before, const struct status *after)
{
	for (int i = 0; i < after->intrs; i++) {
		const struct status_intr *b = &before->intr[i], *a = &after->intr[i];
		const double us = 1e6 * (a->seconds - b->seconds);
		int lines[RUNQ_CORES] = { 0 };
		double took = 0;
		for (int k = 0; k < s->lines; k++) {
			const struct ftrace_step *e = &s->line[k];
			if (event(e) > IRQ_HANDLER_EXIT || (int)e->a[0] != i) continue;
			const int ends = event(e) == IRQ_HANDLER_EXIT;
			lines[e->cpu] += !ends;
			took += (ends ? 1e6 : -1e6) * (double)(e->ts - s->head->from) / (double)s->head->hz;
		}
		int all = 0;
		for (int k = 0; k < after->cores; k++) {
			CHECK(a->came[k] - b->came[k] >= lines[k]);
			all += lines[k];
		}
		/* What it takes to write a line down is in one of the two and not in the other. */
		CHECK(us > took * 0.5 - 2 * all - 1);
	}
}

/* ---- what its replay has to show ------------------------------------- */

/* Who is where after the lines that are behind, worked out here with other code than the app's. */
enum { NOBODY, GONE, SLEEPS, WAITS, HAS };		/* HAS + 0 to 3: that core */
static unsigned char where[1 << 20], in_call[1 << 20], is_kernel[1 << 20];
static unsigned char inside[1 << 20];		/* it waits or sleeps, and goes on in the kernel */
static int stands[1 << 20], last, first;	/* of those with the same priority the lowest number is the next one */
/* irq: 1: its handler works.  2: what comes of it.  called: the cores whose call it is at work for.  callers: those that
 * have called since. */
static struct { int irq, kind, stopped, called, callers; } core_of[RUNQ_CORES];
static int counted[RUNQ_SOURCES];

static void forget(void)
{
	last = first = 0;
	memset(where, 0, sizeof where);
	memset(in_call, 0, sizeof in_call);
	memset(inside, 0, sizeof inside);
	memset(core_of, 0, sizeof core_of);
	memset(counted, 0, sizeof counted);
}

/* Does the next line of this core come of the interrupt that is over with line i? */
static int leads(int i)
{
	for (int k = i + 1; k < s->lines; k++)
		if (s->line[k].cpu == s->line[i].cpu) return s->line[k].irq && event(&s->line[k]) != IRQ_HANDLER_ENTRY;
	return 0;
}

/* It waits from now on, or sleeps.  In its program it is in no system call. */
static void stops(uint32_t tid, const struct ftrace_of *of, int front)
{
	inside[tid] = of->mode == FTRACE_CALL;
	stands[tid] = front ? --first : ++last;
	if (of->mode == FTRACE_USER) in_call[tid] = 0;
}

static void happens(int i)
{
	const struct ftrace_step *e = &s->line[i];
	const int c = e->cpu;
	switch (event(e)) {
	case SCHED_STATE:
		where[e->from]     = (unsigned char)(e->state == 'O' ? HAS + c : e->state == 'R' ? WAITS : SLEEPS);
		in_call[e->from]   = e->of.mode == FTRACE_CALL;
		is_kernel[e->from] = e->of.mode == FTRACE_KERNEL;
		stops(e->from, &e->of, e->front);
		return;
	case IRQ_HANDLER_ENTRY:
		core_of[c].irq     = 1;
		core_of[c].kind    = (int)e->a[0];
		core_of[c].stopped = (int)e->tid;
		core_of[c].called  = e->a[0] == 4 ? core_of[c].callers : 0;
		if (e->a[0] == 4) core_of[c].callers = 0;
		counted[e->a[0]]++;
		CHECK(e->tid ? where[e->tid] == HAS + c : 1);
		break;
	case IRQ_HANDLER_EXIT:
		core_of[c].irq     = 2;
		break;
	case SCHED_WAKEUP:
	case SCHED_WAKEUP_NEW:
		is_kernel[e->from] = e->of.mode == FTRACE_KERNEL;
		/* fall through */
	case SCHED_CHANGE_PRI:
		CHECK(where[e->from] < HAS);
		where[e->from] = WAITS;
		stops(e->from, &e->of, 0);
		break;
	case SCHED_SWITCH:
		if (e->tid) {
			CHECK(where[e->tid] == HAS + c);
			where[e->tid] = e->state == 'R' ? WAITS : e->state == 'X' ? GONE : SLEEPS;
			stops(e->tid, &e->of, e->front);
		}
		if (e->from) {
			CHECK(where[e->from] == WAITS);
			where[e->from]  = (unsigned char)(HAS + c);
			inside[e->from] = 0;
			if (e->next.mode == FTRACE_USER) in_call[e->from] = 0;
		}
		break;
	case IPI_SEND_CPU:
		core_of[e->a[0]].callers |= 1 << c;
		break;
	case SYS_ENTER:					/* on the core where the program makes it */
	case SYS_EXIT:
		CHECK(where[e->tid] == HAS + c);
		in_call[e->tid] = event(e) == SYS_ENTER;
		break;
	}
	if (core_of[c].irq == 2 && !leads(i)) core_of[c].irq = core_of[c].called = 0;
}

/* Every ball is at the place of its thread, or on its way there, and has its colour: one that waits inside the kernel has
 * that of a system call.  In each queue they stand in kappara's order.  Every thread has a ball, but for those that a number
 * stands for.  The boxes have counted every interrupt. */
static void everybody(void)
{
	int n[HAS + 4] = { 0 }, more = 0, row[RUNQ_LANES][RUNQ_THREADS] = { { 0 } };
	for (int i = 0; i < RUNQ_BALLS; i++) {
		const struct runq_ball *b = &f.ball[i];
		if (!b->tid) continue;
		const int w = where[b->tid], k = b->place.kind;
		CHECK(w != NOBODY);
		if (k == RUNQ_CROWD) continue;
		if (k == RUNQ_ASLEEP && b->place.where < 0) continue;	/* it goes out of sight */
		CHECK(w == (k == RUNQ_RUNS ? HAS + b->place.where : k == RUNQ_WAITS ? WAITS : SLEEPS));
		if (w > SLEEPS)
			CHECK(b->becomes == (is_kernel[b->tid] ? RUNQ_KERNEL
			                     : in_call[b->tid] || inside[b->tid] ? RUNQ_CALL : RUNQ_PROGRAM));
		if (w == WAITS) row[b->place.where][b->place.nth] = stands[b->tid];
		n[w]++;
	}
	for (int i = 0; i < RUNQ_LANES && !eevdf; i++)
		for (int k = 1; row[i][k]; k++) CHECK(row[i][k - 1] && row[i][k - 1] < row[i][k]);
	for (int i = 0; i < RUNQ_LANES; i++) more += f.lane[i].more;
	CHECK(f.waiting == n[WAITS] + more && f.asleep == n[SLEEPS] + f.unseen);
	CHECK(f.running == n[HAS] + n[HAS + 1] + n[HAS + 2] + n[HAS + 3]);
	for (int i = 0; i < RUNQ_SOURCES; i++) CHECK(f.source[i].came == counted[i]);
}

/* A picture of a moment: the line before `f.is.at`.  Yellow is an interrupt, from the line on that says it came until that
 * which says what became of its core: its box, its core, and a ring around each thread that it woke.  Pink is a core that
 * called another one, until that one's interrupt is over.  Only those move of whom the line speaks, and others close up in
 * their queue, or climb in it. */
static void lights(void)
{
	const struct ftrace_step *e = &s->line[f.is.at - 1];
	const int what = event(e), c = e->cpu, moment = f.is.at != was.is.at;
	const int over = f.now >= f.until - 0.001, on = f.now - was.now > 0 && !moment;
	for (int k = 0; k < RUNQ_CORES; k++) {
		const struct runq_ball *b = NULL;
		int called = 0;
		for (int i = 0; i < RUNQ_CORES; i++) called |= (core_of[i].called | core_of[i].callers) >> k & 1;
		CHECK(f.core[k].handles >= 0 && f.core[k].handles <= f.core[k].lit && f.core[k].lit <= 1);
		if (core_of[k].irq) {
			CHECK(f.core[k].source == core_of[k].kind);
			CHECK(!on || f.core[k].lit >= was.core[k].lit);		/* it comes, and stays */
			if (over) CHECK(f.core[k].lit == 1);
		} else if (over) {
			CHECK(f.core[k].lit <= 0);				/* it has gone with this moment */
		}
		CHECK(!called || !over || (f.core[k].calls == 1 && !strcmp(f.source[f.core[k].box].name, "cores")));
		CHECK(called || !over || f.core[k].calls <= 0);
		if (f.core[k].handles < 0.01 || core_of[k].irq != 1 || !core_of[k].stopped) continue;
		b = ball(core_of[k].stopped);				/* its handler is beside that thread */
		CHECK(b && b->x < runq_core_x(k) && b->size < 1 && b->light < 1);
	}
	for (int i = 0; i < RUNQ_BALLS; i++) {
		const struct runq_ball *b = &f.ball[i], *old = &was.ball[i];
		if (!b->tid) continue;
		const int speaks = (what >= SCHED_WAKEUP && what <= SCHED_STATE && b->tid == (int)e->from)
		                || (what == SCHED_SWITCH && b->tid == (int)e->tid);
		if (speaks && e->irq && what < SCHED_SWITCH) CHECK(b->woken == c + 1);
		if (b->woken) CHECK(b->ring == f.core[b->woken - 1].lit);
		else          CHECK(b->ring == 0);
		if (speaks || b->tid != old->tid || (b->x == old->x && b->y == old->y)) continue;
		if (b->place.kind == RUNQ_RUNS) CHECK(fabsf(b->y - old->y) < 0.01f && pushed(b) > 0);
		else CHECK(b->place.kind == RUNQ_WAITS || b->place.kind == RUNQ_CROWD);
		if (b->place.kind == RUNQ_WAITS && !eevdf) CHECK(fabsf(b->y - runq_lane_y(b->place.where)) < 0.5f);
	}
}

/* Where everything is, to compare it with how a jump shows it. */
struct look {
	int step, core[RUNQ_CORES], running, waiting, asleep, unseen, came[RUNQ_SOURCES], balls;
	struct { int tid, kind, where, nth, colour; } ball[RUNQ_BALLS];
};
static void look_at(struct look *l)
{
	memset(l, 0, sizeof *l);
	l->step    = runq_at(&f);
	l->running = f.running;
	l->waiting = f.waiting;
	l->asleep  = f.asleep;
	l->unseen  = f.unseen;
	for (int i = 0; i < RUNQ_CORES; i++) l->core[i] = f.is.core[i].tid;
	for (int i = 0; i < RUNQ_SOURCES; i++) l->came[i] = f.source[i].came;
	for (int i = 0; i < RUNQ_BALLS; i++) {
		const struct runq_ball *b = &f.ball[i];
		if (!b->tid || b->place.kind == RUNQ_CROWD || (b->place.kind == RUNQ_ASLEEP && b->place.where < 0)) continue;
		int k = l->balls++;
		for (; k && l->ball[k - 1].tid > b->tid; k--) l->ball[k] = l->ball[k - 1];
		l->ball[k].tid    = b->tid;
		l->ball[k].kind   = b->place.kind;
		l->ball[k].where  = b->place.where;
		l->ball[k].nth    = b->place.kind == RUNQ_WAITS ? b->place.nth : 0;
		l->ball[k].colour = b->place.kind == RUNQ_ASLEEP ? 0 : (int)b->becomes;
	}
}

/* The next picture of a replay. */
static void plays(int careful)
{
	const int at = f.is.at;
	if (careful) picture();
	else         runq_go(&f, 1000 / 60.0);
	CHECK(f.is.at == at || f.is.at == at + 1);	/* each line is a moment of its own, one after the other */
	if (f.is.at > at) {
		happens(at);
		everybody();
	}
	if (careful) lights();
}

/* The boxes above the cores have kappara's names, and how many came in the last second, as the screen says.
 * Since the start the router has answered through the network card, and this program has asked through the
 * console, but nobody a model.  The devices interrupt the first core only. */
static void boxes(void)
{
	static struct status s;
	double all = 0;
	CHECK(ask(&s, "cpuload", status_cpuload) && s.intrs == RUNQ_SOURCES);
	for (int i = 0; i < s.intrs; i++) {
		double came = 0;
		for (int k = 0; k < s.cores; k++) came += s.intr[i].came[k];
		CHECK(!strcmp(s.intr[i].name, kinds[i]) && (came > 0) == !!strcmp(kinds[i], "model"));
		CHECK((came > 0) == (s.intr[i].seconds > 0));
		CHECK(i == 0 || i == 4 || came == s.intr[i].came[0]);
		runq_came(&f, i, s.intr[i].name, came);
		CHECK(!strcmp(f.source[i].name, s.intr[i].name));
		all += came;
	}
	CHECK(all == s.interrupts);
}

/* Who runs and who waits now.  Before the next look a second later every ball is where /proc/runq says,
 * whose text is read here with other code than the app's. */
static void now(void)
{
	struct runq_thread all[RUNQ_THREADS];
	int nth[RUNQ_LANES] = { 0 }, runs = 0, waits = 0;
	const int n = threads_of(all);
	char *text = monitor_ask("runq");
	CHECK(text && runq_read_now(&r, text) && r.eevdf == eevdf);
	runq_now(&f, &r, all, n);
	CHECK(runq_left(&f) < 0.9);
	while (runq_left(&f) > 0) picture();
	CHECK(picture());
	for (const char *at = strstr(text, " MODE"); at && (at = strchr(at, '\n')) && at[1]; at++) {
		char step[8], core[8];
		double due = 0;
		int tid, priority;
		CHECK(sscanf(at + 1, "%*d %7s %d %d %7s %*d %*s %*f %lf", step, &tid, &priority, core, &due) >= 4 + eevdf);
		const struct runq_ball *b = ball(tid);
		if (!strcmp(step, "run")) {
			CHECK(b && b->place.kind == RUNQ_RUNS && b->place.where == atoi(core));
			CHECK(f.core[atoi(core)].tid == tid);
			runs++;
			continue;
		}
		const int lane = eevdf && priority == 30 ? lane_due(due, b) : lane_with(priority);
		CHECK(!strcmp(step, "queue") && *core == '-');
		if (b) CHECK(b->place.kind == RUNQ_WAITS && b->place.where == lane && b->place.nth == nth[lane]);
		else   CHECK(nth[lane] >= 8);		/* the drawing shows eight, and how many more there are */
		nth[lane]++;
		waits++;
	}
	free(text);
	CHECK(runs >= 1 && runs == f.running && waits == f.waiting);
	/* All others sleep, each on its seat.  A thread that has just been made is in runq only. */
	CHECK(f.running + f.waiting + f.asleep >= n);
	for (int i = 0; i < n; i++) CHECK(ball(all[i].tid) || f.unseen || f.waiting > 10);
}

struct seen {
	int    fewest, most;		/* threads that ran or waited in a moment; that ran */
	double calls;			/* in what part of the pictures the first core was in a system call */
	int    lanes;			/* bit i: somebody waited in that lane */
	int    got;			/* of the threads that got a core: so many computed all the time, */
	double least, mean, last;	/* had so many ms at least and on the average, and the one that naps so many */
	int    full;			/* it ended before the second was over */
};

/* The core time of each program in the record.  Together it is all that the cores had. */
static void times(struct seen *see)
{
	struct runq_time t[RUNQ_THREADS];
	const int n = runq_times(s, t);
	double all = 0, most = 0;
	see->least = 1e9;
	for (int i = 0; i < n; i++) {
		int sleeps = 0;
		CHECK(t[i].ms >= s->lasts / 200 && t[i].ms <= s->lasts * 1.001 && (!i || t[i].tid > t[i - 1].tid));
		all += t[i].ms;
		for (int k = 0; k < ftraces; k++) sleeps += in_ftrace[k].tid == t[i].tid && in_ftrace[k].what == SLEEP;
		if (sleeps) {
			see->last = t[i].ms;
			continue;
		}
		see->got++;
		see->mean += t[i].ms;
		if (t[i].ms < see->least) see->least = t[i].ms;
		if (t[i].ms > most) most = t[i].ms;
	}
	if (see->got) see->mean /= see->got;
	printf("check-status: %s: %d threads computed, %.0f to %.0f ms of a core each, one that naps %.0f\n",
	       eevdf ? "EEVDF" : "System V", see->got, see->got ? see->least : 0, most, see->last);
	CHECK(all < 4 * s->lasts * 1.001);
}

static void tell(const char *what)	/* a command of ftrace: kappara has nothing to say against it */
{
	char *wrong = monitor_ask(what);
	CHECK(wrong && !*wrong);
	free(wrong);
}

/* A snapshot, and its replay.  It has all that happened in a second, or in the time until there was no more room: then the
 * first lines are all there, as many as have room.  First all of it as fast as it goes: every line gets a picture, one after
 * the other, and none is left out.  Then jumps, back and forth, show the same as playing up to there.
 * At last a part, at the speed at which the app starts, with every picture looked at: it begins and ends exactly where it
 * should. */
static struct seen snapshot(void)
{
	enum { LOOKS = 24, PART = 220, ROOM = 2048 + 97 * 85 };	/* 480 KB: what is always there, and 97 pages */
	static struct look look[LOOKS], now;
	static struct status before, after;
	static struct runq_second *old;
	struct seen see = { .fewest = RUNQ_THREADS };
	int looks = 0, called = 0, seen_calls = 0;
	size_t n;
	struct timespec from, to;
	CHECK(ask(&before, "cpuload", status_cpuload));
	free(monitor_ask("dispq"));		/* this look begins the scheduler's own record, */
	tell("ftrace buffer_size_kb 480");
	tell("ftrace trace_options nooverwrite");
	tell("ftrace set_event irq,sched,ipi,syscalls");
	sleep(1);
	tell("ftrace off");
	char *text = monitor_ask("dispq");	/* and this one gets it */
	tell("ftrace trace_options overwrite");	/* what is written down stays */
	void *raw = monitor_raw("trace_pipe_raw", &n);
	CHECK(ask(&after, "cpuload", status_cpuload));
	clock_gettime(CLOCK_MONOTONIC, &from);
	struct runq_second *read = raw ? runq_read(raw, n) : NULL;
	clock_gettime(CLOCK_MONOTONIC, &to);
	CHECK(text && read && read->steps > 1 && read->eevdf == eevdf);
	see.full = read->head->written > read->head->steps;
	CHECK(see.full ? read->lines == ROOM && read->lasts < 990 : read->lines <= ROOM && read->lasts >= 990);
	s = read;
	read_ftrace();
	read_dispq(text);
	free(text);
	compare();
	agrees(&before, &after);
	times(&see);

	runq_play(&f, s, 0, s->steps);
	runq_free(old);
	old = read;
	forget();
	for (int i = 0; i < s->first; i++) happens(i);
	everybody();
	CHECK(runq_at(&f) == 0 && f.from == 0 && f.to == s->steps && !runq_over(&f) && f.speed == 1);
	f.speed = runq_speed(1);
	for (int pictures = 0; !runq_over(&f); pictures++) {
		if (looks < LOOKS && runq_at(&f) >= (int)((double)s->steps * looks / (LOOKS - 1) + 0.5)) look_at(&look[looks++]);
		const int at = runq_at(&f);
		plays(0);
		CHECK(runq_at(&f) == at + 1 || at == s->steps || !pictures);
		called += f.core[0].tid && f.core[0].kind == RUNQ_CALL;
		for (int i = 0; i < RUNQ_CORES; i++) seen_calls += f.core[i].calls > 0 && !(was.core[i].calls > 0);
		for (int i = 0; i < RUNQ_CORES; i++) was.core[i].calls = f.core[i].calls;
		if (f.running > see.most) see.most = f.running;
		if (f.running + f.waiting < see.fewest) see.fewest = f.running + f.waiting;
		for (int i = 0; i < RUNQ_LANES; i++) see.lanes |= !!f.lane[i].waits << i;
	}
	if (looks < LOOKS) look_at(&look[looks++]);
	CHECK(runq_at(&f) == s->steps && looks == LOOKS);
	see.calls = (double)called / s->steps;
	f.speed = 1;
	for (int i = 0; i < LOOKS; i++) {
		const struct look *l = &look[i * 7 % LOOKS];
		runq_goto(&f, l->step);
		look_at(&now);
		CHECK(!memcmp(l, &now, sizeof now));
		for (int k = 0; k < RUNQ_CORES; k++) CHECK(f.core[k].tid == l->core[k]);
		CHECK(!runq_rests(&f) && picture());
	}

	const int a = s->steps > 2 * PART ? s->steps / 2 : 0, b = s->steps - a > PART ? a + PART : s->steps;
	runq_goto(&f, s->steps);
	runq_part(&f, a, b);
	CHECK(f.from == a && f.to == b && runq_at(&f) == a);	/* it was behind it, so it begins again */
	forget();
	for (int i = 0; i < s->first + a; i++) happens(i);
	everybody();
	double lasts = 0;
	for (int i = 0; !runq_over(&f); i++) {
		plays(1);
		lasts += 1 / 60.0;
		if (i == 100) {				/* somebody moves the handles, and it is still between them */
			runq_part(&f, a, b - 1);
			CHECK(runq_at(&f) >= a && f.now > 0 && f.to == b - 1);
			runq_part(&f, a, b);
		}
	}
	CHECK(runq_at(&f) == b);
	runq_part(&f, a, a + 1);			/* now it is not: it begins again */
	CHECK(runq_at(&f) == a);
	printf("check-status: the snapshot: %d steps in %.3f s, read in %.0f ms; %d interrupts, %d calls from core to core,"
	       " %.0f%% of the steps with a system call on core 0; all of them seen, and a part of %d in %.0f s\n",
	       s->steps, s->lasts / 1000, 1e3 * (double)(to.tv_sec - from.tv_sec) + (double)(to.tv_nsec - from.tv_nsec) / 1e6,
	       counted[0] + counted[1] + counted[2] + counted[3] + counted[4], calls, 100 * see.calls, b - a, lasts);
	CHECK(!calls == !seen_calls);
	return see;
}

/* The interrupts of a second.  The clock comes 100 times to a core that works, and to the first one always; a
 * PC with much to do can miss some. */
static void interrupts(const struct status *s, const struct status_change *c)
{
	double all = 0, share = 0;
	CHECK(s->intrs == 5 && !strcmp(s->intr[0].name, "clock"));
	for (int i = 0; i < s->intrs; i++) {
		for (int k = 0; k < s->cores; k++) all += c->came[i][k];
		share += c->intr[i] / s->cores;
	}
	printf("check-status: the clock came %.1f, %.1f, %.1f and %.1f times to the cores\n",
	       c->came[0][0], c->came[0][1], c->came[0][2], c->came[0][3]);
	CHECK(fabs(all - c->interrupts) < 1e-6 && fabs(share - c->in_intr) < 1e-9 && share > 0);
	CHECK(c->came[0][0] > 50);
	for (int k = 0; k < s->cores; k++) CHECK(c->came[0][k] < 110 && (c->share[k] < 0.99 || c->came[0][k] > 50));
}

/* A second of work: who had the cores. */
static struct status_change second(void)
{
	struct status s = { 0 }, later = { 0 };
	struct status_change c;
	struct timespec from, to;
	CHECK(ask_all(&s));
	clock_gettime(CLOCK_MONOTONIC, &from);
	sleep(1);
	CHECK(ask_all(&later));
	clock_gettime(CLOCK_MONOTONIC, &to);
	status_changed(&c, &s, &later, (double)(to.tv_sec - from.tv_sec) + (double)(to.tv_nsec - from.tv_nsec) / 1e9);
	printf("check-status: %.0f%% busy: programs %.0f%%, system calls %.0f%%, the kernel's threads %.0f%%,"
	       " interrupts %.2f%%\n", 100 * c.busy, 100 * c.programs, 100 * c.in_calls, 100 * c.kernel, 100 * c.in_intr);
	CHECK(fabs(c.programs + c.in_calls + c.kernel + c.in_intr - c.busy) < 1e-9);
	interrupts(&later, &c);
	/* Each core worked, or its idle thread had it.  ps shows these in the order of the cores. */
	int core = 0;
	for (int i = 0; i < later.threads; i++)
		if (later.thread[i].idle) {
			CHECK(fabs(c.share[core] + c.thread[i] - 1) < 0.1);
			CHECK(c.thread[i] > 0.01 || !strcmp(later.thread[i].state, "READY"));
			core++;
		}
	CHECK(core == 4);
	return c;
}

/* First nothing to do.  Then eight threads that compute, twice as many as there are cores: all of them
 * run or wait, at any moment, and on their way down they are seen in every queue from 25 to 0
 * (ADR-0033).  Then four that write files: most of that is the kernel's work, in their system
 * calls. */
static void two_loads(void)
{
	static const char *const load[] = { "load -q -t 6 -j 8 cpu &\r", "load -q -t 6 -j 4 fs write &\r" };
	boxes();
	now();
	struct seen see = snapshot();
	CHECK(see.fewest <= 1 && rests > 0);			/* at rest */
	now();
	for (int k = 0; k < 2; k++) {
		serial_input((const uint8_t *)load[k], strlen(load[k]));
		/* All that compute are there, and two threads of `load` that wait for them. */
		for (int i = 0; i < 50 && loads() < (k ? 6 : 10); i++) usleep(100000);
		now();
		see = snapshot();
		now();
		const struct status_change c = second();
		if (!k) {
			CHECK(see.fewest >= 8 && see.most == 4);
			CHECK(c.busy > 0.9 && c.programs > 0.9 * c.busy);
			CHECK(stays > 0);
			for (int i = 0; i <= 25; i += 5) CHECK(see.lanes >> lane_with(i) & 1);
		} else {
			/* How much is the kernel's work changes from second to second. */
			CHECK(see.calls > 0.1 && c.in_calls > 0.03 && c.programs > 0.03);
			CHECK(see.full);
		}
		for (int i = 0; i < 150 && loads(); i++) usleep(100000);
		CHECK(!loads());
	}
}

/* The key on the screen Overview: all programs go over to the other scheduler while they run, and the
 * answer is who runs and who waits then (ADR-0034).  The list of the threads says it too, and the name on
 * that key comes from there. */
static void use(int which)
{
	static struct status s;
	char *text = monitor_ask(which ? "eevdf" : "ts");
	eevdf = which;
	CHECK(text && runq_read_now(&r, text) && r.eevdf == eevdf && r.steps > 0);
	CHECK(ask(&s, "ps", status_ps) && s.eevdf == which);
	free(text);
}

/* One thread computes alone: nobody waits, and still its turn goes by.  Ten looks find the bar over its core
 * at different heights (ADR-0040).  The clock interrupts it 100 times a second and nothing comes of it, so in
 * a replay nobody sees that. */
static void alone(void)
{
	static const char load[] = "load -q -t 4 -j 1 cpu &\r";
	double least = 1, most = 0;
	serial_input((const uint8_t *)load, sizeof load - 1);
	for (int i = 0; i < 50 && loads() < 2; i++) usleep(100000);
	for (int i = 0; i < 10; i++) {
		usleep(107000);
		now();
		for (int k = 0; k < 4; k++) {
			if (!f.core[k].tid || f.core[k].kind != RUNQ_PROGRAM) continue;
			least = fmin(least, f.core[k].used);
			most  = fmax(most, f.core[k].used);
		}
	}
	printf("check-status: %s, one thread computes alone: in ten looks its bar was between %.0f%% and %.0f%%\n",
	       eevdf ? "EEVDF" : "System V", 100 * least, 100 * most);
	CHECK(most - least > 0.25);
	snapshot();
	for (int i = 0; i < 150 && loads(); i++) usleep(100000);
	CHECK(!loads());
}

/* With each of the two: a program that naps, beside eight that compute.  With System V it gets more time
 * than they do, for who slept goes first.  With EEVDF the eight get the same, and it gets no more.  Of
 * those that wait some are near their deadline, and others have time. */
static void scheduler(void)
{
	static const char load[] = "load -q -t 7 -j 8 sched nap &\r";
	two_loads();
	serial_input((const uint8_t *)load, sizeof load - 1);
	for (int i = 0; i < 50 && loads() < 11; i++) usleep(100000);
	now();
	struct seen see = snapshot();
	CHECK(see.got == 8 && see.last > 1.2 * see.mean);
	use(1);
	for (int i = 0; i < 3; i++) now();
	see = snapshot();
	CHECK(see.fewest >= 8 && see.most == 4 && see.got == 8 && see.least > 0.9 * see.mean - 10);
	CHECK(see.last > 0 && see.last < 1.1 * see.mean + 10);
	CHECK(see.lanes & 0x0e && see.lanes & 0xf0);
	now();
	use(0);
	now();
	for (int i = 0; i < 150 && loads(); i++) usleep(100000);
	CHECK(!loads());
	use(1);
	alone();
	use(0);
	runq_clear(&f);
}

/* What a read goes through, for each kind of file: those on the two disks, the disks in /dev, the files
 * inside the kernel, and the devices.  Then a text with more kinds than there is room for. */
static void layers(const struct status *s)
{
	struct status_layers l;
	char *text = monitor_ask("layers"), many[1024] = "";
	CHECK(text && status_layers(&l, text) && l.kinds == 5 && !l.more);
	free(text);
	for (int i = 0; i < l.kinds; i++) {
		const struct status_kind *k = &l.kind[i];
		CHECK(k->files > 0 && k->places > 0 && k->place[0][0] == '/' && !strcmp(k->layer[0].name, "VFS"));
		CHECK(!strcmp(k->layer[0].reads, "sys_read_impl") && !strcmp(k->layer[0].writes, "sys_write_impl"));
		CHECK(k->layers == (i < 2 ? 5 : i == 2 ? 3 : 2));
		if (i > 2) continue;
		CHECK(!strcmp(k->layer[1].name, i < 2 ? "kfs" : "blkdev") && !strcmp(k->layer[2].name, "buffers"));
		CHECK(!strcmp(k->layer[2].reads, "bread") && !strcmp(k->layer[2].writes, "bwrite"));
		if (i == 2) continue;
		const struct status_disk *d = s->disk;
		while (d < s->disk + s->disks && strcmp(d->device, k->layer[4].name)) d++;
		CHECK(d < s->disk + s->disks && k->layer[4].kb == d->kb && !k->layer[4].reads[0]);
		CHECK(!strcmp(k->layer[1].reads, "regfile_read") && !strcmp(k->layer[1].writes, "regfile_write"));
		CHECK(!strncmp(d->device, k->layer[3].name, strlen(k->layer[3].name)) && !k->layer[3].kb);
		CHECK(!strcmp(k->layer[3].reads, k->layer[3].writes) && k->layer[3].reads[0]);
	}
	CHECK(strcmp(l.kind[0].layer[4].name, l.kind[1].layer[4].name));
	CHECK(!strcmp(l.kind[3].layer[1].name, "kernel") && !l.kind[3].layer[1].writes[0] && l.kind[3].places > 2);
	CHECK(!strcmp(l.kind[4].layer[1].name, "STREAMS") && l.kind[4].layer[1].writes[0]);
	for (int i = 9; i; i--)
		sprintf(many + strlen(many), "%d file%s in /a /b /c\nVFS  r  w\nk%d  r  -\n\n", i, i > 1 ? "s" : "", i);
	CHECK(status_layers(&l, many) && l.kinds == LAYERS_KINDS && l.more == 9 - LAYERS_KINDS);
	for (int i = 0; i < l.kinds; i++)
		CHECK(l.kind[i].files == i + 1 && l.kind[i].layer[1].name[1] == '1' + i && l.kind[i].places == 3
		      && !strcmp(l.kind[i].place[1], "/b"));
	CHECK(!status_layers(&l, "") && !l.kinds);
}

/* ---- /proc/buf and /proc/extents, and the view Snapshot, which draws them (ADR-0063) ----
 *
 * The readers here are the check's own.  What the app's reader makes of the same texts is compared with them. */

enum { KINDS = 12, BUFFERS = 64 };
static struct { char name[16]; int buffers; } block_kind[KINDS];		/* in kappara's order */
static struct { char disk[16], kind[16], file[200]; long block, uses; } held[BUFFERS];
static int block_kinds;
static struct { char disk[16], path[200]; long inode, home, bytes, blocks; } kept[SNAP_FILES];	/* the fourth list */
static int files;

static int kind_named(const char *name)
{
	int k = 0;
	while (k < block_kinds && strcmp(block_kind[k].name, name)) k++;
	CHECK(k < block_kinds);
	return k;
}

/* What is in the buffers.  Each has a block of a kind that the table has, and there are as many of each kind as
 * the table says; a block that is in a file has the name of its disk as /proc/mounts says it.  Returns the text. */
static char *buffers(const struct status *s)
{
	char *whole = monitor_ask("buf"), *text = whole ? strdup(whole) : NULL, *rest = text, *line;
	long lread = 0, breads = 0, bwrites = 0;
	int part = 0, n = 0, of[KINDS] = { 0 }, all = 0;
	block_kinds = 0;
	memset(held, 0, sizeof held);
	CHECK(text);
	while ((line = strsep(&rest, "\n"))) {
		if (!*line || *line == '#') continue;
		if (!strncmp(line, "KIND ", 5)) part = 1;
		else if (!strncmp(line, "BUF ", 4)) part = 2;
		else if (!part)
			CHECK(sscanf(line, "LREAD %ld", &lread) + sscanf(line, "BREAD %ld", &breads)
			      + sscanf(line, "BWRITE %ld", &bwrites) == 1);
		else if (part == 1) {
			CHECK(block_kinds < KINDS && sscanf(line, "%15s %d", block_kind[block_kinds].name,
			                                    &block_kind[block_kinds].buffers) == 2);
			block_kinds++;
		} else {
			CHECK(n < BUFFERS && sscanf(line, "%*d %15s %ld %ld %15s %199[^\n]", held[n].disk, &held[n].block,
			                            &held[n].uses, held[n].kind, held[n].file) >= 4);
			n++;
		}
	}
	free(text);
	CHECK(n == BUFFERS && block_kinds >= 3 && lread >= breads && breads > 0 && bwrites > 0);
	CHECK(!strcmp(block_kind[0].name, "file") && !strcmp(block_kind[1].name, "directory"));
	CHECK(!strcmp(block_kind[block_kinds - 1].name, "-"));
	for (int i = 0; i < n; i++) {
		const int k = kind_named(held[i].kind);
		of[k]++;
		if (!held[i].file[0]) continue;
		CHECK(k < 2 && held[i].file[0] == '/' && held[i].uses > 0);
		const struct status_disk *d = s->disk;
		while (d < s->disk + s->disks && strcmp(d->device, held[i].disk)) d++;
		CHECK(d < s->disk + s->disks && held[i].block > 0 && held[i].block < d->kb / 4);
	}
	for (int k = 0; k < block_kinds; k++) {
		CHECK(of[k] == block_kind[k].buffers);
		all += of[k];
	}
	CHECK(all == n && of[0] > 0);
	return whole;
}

/* The fourth list: the inode of each file and directory on a disk. */
static void inodes(const char *list)
{
	CHECK((list = strstr(list, " INODE ")) && (list = strchr(list, '\n')));
	files = 0;
	for (list++; *list; files++) {
		int n = 0;
		CHECK(files < SNAP_FILES);
		memset(&kept[files], 0, sizeof kept[files]);
		CHECK(sscanf(list, "%15s %ld %ld %ld %199[^\n]\n%n", kept[files].disk, &kept[files].inode, &kept[files].home,
		             &kept[files].bytes, kept[files].path, &n) == 5);
		CHECK(n && kept[files].inode > 0 && kept[files].path[0] == '/');
		list += n;
	}
	CHECK(files > 30);
}

/* Which of them is the first `n` letters of this path, and on that disk?  Or -1. */
static int kept_as(const char *disk, const char *path, size_t n)
{
	for (int i = 0; i < files; i++)
		if (!strcmp(kept[i].disk, disk) && strlen(kept[i].path) == n && !strncmp(kept[i].path, path, n)) return i;
	return -1;
}

/* The app's picture of each file, out of the same texts.  1 is on the blocks of the directory with its name, 2 on that of
 * its inode, 3 on its data, in the buffers and on the disk, and nothing else has a number.  All of these are in the rows
 * that are drawn. */
static void pictures(const char *buf, const char *list, short *const whose[], const long blocks[], const struct status *s)
{
	char *way = monitor_ask("layers");
	struct status_snap *snap = way ? status_snap(buf, list, way) : NULL;
	free(way);
	CHECK(snap && snap->files == files && !snap->more && snap->disks == s->disks && snap->buffers == BUFFERS);
	for (int f = 0; f < files; f++) {
		const struct status_file *a = &snap->file[f];
		const int dir = kept_as(kept[f].disk, kept[f].path, (size_t)(strrchr(kept[f].path, '/') - kept[f].path));
		struct status_part part[3];
		CHECK(!strcmp(a->path, kept[f].path) && !strcmp(snap->disk[a->disk].name, kept[f].disk));
		CHECK(a->inode == kept[f].inode && a->home == kept[f].home && a->bytes == kept[f].bytes);
		CHECK(a->blocks == kept[f].blocks && a->dir == dir && status_file_named(snap, a->path) == f);
		CHECK(!strcmp(snap->disk[a->disk].above[0], "VFS") && !strcmp(snap->disk[a->disk].above[2], "buffers"));
		for (int d = -1; d < s->disks; d++) {
			const long all = d < 0 ? BUFFERS : blocks[d];
			long row[2 * SNAP_ROWS + 1], marked = 0, drawn = 0, before = -1;
			for (long at = 0; at < all; at++) {
				int on = d, is = 0;
				long block = at;
				if (d < 0) {
					for (on = s->disks - 1; on >= 0 && strcmp(s->disk[on].device, held[at].disk); on--) ;
					block = held[at].block;
				}
				if (on == a->disk)
					is = block == a->home ? 2 : whose[on][block] == f ? 3 : dir >= 0 && whose[on][block] == dir;
				CHECK(status_mark(snap, f, d, at) == is);
				CHECK(status_owner(snap, d, at) == (on < 0 ? -1 : whose[on][block]));
				marked += is != 0;
			}
			const int rows = status_rows(snap, f, d, row);
			for (int r = 0; r < rows; r++) {
				if (row[r] < 0) continue;
				CHECK(row[r] % SNAP_WIDE == 0 && row[r] > before && row[r] < all);
				CHECK((r && row[r - 1] < 0) == (row[r] != (before < 0 ? 0 : before + SNAP_WIDE)));
				before = row[r];
				for (int i = 0; i < SNAP_WIDE; i++) drawn += status_mark(snap, f, d, row[r] + i) != 0;
			}
			CHECK(drawn == marked || (drawn < marked && a->blocks > (SNAP_ROWS - 3) * SNAP_WIDE));
		}
		status_parts(part, snap, f);
		CHECK(part[0].says[0] && part[1].says[0] && !part[2].says[0] == !a->blocks && part[1].kind == kind_named("inodes"));
	}
	const int first = status_first_file(snap);
	CHECK(snap->file[first].dir >= 0 && snap->file[first].held > 0);
	printf("check-status: %d files on %d disks, the first one that Snapshot shows is %s\n", files, s->disks,
	       snap->file[first].path);
	free(snap);
}

/* What the blocks of the disks are for.  The second list has every block once, in order, and the third one says more about
 * some of them.  As many are free as /proc/mounts says, and a block that is in a buffer too is of the same kind there.  Each
 * file has as many blocks as its bytes need.  `buf`: what /proc/buf said just before. */
static void extents(const struct status *s, char *buf)
{
	char *whole = monitor_ask("extents"), *text = whole ? strdup(whole) : NULL, *rest = text, *line;
	signed char *of[STATUS_DISKS] = { NULL };	/* the kind of each block, */
	short *whose[STATUS_DISKS] = { NULL };		/* and its file, or -1 */
	long blocks[STATUS_DISKS] = { 0 }, next[STATUS_DISKS] = { 0 };
	int list = 0, disks = 0, there = 0;
	CHECK(text);
	inodes(text);
	while (list < 4 && (line = strsep(&rest, "\n"))) {
		char disk[16], what[16], path[200];
		long at, many;
		int i = 0, number, file = -1;
		if (!*line || *line == '#') continue;
		if (!strncmp(line, "DISK ", 5)) {
			list++;
		} else if (list == 1) {
			CHECK(disks < s->disks && sscanf(line, "%15s %ld %d %15s", disk, &blocks[disks], &number, what) == 4);
			CHECK(!strcmp(disk, s->disk[disks].device) && blocks[disks] == s->disk[disks].kb / 4);
			CHECK(number > 0 && !strncmp(disk, what, strlen(what)));
			CHECK((of[disks] = calloc((size_t)blocks[disks], 1)));
			CHECK((whose[disks] = malloc((size_t)blocks[disks] * sizeof *whose[0])));
			disks++;
		} else if (list < 4) {
			CHECK(sscanf(line, "%15s %ld %ld %15s %199[^\n]", disk, &at, &many, what, path) == 2 + list);
			while (i < disks && strcmp(s->disk[i].device, disk)) i++;
			CHECK(i < disks && many > 0 && at >= 0 && many <= blocks[i] - at && (list > 2 || at == next[i]));
			memset(of[i] + at, kind_named(what), (size_t)many);
			if (list == 2) next[i] = at + many;
			else CHECK((file = kept_as(disk, path, strlen(path))) >= 0);
			if (file >= 0) kept[file].blocks += many;
			for (long b = at; b < at + many; b++) whose[i][b] = (short)file;
		}
	}
	free(text);
	CHECK(disks == s->disks && list == 4);
	for (int f = 0; f < files; f++) CHECK(kept[f].blocks == (kept[f].bytes + 4095) / 4096);
	pictures(buf, whole, whose, blocks, s);
	free(buf);
	free(whole);
	for (int i = 0; i < disks; i++) {
		long in[KINDS] = { 0 };
		CHECK(next[i] == blocks[i]);
		for (long b = 0; b < blocks[i]; b++) in[of[i][b]]++;
		CHECK(in[0] > 0 && in[1] > 0);			/* file, directory */
		CHECK(in[kind_named("free")] == s->disk[i].free_kb / 4 && in[kind_named("superblock")] == 1);
		for (int k = 0; k < BUFFERS; k++) {
			if (strcmp(held[k].disk, s->disk[i].device)) continue;
			CHECK(of[i][held[k].block] == kind_named(held[k].kind));
			there++;
		}
		for (int f = 0; f < files; f++)
			CHECK(strcmp(kept[f].disk, s->disk[i].device) || of[i][kept[f].home] == kind_named("inodes"));
		free(of[i]);
		free(whose[i]);
	}
	CHECK(there > 0);
}

/* The three sentences under the picture of this file. */
static int tells(const struct status_snap *s, const char *path, const char *one, const char *two, const char *three)
{
	struct status_part part[3];
	const char *const say[3] = { one, two, three };
	int right = 1;
	status_parts(part, s, status_file_named(s, path));
	for (int i = 0; i < 3; i++) {
		if (strcmp(part[i].says, say[i])) printf("check-status: it says \"%s\" and not \"%s\"\n", part[i].says, say[i]);
		right &= !strcmp(part[i].says, say[i]);
	}
	return right;
}

/* The same with texts that have the examples of ADR-0063, and with texts that are no such lists. */
static void sentences(void)
{
	static const char buf[] =
		"# about\nLREAD 90 blocks asked for\nBREAD 20 of them\nBWRITE 30 written\n\nKIND        BUFFERS\nfile 6\n"
		"directory 1\ninodes 1\nbitmap 1\nsuperblock 0\nfree 0\n- 2\n\nBUF  DISK      BLOCK  USES  KIND\n"
		"  0  ram          55     1  -\n  1  ramdisk0     15     1  file /usr/bin/ftpd\n"
		"  2  ramdisk0     16     1  file /usr/bin/ftpd\n  3  vioblk0     258     2  directory /home\n"
		"  4  vioblk0     263     2  file /home/notes.txt\n  5  vioblk0       2     2  inodes\n"
		"  6  ramdisk0     17     1  file /usr/bin/ftpd\n  7  ramdisk0     20     2  file /usr/bin/cat\n"
		"  8  vioblk0     261     2  file /home/two parts\n  9  vioblk0     265     2  file /home/two parts\n"
		" 10  vioblk0       1     1  bitmap\n 11  -             0     0  -\n";
	static const char layers[] =
		"3 files in /home /etc\nVFS  r  w\nkfs  r  w\nbuffers  r  w\nvioblk  r  w\nvioblk0  65536 KB\n\n"
		"30 files in /usr/bin\nVFS  r  w\nkfs  r  w\nbuffers  r  w\nramdisk  r  w\nramdisk0  512 KB\n";
	static const char lists[] =
		"# about\n\nDISK       BLOCKS  DRIVER\nramdisk0      128  3 ramdisk\nvioblk0     16384  5 vioblk\n\n"
		"DISK        BLOCK  COUNT  KIND\nramdisk0        0      1  superblock\nramdisk0        1      1  bitmap\n"
		"ramdisk0        2      2  inodes\nramdisk0        4     18  file\nramdisk0       22    106  free\n"
		"vioblk0         0      1  superblock\nvioblk0         1      1  bitmap\nvioblk0         2    256  inodes\n"
		"vioblk0       258      8  file\nvioblk0       266  16118  free\n\nDISK        BLOCK  COUNT  KIND\n"
		"vioblk0       258      1  directory /home\nvioblk0       263      1  file /home/notes.txt\n"
		"vioblk0       264      1  file /home/one\nvioblk0       260      2  file /home/two parts\n"
		"vioblk0       265      1  file /home/two parts\nramdisk0        6      1  directory /usr/bin\n"
		"ramdisk0        4      2  file /usr/bin/ps\nramdisk0       15      3  file /usr/bin/ftpd\n"
		"ramdisk0       20      2  file /usr/bin/cat\nvioblk0       259      1  directory /etc\n\n"
		"DISK     INODE  BLOCK    BYTES  FILE\nvioblk0      1      2     4096  /home\n"
		"vioblk0      6      2       11  /home/notes.txt\nvioblk0      7      2        1  /home/one\n"
		"vioblk0      8      2     9000  /home/two parts\nvioblk0      9      2        0  /home/new\n"
		"ramdisk0     1      2     4096  /usr/bin\nramdisk0     2      2     5304  /usr/bin/ps\n"
		"ramdisk0     7      2     9600  /usr/bin/ftpd\nramdisk0     9      2     5304  /usr/bin/cat\n"
		"vioblk0      2      2     4096  /etc\n";
	static const char *const says[][4] = {
		{ "/home/notes.txt", "Directory /home has the name. It says: inode 6.",
		  "Inode 6 says: 11 bytes, and they are in block 263.", "Block 263 has them. A copy is in buffer 4." },
		{ "/usr/bin/ftpd", "Directory /usr/bin has the name. It says: inode 7.",
		  "Inode 7 says: 9600 bytes, from block 15 on.", "Blocks 15 to 17 have them. All of them are in memory." },
		{ "/usr/bin/ps", "Directory /usr/bin has the name. It says: inode 2.",
		  "Inode 2 says: 5304 bytes, from block 4 on.", "Blocks 4 and 5 have them. None of them is in memory." },
		{ "/usr/bin/cat", "Directory /usr/bin has the name. It says: inode 9.",
		  "Inode 9 says: 5304 bytes, from block 20 on.", "Blocks 20 and 21 have them. 1 of them is in memory." },
		{ "/home/new", "Directory /home has the name. It says: inode 9.",
		  "Inode 9 says: 0 bytes, so it has no block.", "" },
		{ "/home/one", "Directory /home has the name. It says: inode 7.",
		  "Inode 7 says: 1 byte, and it is in block 264.", "Block 264 has it. It is not in memory." },
		{ "/home/two parts", "Directory /home has the name. It says: inode 8.",
		  "Inode 8 says: 9000 bytes, in 2 pieces. The first one begins at block 260.",
		  "3 blocks have them. 2 of them are in memory." },
		{ "/home", "VFS shows this directory of vioblk0 here.",
		  "Inode 1 says: 4096 bytes, and they are in block 258.", "Block 258 has them. A copy is in buffer 3." },
		{ "/etc", "VFS shows this directory of vioblk0 here.",
		  "Inode 2 says: 4096 bytes, and they are in block 259.", "Block 259 has them. It is not in memory." },
	};
	static const struct { int disk; long at; const char *says; } tell[] = {
		{ 1, 1, "Block 1 of vioblk0: bitmap. In buffer 10." }, { 1, 300, "Block 300 of vioblk0: free. Not in memory." },
		{ 0, 0, "Block 0 of ramdisk0: superblock. Not in memory." }, { -1, 5, "Block 2 of vioblk0: inodes. In buffer 5." },
		{ -1, 0, "Buffer 0 has block 55 of ram. That disk is not mounted." }, { -1, 11, "Buffer 11 is still empty." },
		{ 1, 16384, "" }, { -1, 12, "" },
	};
	struct status_snap *s = status_snap(buf, lists, layers);
	char wrong[sizeof lists + 130 * 50], text[96];
	long row[2 * SNAP_ROWS + 1];
	CHECK(s && s->files == 10 && s->disk[1].kb == 65536 && !strcmp(s->disk[1].above[3], "vioblk"));
	for (unsigned i = 0; i < sizeof says / sizeof says[0]; i++) CHECK(tells(s, says[i][0], says[i][1], says[i][2], says[i][3]));
	for (unsigned i = 0; i < sizeof tell / sizeof tell[0]; i++) {
		status_tell(text, sizeof text, s, tell[i].disk, tell[i].at);
		CHECK(!strcmp(text, tell[i].says));
	}
	const int notes = status_file_named(s, "/home/notes.txt");
	CHECK(status_first_file(s) == notes && status_file_named(s, "/home/not there") == -1);
	CHECK(status_rows(s, notes, 1, row) == 4 && row[0] == 0 && row[1] == -1 && row[2] == 256 && row[3] == -1);
	CHECK(status_rows(s, notes, 0, row) == 8 && row[7] == 112 && status_rows(s, notes, -1, row) == 1 && row[0] == 0);
	free(s);

	/* Without one of its lines the list of all blocks is not complete, and without the last list nobody knows the inodes. */
	char *line = strstr(strcpy(wrong, lists), "ramdisk0        0"), *last = strstr(wrong, "vioblk0       266");
	for (; line <= last; line = strchr(line, '\n') + 1) {
		const size_t at = (size_t)(line - wrong);
		memmove(line, strchr(line, '\n') + 1, strlen(strchr(line, '\n') + 1) + 1);
		CHECK(!status_snap(buf, wrong, layers));
		strcpy(wrong, lists);
		line = wrong + at;
	}
	*strstr(wrong, "DISK     INODE") = 0;
	CHECK(!status_snap(buf, wrong, layers) && !status_snap(buf, "", layers) && !status_snap("", lists, layers));
	CHECK(!status_snap(buf, lists, ""));

	/* More files than there is room for: they are counted. */
	strcpy(wrong, lists);
	for (int i = 0; i < 130; i++) sprintf(wrong + strlen(wrong), "vioblk0    %3d      5        0  /etc/a%d\n", 100 + i, i);
	CHECK((s = status_snap(buf, wrong, layers)) && s->files == SNAP_FILES && s->more == 10 + 130 - SNAP_FILES);
	CHECK(s->file[SNAP_FILES - 1].dir == status_file_named(s, "/etc"));
	free(s);
}

/* ---- what read() and write() did, as the view Flow shows it ---------- */

/* The sentence under the picture of this step. */
static int says(const struct status_calls *r, int call, int step, const char *words)
{
	struct status_sight v;
	status_sight(&v, r, call, step);
	if (strcmp(v.words, words)) printf("check-status: it says \"%s\" and not \"%s\"\n", v.words, words);
	return !strcmp(v.words, words);
}

/* Each step goes one box down or one box up.  One arrow belongs to it, the one between these two boxes; and those that are
 * shown with it were taken before it, or will be after it.  Returns how many bytes the file system copied. */
static long walk(const struct status_calls *r, int call)
{
	const struct status_call *c = &r->call[call];
	long sum = 0, n;
	for (int step = 1, at = 0; step <= c->steps; step++) {
		struct status_sight v;
		const char *copies;
		int arrows = 0;
		status_sight(&v, r, call, step);
		const int up = v.at < at, low = up ? v.at : at;
		CHECK(v.at == low + !up && v.at < v.boxes && !v.box[v.at].dark && v.words[0] && !strstr(v.words, "null"));
		CHECK(v.arrow[low][up].step == step && v.arrow[low][up].says[0]);
		for (int i = 0; i + 1 < v.boxes; i++)
			for (int k = 0; k < 2; k++) {
				arrows += v.arrow[i][k].step == step;
				CHECK((v.arrow[i][k].step == 0) == v.box[i + 1].dark && v.box[i + 1].name[0] && v.box[i + 1].fn[0]);
				CHECK(v.box[i + 1].dark || v.arrow[i][0].step < v.arrow[i][1].step);
			}
		CHECK(arrows == 1);
		if ((copies = strstr(v.words, " copies ")) && sscanf(copies, " copies %ld byte", &n) == 1) sum += n;
		at = v.at;
	}
	return sum;
}

/* What is done with files between two looks: somebody writes into a new file, reads it into a pipe, and copies a program.
 * The pipe is no file, so it is not in the record.  Then the record of the example in ADR-0062, with the words that it has
 * there; the same with the block in memory; and texts that are no record. */
static void file_calls(const struct status *s)
{
	static const char does[] = "touch /home/new\recho /home/new hello\rcat /home/new | wc\rcp /usr/bin/ping /home/two\r";
	static struct status_calls r;
	struct status_layers l;
	struct status now = *s;
	int wrote = 0, read = 0, ended = 0, copied = 0, disks = 0;
	free(monitor_ask("bio"));		/* this look begins a record */
	serial_input((const uint8_t *)does, sizeof does - 1);
	for (int i = 0; i < 50 && disk(&now, "/home")->written < disk(s, "/home")->written + 12; i++) {
		usleep(100000);
		CHECK(ask(&now, "mounts", status_mounts));
	}
	usleep(500000);				/* for the end of cp */
	char *text = monitor_ask("bio"), *way = monitor_ask("layers");
	CHECK(way && status_layers(&l, way) && text && status_bio(&r, &l, text));
	CHECK(r.buffers == BUFFERS && r.block == 4096 && r.lasts > 500 && !r.full);
	free(text);
	free(way);
	for (int i = 0; i < r.calls; i++) {
		const struct status_call *c = &r.call[i];
		const struct status_kind *k = &r.layers.kind[c->kind];
		struct status_sight v;
		CHECK(c->kind >= 0 && c->tid > 0 && c->fd == 3 + !!strstr(c->title, " writes /home/two"));
		CHECK(walk(&r, i) == c->got);		/* what came from the file, or went into it */
		status_sight(&v, &r, i, 1);
		CHECK(v.boxes == 5 && !strcmp(v.disk, k->layer[4].name) && v.kb == k->layer[4].kb);
		for (int b = 1; b < 5; b++) CHECK(!strcmp(v.box[b].name, k->layer[b - 1].name));
		wrote  += !strcmp(c->title, "user-init-0 writes /home/new") && !strcmp(c->gives, "6 bytes, disk");
		read   += !strcmp(c->title, "cat reads /home/new") && !strcmp(c->gives, "6 bytes, memory") && c->steps == 6;
		ended  += !strcmp(c->title, "cat reads /home/new") && !strcmp(c->gives, "0 bytes, end") && c->steps == 4;
		copied += !strncmp(c->title, "cp ", 3) && c->got > r.block;
		disks  += strstr(c->gives, ", disk") != NULL;
	}
	printf("check-status: a record of %d calls, %d of them with the disk\n", r.calls, disks);
	CHECK(wrote == 1 && read == 1 && ended == 1 && copied >= 2);

	static const char kinds_are[] =
		"3 files in /home /etc\nVFS  sys_read_impl  sys_write_impl\nkfs  regfile_read  regfile_write\n"
		"buffers  bread  bwrite\nvioblk  vioblk_strategy  vioblk_strategy\nvioblk0  65536 KB\n\n"
		"90 files in /usr/bin\nVFS  sys_read_impl  sys_write_impl\nkfs  regfile_read  regfile_write\n"
		"buffers  bread  bwrite\nramdisk  ramdisk_strategy  ramdisk_strategy\nramdisk0  512 KB\n\n"
		"600 files in /bin /etc /lib /usr\nVFS  sys_read_impl  sys_write_impl\nkernel  blob_read  -\n";
	static const char record[] =
		"# about\nrecord of 2003 ms, 64 buffers of 4096 bytes\n\n"
		"cat 39  /home/notes.txt\n"
		"=> sys_read_impl       VFS      3, 1024\n"
		" -> regfile_read       kfs      byte 0\n"
		"  -> bread             buffers  block 263\n"
		"   -> vioblk_strategy  vioblk   vioblk0\n"
		"   <- vioblk_strategy           25 us\n"
		"  <- bread                      buffer 24\n"
		" <- regfile_read                11\n"
		"<= sys_read_impl                11\n\n"
		"my program 2 7  /home/a b\n"
		"=> sys_read_impl       VFS      3, 1024\n"
		" -> regfile_read       kfs      byte 0\n"
		"  -> bread             buffers  block 263\n"
		"  <- bread                      buffer 24\n"
		" <- regfile_read                11\n"
		"<= sys_read_impl                11\n\n"
		"cat 39  /home/notes.txt\n"
		"=> sys_read_impl       VFS      3, 1024\n"
		" -> regfile_read       kfs      byte 11\n"
		" <- regfile_read                0\n"
		"<= sys_read_impl                0\n\n"
		"cat 40  /etc/motd\n"
		"=> sys_read_impl       VFS      3, 1024\n"
		" -> blob_read          kernel   byte 0\n"
		" <- blob_read                   1\n"
		"<= sys_read_impl                1\n\nfull\n";
	static const char *const words[] = {
		"File 3 of cat is /home/notes.txt. It is a file of kfs.",
		"cat is at byte 0 of the file. That byte is in block 263 of the disk.",
		"Block 263 is in none of the 64 buffers. It gets buffer 24.",
		"vioblk reads block 263 from vioblk0 into buffer 24. That took 25 µs.",
		"Now block 263 is in memory.",
		"kfs copies 11 bytes from buffer 24 to buf, in the memory of cat.",
		"VFS passes the number on.",
		"read() gives 11 to cat.",
	};
	char wrong[sizeof record];
	struct status_sight v;
	CHECK(status_layers(&l, kinds_are) && status_bio(&r, &l, record) && r.calls == 4 && r.full && r.lasts == 2003);
	for (int i = 0; i < 8; i++) CHECK(says(&r, 0, i + 1, words[i]));
	CHECK(r.call[0].steps == 8 && !strcmp(r.call[0].asks, "read(3, buf, 1024)") && r.call[0].tid == 39);
	CHECK(!strcmp(r.call[0].gives, "11 bytes, disk") && !strcmp(r.call[1].gives, "11 bytes, memory"));
	CHECK(!strcmp(r.call[2].gives, "0 bytes, end") && !strcmp(r.call[3].gives, "1 byte, memory"));
	CHECK(!strcmp(r.call[1].who, "my program 2") && r.call[1].tid == 7 && !strcmp(r.call[1].path, "/home/a b"));
	CHECK(says(&r, 1, 3, "Block 263 is in memory already, in buffer 24. The disk is not needed."));
	CHECK(says(&r, 2, 2, "The file ends here. There is nothing more to read."));
	for (int i = 0; i < r.calls; i++) walk(&r, i);
	status_sight(&v, &r, 1, 3);		/* the driver and the disk are there, and dark */
	CHECK(v.boxes == 5 && v.at == 3 && v.box[4].dark && !strcmp(v.box[4].name, "vioblk") && !strcmp(v.disk, "vioblk0"));
	status_sight(&v, &r, 3, 2);		/* a file inside the kernel has neither */
	CHECK(v.boxes == 3 && !v.disk[0]);
	for (const char *cut = record; (cut = strstr(cut, "\n")); cut++) {
		strcpy(wrong, record);		/* a line is missing */
		char *line = wrong + (cut + 1 - record), *end = strchr(line, '\n');
		if (!end || !strchr("=-< ", *line)) continue;
		memmove(line, end + 1, strlen(end + 1) + 1);
		CHECK(!status_bio(&r, &l, wrong));
	}
	CHECK(!status_bio(&r, &l, "# about\nno record yet.  This look has begun one.\n") && !status_bio(&r, &l, ""));
	CHECK(status_bio(&r, &l, "record of 5 ms, 64 buffers of 4096 bytes\n\nno read() and no write() of a file\n") && !r.calls);
}

int main(int argc, char **argv)
{
	const struct machine_parts parts = { .cpus = 4, .megabytes = 256, .kernel = argv[1],
	                                     .net = 1 };
	if (argc != 2) return 1;
	serial_output = output;
	CHECK(!monitor_ask("ps"));		/* there is nobody yet */
	sentences();
	for (int time = 0; time < 2; time++) {
		struct status s = { 0 }, later;
		int shells = 0, monitors = 0, sleepers = 0, runners = 0, open = 0;
		pthread_t cpu;
		CHECK(!machine_new(&parts));
		pthread_create(&cpu, NULL, run, NULL);
		for (int i = 0; i < 100 && !(ask_all(&s) && s.cores == 4 && s.threads > 12
		                                && s.ports == 2 && s.dns[0]); i++)
			usleep(100000);
		/* A shell that sleeps has the priority of a program, 30, and a thread of the kernel
		 * has 60; one that stands for a core with nothing to do has none. */
		for (int i = 0; i < s.threads; i++) {
			const struct status_thread *t = &s.thread[i];
			shells   += !strncmp(t->name, "user-init-", 10) && !t->kernel && t->priority == 30;
			monitors += !strcmp(t->name, "monitor") && t->kernel && t->priority == 60
			            && !strcmp(t->state, "RUN");	/* it is what answers */
			sleepers += !strcmp(t->state, "SLEEP");
			runners  += !strcmp(t->state, "RUN");
			CHECK(!t->idle || !t->priority);
		}
		CHECK(s.cores == 4 && !s.eevdf);	/* it starts with System V */
		CHECK(shells == 8 && monitors == 1 && sleepers >= 8 && runners == 4);
		/* The thread that answers here runs on the first core at that moment, and
		 * the row of that core leaves it out. */
		CHECK(s.runs[0][0] && strcmp(s.runs[0], "monitor"));
		CHECK(s.runs[1][0] && s.runs[2][0] && s.runs[3][0]);
		CHECK(s.switches > 10 && s.calls > 10 && s.interrupts > 10 && s.intrs == 5);
		CHECK(s.loadavg[0] >= 0 && s.loadavg[0] < 64 && s.loadavg[2] <= s.loadavg[0] + 0.01);
		CHECK(s.ram_kb == 256 * 1024 && s.ram_free_kb > 0 && s.ram_free_kb < s.ram_kb);
		CHECK(s.home_kb >= 256 && s.home_free_kb > 0 && s.home_free_kb < s.home_kb && s.home_in_ram);
		/* The programs were written to the disk of /usr/bin when kappara started. */
		const struct status_disk *bin = disk(&s, "/usr/bin"), *home = disk(&s, "/home");
		CHECK(s.disks == 2 && !strcmp(bin->type, "kfs") && !strncmp(bin->device, "ramdisk", 7));
		CHECK(bin->kb > bin->free_kb && bin->free_kb > 0 && bin->written > 10);
		CHECK(home->kb == s.home_kb && home->free_kb == s.home_free_kb && home->written >= 1);
		CHECK(strcmp(home->device, bin->device) && home->read >= 0);
		layers(&s);
		extents(&s, buffers(&s));
		file_calls(&s);
		CHECK(s.pages_free * 4 == s.ram_free_kb && s.objects > 100 && s.objects_kb > 10);
		const struct status_net *eth = net(&s, "eth0"), *lo = net(&s, "lo0");
		CHECK(s.nets == 2);
		CHECK(!strcmp(eth->ip, "10.0.2.15") && !strcmp(eth->mask, "255.255.255.0"));
		CHECK(!strcmp(lo->ip, "127.0.0.1") && !strcmp(lo->mask, "255.0.0.0"));
		CHECK(!strcmp(s.gateway, "10.0.2.2") && !strcmp(s.dns, "10.0.2.3"));
		CHECK(eth->packets_in >= 2 && eth->in > 400 && eth->packets_out >= 2 && eth->out > 400);
		CHECK(eth->mtu == 1500 && lo->mtu >= 1500);
		CHECK(s.ports == 2 && s.port[0] + s.port[1] == 21 + 23 && !s.peers);
		long objects = 0;
		for (int i = 0; i < s.slabs; i++) {
			CHECK(s.slab[i].used <= s.slab[i].all && s.slab[i].each >= 16);
			CHECK(strcmp(s.slab[i].name, "size-64") || s.slab[i].each == 64);
			objects += s.slab[i].used;
		}
		CHECK(s.slabs == 18 && objects > s.objects * 9 / 10 && objects < s.objects * 11 / 10);
		/* What kappara has of STREAMS, and the streams that are open: a terminal for each of
		 * the eight shells, and the network card under IP. */
		for (int i = 0; i < s.streams; i++) open += s.stream[i].count;
		printf("check-status: %d modules, %d drivers, %d disk drivers, %d open streams of %d kinds\n",
		       s.modules, s.drivers, s.disk_drivers, s.open_streams, s.streams);
		CHECK(s.modules >= 10 && s.drivers >= 20 && s.disk_drivers >= 1);
		int ldterm = 0, clone = 0, tty_driver = 0, ramdisk = 0;
		for (int i = 0; i < s.modules; i++) ldterm += !strcmp(s.module[i], "ldterm");
		for (int i = 0; i < s.drivers; i++) {
			clone      += s.driver[i].number == 30 && !strcmp(s.driver[i].name, "clone");
			tty_driver += s.driver[i].number == 14 && !strcmp(s.driver[i].name, "tty");
		}
		for (int i = 0; i < s.disk_drivers; i++) ramdisk += !strcmp(s.disk_driver[i].name, "ramdisk");
		CHECK(ldterm == 1 && clone == 1 && tty_driver == 1 && ramdisk == 1);
		CHECK(s.open_streams >= 12 && open == s.open_streams);
		/* Each has a stream head, and each piece of it a pair of queues.  A listener is a
		 * TCP connection for the kernel too, and the kinds for longer messages are added up. */
		int pairs = 0;
		for (int i = 0; i < s.streams; i++) pairs += s.stream[i].count * s.stream[i].pieces;
		CHECK(status_objects(&s, "stream_head").used == s.open_streams);
		CHECK(status_objects(&s, "queue").used == pairs);
		CHECK(status_objects(&s, "tcp_tcb").used >= 2);
		CHECK(status_objects(&s, "mblk").all >= 28 && status_objects(&s, "mblk").kb >= 4);
		CHECK(status_objects(&s, "databuf_").all >= 3 && status_objects(&s, "databuf_").kb >= 4);
		CHECK(!status_objects(&s, "nothing").all);
		const struct status_stream *tty = stream(&s, "tty", PROGRAM), *card = stream(&s, "eth0_drv", KERNEL);
		const struct status_stream *ctl = stream(&s, "ip_ctl", KERNEL), *tcp = stream(&s, "tcp", PROGRAM);
		const struct status_stream *inner = stream(&s, "tcp", KERNEL);
		CHECK(tty->count == 8 && tty->pieces == 3 && !strcmp(tty->piece[0], "strhead"));
		CHECK(!strcmp(tty->piece[1], "ldterm") && !strcmp(tty->piece[2], "tty"));
		CHECK(!tty->note[0] && !tty->under[0] && !tty->group && !tty->below);
		/* A read of a program comes to VFS first, and then to the head of the stream (ADR-0066). */
		CHECK(s.entries == 2 && !strcmp(s.entry[0].name, "VFS") && !strcmp(s.entry[1].name, tty->piece[0]));
		CHECK(!strcmp(s.entry[0].reads, "sys_read_impl") && !strcmp(s.entry[0].writes, "sys_write_impl"));
		CHECK(!strcmp(s.entry[1].reads, "stream_read") && !strcmp(s.entry[1].writes, "stream_write"));
		/* IP is a multiplexor.  The network card's stream is linked under the stream ip_ctl,
		 * whose driver is ip, and so is below ip.  The streams of TCP end in ip: they are
		 * above it.  A program has one of them open.  The kernel's own have names that share too
		 * little to be a name. */
		CHECK(card->count == 1 && card->pieces == 2 && !strcmp(card->piece[1], "eth0"));
		CHECK(!strcmp(card->under, "ip_ctl") && card->group && card->below && !card->note[0]);
		CHECK(ctl->count == 1 && ctl->pieces == 2 && !strcmp(ctl->piece[1], "ip"));
		CHECK(ctl->group == card->group && !ctl->below);
		CHECK(tcp->count >= 1 && tcp->pieces == 3 && !strcmp(tcp->piece[1], "tcp"));
		CHECK(!strcmp(tcp->piece[2], "ip") && tcp->group == card->group && !tcp->below);
		CHECK(inner->count >= 2 && inner->pieces == 3 && !strcmp(inner->piece[1], "tcp"));
		CHECK(!strcmp(inner->piece[2], "ip") && inner->group == card->group && !inner->below);
		int linked = 0;
		const char *mux = status_multiplexor(&s, card->group, &linked);
		CHECK(mux && !strcmp(mux, "ip") && linked == 2);	/* the network card and lo0 */
		CHECK(!status_multiplexor(&s, card->group + 1, &linked) && !linked);
		CHECK(!s.streams_cut);
		/* A list that kappara had no room to end: the line that was cut is not a stream. */
		char *whole = monitor_ask("streams");
		struct status all = { 0 }, less = { 0 };
		CHECK(whole && strlen(whole) > 40 && status_streams(&all, whole) && !all.streams_cut);
		long_list(whole);
		whole[strlen(whole) - 20] = 0;		/* in the middle of the last line */
		CHECK(status_streams(&less, whole) && less.streams_cut);
		CHECK(less.open_streams == all.open_streams - 1 && less.modules == all.modules);
		for (int i = 0; i < less.streams; i++)
			for (int k = 0; k < less.stream[i].pieces; k++) {
				int known = 0;
				for (int j = 0; j < all.streams; j++)
					for (int m = 0; m < all.stream[j].pieces; m++)
						known += !strcmp(less.stream[i].piece[k], all.stream[j].piece[m]);
				CHECK(known);
			}
		free(whole);
		many_connections();
		/* kappara asked who the router is when it got its address, and ARP keeps the answer. */
		CHECK(s.neighbours >= 1 && !strcmp(s.neighbour[0].ip, "10.0.2.2"));
		CHECK(strlen(s.neighbour[0].mac) == 17 && !strcmp(s.neighbour[0].net, "eth0"));
		CHECK(s.neighbour[0].age >= 0 && s.neighbour[0].age < 60);
		char *none = monitor_ask("nothing");
		CHECK(none && !*none);
		free(none);

		/* A share is never more than all of the time, nor less than nothing. */
		struct status phone = { 0 };
		CHECK(!status_mounts(&phone, "vioblk0 on /home type kfs 65536 KB, 65000 KB free\n")
		      && phone.home_kb == 65536 && !phone.home_in_ram);
		CHECK(status_share(1.00, 2.02, 1.0) == 1 && status_share(2.00, 1.00, 1.0) == 0);
		CHECK(status_share(1.00, 1.25, 1.0) == 0.25 && status_share(0, 0.5, 0) == 0);

		/* Something to do: a program that enters the kernel 100,000 times. */
		CHECK(ask_all(&s));
		serial_input((const uint8_t *)"\rspawn\r", 7);
		sleep(1);
		CHECK(ask_all(&later));
		double busy = 0;
		for (int i = 0; i < 4; i++) {
			CHECK(later.busy[i] >= s.busy[i]);
			busy += later.busy[i] - s.busy[i];
		}
		printf("check-status: %d threads, %ld KB free, %.2f s of work in 1 s\n",
		       later.threads, later.ram_free_kb, busy);
		CHECK(busy > 0.02 && busy < 4 * 1.2);
		/* What happened in that second: the program made its 100,000 system calls, the
		 * clock interrupted, and the work was done by programs and by the kernel's threads. */
		struct status_change c;
		status_changed(&c, &s, &later, 1.0);
		printf("check-status: in that second %.0f system calls, %.0f thread switches, %.0f interrupts;"
		       " %.1f%% busy: programs %.1f%%, system calls %.1f%%, the kernel's threads %.1f%%\n",
		       c.calls, c.switches, c.interrupts, 100 * c.busy, 100 * c.programs, 100 * c.in_calls,
		       100 * c.kernel);
		CHECK(c.calls >= 100000 && c.switches > 0 && c.interrupts >= 50);
		CHECK(c.busy > 0.005 && c.busy <= 1 && c.kernel >= 0 && c.in_calls > 0 && c.programs >= 0);
		for (int i = 0; i < later.threads; i++) CHECK(c.thread[i] >= 0 && c.thread[i] <= 1);
		CHECK(status_rate(10, 30, 2) == 10 && status_rate(30, 10, 2) == 0 && status_rate(1, 2, 0) == 0);
		if (!time) scheduler();
		/* tellme says what became of a question, and /proc/tellme counts it.  There is no
		 * language model here, so both are counted as answered without one. */
		CHECK(!later.answers.questions && !later.answers.alone);
		if (!time) {
			static const char ask2[] = "tellme how do i delete a folder\rtellme why is the sky blue\r";
			serial_input((const uint8_t *)ask2, sizeof ask2 - 1);
			for (int i = 0; i < 300 && !(ask_all(&later) && later.answers.questions == 2); i++)
				usleep(100000);
			const struct status_answers a = later.answers;
			printf("check-status: %ld questions, %ld without a model\n",
			       a.questions, a.without);
			CHECK(a.questions == 2 && a.without == 2);
			CHECK(!a.model && !a.learned && !a.alone);
		}
		/* Much at once.  Two programs with 53 threads make 25 connections of kappara to itself.
		 * That is 52 streams of TCP, both ends of each and the two that listen, and 64 is the
		 * most that a driver has (cdevsw.h).  With them the list is longer than the 4096 bytes
		 * that the kernel has for a text, and it comes whole, down to the oldest stream at its
		 * end.  Until the kernel sent it in pieces, it ended after some 46 streams.  All threads
		 * and all connections have room here too. */
		if (time) {
			static const char many[] = "load -q -t 6 -j 15 net send &\rload -q -t 6 -j 10 net send &\r";
			int most = 0, now = 0, threads = 0, ends = 0, connected = 0;
			size_t longest = 0;
			serial_input((const uint8_t *)many, sizeof many - 1);
			for (int i = 0; i < 300 && !(most >= 60 && now < 30); i++) {
				struct status m = { 0 };
				char *text = monitor_ask("streams");
				usleep(100000);
				if (!text) continue;
				CHECK(ask(&m, "ps", status_ps) && ask(&m, "tcp", status_tcp));
				if (m.threads > threads) threads = m.threads;
				if (m.peers > ends) ends = m.peers;
				CHECK(!m.more_peers);
				int all = 0;
				for (int k = 0; k < m.ports; k++) all += m.connected[k];
				if (all > connected) connected = all;
				CHECK(status_streams(&m, text) && !m.streams_cut);
				CHECK(stream(&m, "ip_ctl", KERNEL)->count == 1 && stream(&m, "tty", PROGRAM)->count == 8);
				now = m.open_streams;
				if (now > most) most = now;
				if (strlen(text) > longest) longest = strlen(text);
				free(text);
			}
			printf("check-status: %d streams open at once, a list of %zu bytes; %d threads; %d ends of"
			       " connections, %d of them at a service\n", most, longest, threads, ends, connected);
			CHECK(most >= 60 && now < 30 && longest > 4096 && threads > 70);
			CHECK(ends == 50 && connected == 25);
		}
		/* What kappara sends to itself is counted on lo0, each packet once out and once in.
		 * A sum of the network cards alone stood still while load ran. */
		CHECK(ask_all(&s));
		const double before = net(&s, "lo0")->packets_out;
		serial_input((const uint8_t *)"tcpconnect 127.0.0.1 23\r", 24);
		/* Until both ends are there and the first is established.  Asked a moment too early,
		 * kappara shows one end alone, or one that still waits for the other's answer. */
		for (int i = 0; i < 30 && !(ask_all(&later) && later.peers == 2
		                            && !strcmp(later.peer[0].state, "ESTABLISHED")); i++)
			usleep(100000);
		/* Once more: the counts of lo0 are read before the list of connections, so a
		 * connection that comes up between the two stands beside counts from before it. */
		CHECK(ask_all(&later));
		CHECK(later.peers == 2 && !strcmp(later.peer[0].state, "ESTABLISHED"));
		CHECK(later.peer[0].port == 23 || later.peer[1].port == 23);
		const struct status_net *own = net(&later, "lo0");
		printf("check-status: lo0 carried %.0f packets for a connection of kappara to itself\n",
		       own->packets_out - before);
		CHECK(own->packets_out >= before + 3 && own->out > 0);
		CHECK(own->packets_in == own->packets_out && own->in == own->out);
		/* TCP counts its packets, and each one to itself both as sent and as received.  The
		 * connection says how long an answer takes and how much may be on the way. */
		printf("check-status: TCP counted %.0f segments in and %.0f out for it\n",
		       later.segments_in - s.segments_in, later.segments_out - s.segments_out);
		CHECK(later.segments_out >= s.segments_out + 3 && later.segments_in >= s.segments_in + 3);
		CHECK(later.segments_again >= s.segments_again && !later.bad_sum && !later.damaged);
		CHECK(later.peer[0].window >= 536 && later.peer[0].round_ms >= 0 && later.peer[0].waits >= 0);
		status_changed(&c, &s, &later, 1.0);
		CHECK(c.packets_out[own - later.net] >= 3 && c.out[own - later.net] > 0);
		CHECK(c.packets_in[own - later.net] == c.packets_out[own - later.net]);
		CHECK(!monitor_ask("halt"));
		pthread_join(cpu, NULL);
		machine_free();
		CHECK(!monitor_ask("ps"));
	}
	puts("==> check-status PASS");
	return 0;
}
