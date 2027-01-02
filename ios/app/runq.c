/*
 * ios/app/runq.c -- the run queues as a drawing: which thread is where, now and in a snapshot
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "runq.h"

/* The speed of the balls.  All times below are divided by it. */
#define PACE		1.4
#define REPLAY		(PACE / 2)	/* the same in a replay, which somebody wants to follow */
/* A moment of a replay, one line, lasts so many times as long as in kappara, but until its balls have arrived
 * and have stayed on their cores for a while, and never longer than MOST ms.  While threads wait for a
 * core there is more to see, and all of it is quicker.  What comes of an interrupt has more time. */
static const struct pace { double slower, stays, moves; } pace_calm = { 95, 800, 1 },
                                                          pace_busy = { 24, 250, 0.55 },
                                                          pace_hit  = { 24, 400, 0.8 };
#define MOST		2500.0
#define A_HIT		700.0		/* ms: so long is an interrupt seen when it comes, */
#define A_CALL		400.0		/* one core that calls another, */
#define A_COLOUR	300.0		/* a system call that begins or ends, */
#define AN_END		250.0		/* and the end of an interrupt, and everything else in any case */
#define A_LOOK		850.0		/* ms: the balls have arrived before the next look at kappara */

/* ---- now: /proc/runq ------------------------------------------------- */

/* The lines behind the names of the columns, until an empty one or the end. */
int runq_read_now(struct runq_record *r, const char *text)
{
	static const char *const mode[] = { "user", "call", "kernel" };
	const char *at = strstr(text, "US  STEP ");
	r->steps = r->eevdf = 0;
	if (!at) return 0;
	const char *owed = strstr(at, " OWED");	/* a column that only EEVDF has */
	at = strchr(at, '\n');
	r->eevdf = owed && at && owed < at;
	for (; at && at[1] && at[1] != '\n' && r->steps < RUNQ_STEPS; at = strchr(at + 1, '\n')) {
		char name[8], core[8], where[8];
		struct runq_step s = { 0 };
		const int n = sscanf(at + 1, "%*f %7s %d %d %7s %d %7s %lf %lf %lf", name, &s.tid, &s.priority, core,
		                     &s.used, where, &s.owed, &s.due, &s.share);
		if (n < (r->eevdf ? 9 : 6)) break;
		if (!r->eevdf) s.owed = s.due = s.share = 0;	/* that was the line after it */
		for (int i = 0; i < 3; i++) if (!strcmp(where, mode[i])) s.kind = (enum runq_kind)i;
		s.runs = !strcmp(name, "run");
		s.core = atoi(core);
		if (s.core < 0 || s.core >= RUNQ_CORES || s.tid <= 0) break;
		r->step[r->steps++] = s;
	}
	return 1;
}

/* ---- the drawing ----------------------------------------------------- */

enum { UP = 44, DOWN = 350, OUT = 56, IN = 176, HOME = 328, ROW = 10 };	/* the tracks; the sleepers' box */
#define CORE_Y		(RUNQ_CORE_TOP + 38)
#define SMALL		0.72f		/* a ball that waits or sleeps */
static const int priority_of[RUNQ_LANES] = { 60, 30, 25, 20, 15, 10, 5, 0 };

float runq_core_x(int core) { return 84 + 76 * (float)core; }
float runq_lane_y(int lane) { return RUNQ_ROW + 190 + 28.4f * (float)lane; }
float runq_source_x(int source) { return RUNQ_LANE_LEFT + 25 + 55 * (float)source; }

/* EEVDF: lane 1 is for those whose turn has to be over now, and each one below it for STEP ms later. */
#define STEP		4.0
#define PIECE		20.0		/* the turn of a thread that computes; with System V it has 50 */

const char *runq_lane_name(int eevdf, int lane)
{
	static const char *const name[2][RUNQ_LANES] = { { "60", "30", "25", "20", "15", "10", "5", "0" },
	                                                 { "kernel", "0", "4", "8", "12", "16", "20", "later" } };
	return name[!!eevdf][lane];
}

/* kappara uses these eight priorities.  Another one would go into the nearest lane. */
static int lane_of(int priority)
{
	int best = 0;
	for (int i = 1; i < RUNQ_LANES; i++)
		if (abs(priority_of[i] - priority) < abs(priority_of[best] - priority)) best = i;
	return best;
}

/* With EEVDF the threads of programs have all the priority 30, and an account. */
static int has_account(const struct runq_state *s, int priority) { return s->eevdf && priority <= 30; }

/* The lane of one that waits. */
static int lane_for(const struct runq_state *s, int priority, double till)
{
	if (!has_account(s, priority)) return lane_of(priority);
	const double lane = 1 + (till - s->share) / STEP;
	return lane < 1.5 ? 1 : lane > RUNQ_LANES - 1.5 ? RUNQ_LANES - 1 : (int)(lane + 0.5);
}

/* Corners of a way, which become a track with round corners. */
struct corners { int n; float x[16], y[16]; };

static void to(struct corners *c, float x, float y)
{
	if (c->n && hypotf(x - c->x[c->n - 1], y - c->y[c->n - 1]) <= 0.5f) return;
	if (c->n < 16) {
		c->x[c->n]   = x;
		c->y[c->n++] = y;
	}
}

static void point(struct runq_path *p, float x, float y)
{
	const int n = p->points;
	if (n == RUNQ_POINTS) return;
	p->x[n]  = x;
	p->y[n]  = y;
	p->at[n] = n ? p->at[n - 1] + hypotf(x - p->x[n - 1], y - p->y[n - 1]) : 0;
	p->points++;
}

static void track(struct runq_path *p, const struct corners *c)
{
	p->points = 0;
	point(p, c->x[0], c->y[0]);
	for (int i = 1; i < c->n - 1; i++) {
		const float bx = c->x[i], by = c->y[i];
		const float ax = c->x[i - 1] - bx, ay = c->y[i - 1] - by, cx = c->x[i + 1] - bx, cy = c->y[i + 1] - by;
		const float la = hypotf(ax, ay), lc = hypotf(cx, cy), r = fminf(11, fminf(la, lc) / 2);
		for (int k = 0; k <= 8; k++) {
			const float t = (float)k / 8, a = (1 - t) * (1 - t) * r / la, b = t * t * r / lc;
			point(p, bx + ax * a + cx * b, by + ay * a + cy * b);
		}
	}
	if (c->n > 1) point(p, c->x[c->n - 1], c->y[c->n - 1]);
}

static float length(const struct runq_path *p) { return p->points ? p->at[p->points - 1] : 0; }

static void along(const struct runq_path *p, float d, float *x, float *y)
{
	int i = 1;
	while (i < p->points - 1 && p->at[i] < d) i++;
	const float step = i < p->points ? p->at[i] - p->at[i - 1] : 0;
	const float t = step > 0 ? fminf(fmaxf((d - p->at[i - 1]) / step, 0), 1) : 0;
	*x = p->x[i - 1] + (step > 0 ? (p->x[i] - p->x[i - 1]) * t : 0);
	*y = p->y[i - 1] + (step > 0 ? (p->y[i] - p->y[i - 1]) * t : 0);
}

int runq_rail(int n, struct runq_path *p)
{
	struct corners c = { 0 };
	if (n < 2 * RUNQ_CORES) {
		const float x = runq_core_x(n / 2);
		if (n % 2) { to(&c, UP, IN); to(&c, x, IN); to(&c, x, CORE_Y); }
		else       { to(&c, x, CORE_Y); to(&c, x, OUT); to(&c, DOWN, OUT); }
	} else if ((n -= 2 * RUNQ_CORES) == 0) {
		to(&c, runq_core_x(0), OUT);
		to(&c, DOWN, OUT);
		to(&c, DOWN, RUNQ_ASLEEP_Y);
		to(&c, 330, RUNQ_ASLEEP_Y);
	} else if (n == 1) {
		to(&c, RUNQ_LANE_LEFT, runq_lane_y(RUNQ_LANES - 1));
		to(&c, UP, runq_lane_y(RUNQ_LANES - 1));
		to(&c, UP, IN);
		to(&c, runq_core_x(RUNQ_CORES - 1), IN);
	} else if ((n -= 2) < 2 * RUNQ_LANES) {
		to(&c, n % 2 ? 330 : UP, runq_lane_y(n / 2));
		to(&c, n % 2 ? DOWN : 64, runq_lane_y(n / 2));
	} else return 0;
	track(p, &c);
	return 1;
}

/* Down from the box, along under the row, and down at the left of the core's track. */
#define BOX_END		28.5f
#define WIRE_Y		(RUNQ_ROW - 3.5f)
static float wire_x(int core) { return runq_core_x(core) - 21; }

int runq_line(int n, struct runq_path *p)
{
	p->points = 0;
	if (n < RUNQ_SOURCES) {
		point(p, runq_source_x(n), BOX_END);
		point(p, runq_source_x(n), WIRE_Y);
	} else if ((n -= RUNQ_SOURCES) < RUNQ_CORES) {
		point(p, wire_x(n), WIRE_Y);
		point(p, wire_x(n), RUNQ_CORE_TOP);
	} else if (n == RUNQ_CORES) {
		point(p, wire_x(0), WIRE_Y);
		point(p, runq_source_x(RUNQ_SOURCES - 1), WIRE_Y);
	} else return 0;
	return 1;
}

void runq_wire(int source, int core, struct runq_path *p)
{
	struct corners c = { 0 };
	to(&c, runq_source_x(source), BOX_END);
	to(&c, runq_source_x(source), WIRE_Y);
	to(&c, wire_x(core), WIRE_Y);
	to(&c, wire_x(core), RUNQ_CORE_TOP);
	track(p, &c);
}

/* Up to ten threads have a place in a lane.  Of more, the first eight have one, and the others
 * are a number at the end of it, the crowd. */
static struct runq_place place_in(int lane, int nth, int of)
{
	const int seen = of <= 10 ? of : 8;
	const float step = of <= 8 ? 32 : of <= 10 ? 236 / (float)(of - 1) : 28;
	struct runq_place p = { .kind = nth < seen ? RUNQ_WAITS : RUNQ_CROWD, .where = lane, .nth = nth };
	p.x = nth < seen ? 79 + (float)nth * step : 312;
	p.y = runq_lane_y(lane);
	return p;
}

/* Its seat; without one it goes to the end of the box, out of sight. */
static struct runq_place seat(int n)
{
	if (n < 0) return (struct runq_place){ .kind = RUNQ_ASLEEP, .where = -1,
	                                       .x = HOME - 14, .y = RUNQ_ASLEEP_Y + 27 };
	return (struct runq_place){ .kind = RUNQ_ASLEEP, .where = n, .x = 77.5f + 26.6f * (float)(n % ROW),
	                            .y = RUNQ_ASLEEP_Y + 27 * (float)(n / ROW - 1) };
}

/* From one place to the next: always on the tracks, never through the air.  `lane` is the queue through which it
 * comes to its core; -1: the one that it is in.  `climbs`: it waited all the time and still does, and moves up. */
static void way(struct runq_path *p, const struct runq_ball *b, const struct runq_place *go, int lane, int climbs)
{
	const struct runq_place *from = &b->place;
	const int waited  = from->kind == RUNQ_WAITS || from->kind == RUNQ_CROWD, runs = go->kind == RUNQ_RUNS;
	const int through = !runs ? go->where : lane >= 0 ? lane : waited ? from->where : lane_of(30);
	const float in = runs ? runq_lane_y(through) : go->y;
	struct corners c = { 0 };
	to(&c, b->x, b->y);
	if (climbs) {
		/* Straight there: nothing is between. */
	} else if (from->kind == RUNQ_RUNS) {
		to(&c, runq_core_x(from->where), OUT);
		to(&c, DOWN, OUT);
		to(&c, DOWN, in);
	} else if (waited && go->kind == RUNQ_ASLEEP) {
		const float x = runq_core_x(0);		/* it had a core since the last look */
		to(&c, UP, b->y);
		to(&c, UP, IN);
		to(&c, x, IN);
		to(&c, x, OUT);
		to(&c, DOWN, OUT);
		to(&c, DOWN, in);
	} else if (!waited || through != from->where) {
		/* It was awakened, or the kernel put it from its queue into another one: once a second
		 * those of a program go up (ADR-0033).  They come in as from a core, on the right. */
		to(&c, DOWN, b->y);
		to(&c, DOWN, in);
	}
	if (runs) {
		to(&c, UP, in);
		to(&c, UP, IN);
		to(&c, runq_core_x(go->where), IN);
	}
	to(&c, go->x, go->y);
	track(p, &c);
}

/* ---- who is where ---------------------------------------------------- */

static struct runq_thread *person(struct runq_state *s, int tid)
{
	int a = 0, b = s->people;
	while (a < b) {
		const int m = (a + b) / 2;
		if (s->person[m].tid < tid) a = m + 1;
		else b = m;
	}
	return a < s->people && s->person[a].tid == tid ? &s->person[a] : NULL;
}

/* In the order of the numbers: that of ps is another one after some hundred threads. */
static struct runq_thread *add_person(struct runq_state *s, int tid, int kernel)
{
	struct runq_thread *p = person(s, tid);
	if (p || s->people == RUNQ_THREADS) return p;
	int k = s->people++;
	for (; k && s->person[k - 1].tid > tid; k--) s->person[k] = s->person[k - 1];
	s->person[k] = (struct runq_thread){ .tid = tid, .kernel = !!kernel, .seat = -1 };
	return &s->person[k];
}

static enum runq_kind kind_of(const struct runq_thread *p)
{
	return p->kernel ? RUNQ_KERNEL : p->calls ? RUNQ_CALL : RUNQ_PROGRAM;
}

/* Each sleeps always at the same place, in the order of the numbers.  With more threads than places the last
 * place says how many have none. */
static void take_seats(struct runq_state *s)
{
	for (int i = 0; i < s->people; i++)
		s->person[i].seat = (signed char)(s->people <= RUNQ_SEATS || i < RUNQ_SEATS - 1 ? i : -1);
}

/* Who comes later gets a place that nobody has. */
static signed char free_seat(struct runq_state *s)
{
	unsigned taken = 0;
	for (int i = 0; i < s->people; i++) if (s->person[i].seat >= 0) taken |= 1u << s->person[i].seat;
	for (int k = 0; k < RUNQ_SEATS - 1; k++) if (!(taken >> k & 1)) return (signed char)k;
	for (int i = 0; i < s->people; i++) if (s->person[i].seat == RUNQ_SEATS - 1) s->person[i].seat = -1;
	return -1;
}

static void leave(struct runq_state *s, int tid)
{
	for (int i = 0; i < s->waits; i++)
		if (s->wait[i].tid == tid) {
			s->waits--;
			memmove(&s->wait[i], &s->wait[i + 1], (size_t)(s->waits - i) * sizeof s->wait[0]);
			return;
		}
}

/* To the end of the queue of its priority, or to the front.  EEVDF has one queue, in the order of the deadlines. */
static void enter(struct runq_state *s, int tid, int priority, double till, int front)
{
	int i = 0;
	leave(s, tid);
	if (s->waits == RUNQ_THREADS) return;
	while (i < s->waits && (s->wait[i].priority > priority || (s->wait[i].priority == priority
	       && (s->eevdf ? s->wait[i].till <= till + 0.006 : !front)))) i++;
	memmove(&s->wait[i + 1], &s->wait[i], (size_t)(s->waits - i) * sizeof s->wait[0]);
	s->wait[i] = (struct runq_wait){ .tid = tid, .priority = priority, .till = till,
	                                 .lane = lane_for(s, priority, till) };
	s->waits++;
}

/* So much of its turn it has used, in ms. */
static double used_of(int eevdf, int priority, double used, double owed, double due)
{
	return eevdf && priority <= 30 ? fmin(PIECE, fmax(0, PIECE - due - owed)) : used;
}

/* ---- a snapshot: what ftrace has written down ------------------------ */

#define KEPT		4096		/* lines from one state that is kept to the next */

static int is(const struct ftrace_step *e, enum ftrace_what what) { return e->kind == FTRACE_EVENT + what; }

/* A line for which there is a picture. */
static int known(const struct ftrace_step *e)
{
	if (e->kind < FTRACE_EVENT || e->kind > FTRACE_EVENT + SYS_EXIT || e->cpu >= RUNQ_CORES) return 0;
	if (is(e, IRQ_HANDLER_ENTRY) || is(e, IRQ_HANDLER_EXIT)) return e->a[0] < RUNQ_SOURCES;
	return !is(e, IPI_SEND_CPU) || (e->a[0] < RUNQ_CORES && e->a[1] < RUNQ_SOURCES);
}

static double ms_of(const struct runq_second *r, int line)	/* when it was, since the beginning */
{
	return (double)(int64_t)(r->line[line].ts - r->head->from) * 1000 / (double)r->head->hz;
}

/* What each should have got, since the first line.  The number goes round after 2^32. */
static double share_of(const struct runq_second *r, const struct ftrace_step *e)
{
	return (int32_t)((uint32_t)e->share - (uint32_t)r->line[0].share) / 100.0;
}

/* The interrupt that came to this core is over, and so is all that came of it. */
static void dark(struct runq_state *s, int core)
{
	s->core[core].irq = s->core[core].called = 0;
	for (int i = 0; i < s->people; i++) if (s->person[i].woken == core + 1) s->person[i].woken = 0;
}

/* Where a thread is when it gets a core, or when it waits or sleeps.  One that is in the kernel without a system call has
 * mostly touched a page that it does not have yet, or is new.  Nothing says when the kernel's work on that is over, so it
 * has the colour of the kernel only until it gets its core. */
static void says(struct runq_thread *p, const struct ftrace_of *of, int runs)
{
	if (of->mode != FTRACE_CALL || (runs && p->calls == 2)) p->calls = 0;
	else if (!runs && !p->calls) p->calls = 2;
}

static void takes_core(struct runq_state *s, int core, int tid, const struct ftrace_of *of, double ms)
{
	s->core[core].tid   = tid;
	s->core[core].used  = used_of(s->eevdf, of->prio, of->used, of->owed / 100.0, of->due / 100.0);
	s->core[core].since = ms;
}

/* Lines that say where everybody is: at the beginning, and again when nothing was written down for a moment.  Whoever
 * had a place to sleep keeps it. */
static void everybody(struct runq_state *s, const struct runq_second *r)
{
	struct runq_state was = *s;
	s->people = s->waits = 0;
	for (int i = 0; i < RUNQ_CORES; i++)
		s->core[i].tid = s->core[i].irq = s->core[i].callers = s->core[i].called = 0;
	for (; s->at < r->lines && is(&r->line[s->at], SCHED_STATE); s->at++) {
		const struct ftrace_step *e = &r->line[s->at];
		struct runq_thread *p = add_person(s, (int)e->from, e->of.mode == FTRACE_KERNEL);
		s->eevdf = e->eevdf;
		s->share = s->eevdf ? share_of(r, e) : 0;
		if (!p) continue;
		p->calls = e->of.mode == FTRACE_CALL;
		if (e->state == 'O') takes_core(s, e->cpu, p->tid, &e->of, ms_of(r, s->at));
		if (e->state == 'R') enter(s, p->tid, e->of.prio, s->share + e->of.due / 100.0, e->front);
	}
	if (!was.people) {
		take_seats(s);
		return;
	}
	for (int i = 0; i < s->people; i++) {
		const struct runq_thread *old = person(&was, s->person[i].tid);
		if (old) s->person[i].seat = old->seat;
	}
	for (int i = 0; i < s->people; i++) if (s->person[i].seat < 0) s->person[i].seat = free_seat(s);
}

/* The next line happens. */
static void happen(struct runq_state *s, const struct runq_second *r)
{
	const struct ftrace_step *e = &r->line[s->at];
	const int c = e->cpu, leads = r->leads[s->at];
	struct runq_thread *p;
	if (is(e, SCHED_STATE)) {
		everybody(s, r);
		return;
	}
	if (e->kind >= FTRACE_EVENT + SCHED_WAKEUP && e->kind < FTRACE_EVENT + SCHED_STATE) {
		s->eevdf = e->eevdf;
		if (s->eevdf) s->share = share_of(r, e);
	}
	switch (e->kind - FTRACE_EVENT) {
	case IRQ_HANDLER_ENTRY:
		dark(s, c);
		s->core[c].irq     = 1;
		s->core[c].kind    = (int)e->a[0];
		s->core[c].stopped = s->core[c].tid;
		s->came[e->a[0]]++;
		for (int i = 0; i < RUNQ_CORES; i++) {
			if (!(s->core[c].callers >> i & 1) || s->core[i].box != s->core[c].kind) continue;
			s->core[c].callers ^= 1 << i;
			s->core[c].called  |= 1 << i;
		}
		break;
	case IRQ_HANDLER_EXIT:
		if (s->core[c].irq) s->core[c].irq = 2;
		break;
	case SCHED_WAKEUP:
	case SCHED_WAKEUP_NEW:
	case SCHED_CHANGE_PRI:
		if (!(p = add_person(s, (int)e->from, e->of.mode == FTRACE_KERNEL))) break;
		if (p->seat < 0) p->seat = free_seat(s);
		if (e->irq && s->core[c].irq) p->woken = (unsigned char)(c + 1);
		says(p, &e->of, 0);
		enter(s, p->tid, e->of.prio, s->share + e->of.due / 100.0, 0);
		break;
	case SCHED_SWITCH:
		s->core[c].tid = 0;
		p = e->tid ? add_person(s, (int)e->tid, e->of.mode == FTRACE_KERNEL) : NULL;
		if (p) says(p, &e->of, 0);
		if (p && e->state == 'R') {
			enter(s, p->tid, e->of.prio, s->share + e->of.due / 100.0, e->front);
		} else if (p && e->state == 'X') {
			s->people--;
			memmove(p, p + 1, (size_t)(&s->person[s->people] - p) * sizeof *p);
		} else if (p && p->seat < 0) {
			p->seat = free_seat(s);
		}
		if (!e->from) break;
		if ((p = add_person(s, (int)e->from, e->next.mode == FTRACE_KERNEL))) says(p, &e->next, 1);
		leave(s, (int)e->from);
		takes_core(s, c, (int)e->from, &e->next, ms_of(r, s->at));
		break;
	case IPI_SEND_CPU:
		s->core[c].box = (int)e->a[1];
		s->core[e->a[0]].callers |= 1 << c;
		break;
	case SYS_ENTER:
	case SYS_EXIT:
		if ((p = person(s, (int)e->tid))) p->calls = (unsigned char)is(e, SYS_ENTER);
		break;
	}
	if (s->core[c].irq == 2 && !leads) dark(s, c);
	/* With EEVDF the deadlines of those that wait come nearer while others have a core, and they climb: not while
	 * an interrupt is seen, but when that is over. */
	int seen = !s->eevdf;
	for (int i = 0; i < RUNQ_CORES; i++) seen |= s->core[i].irq;
	for (int i = 0; i < s->waits && !seen; i++)
		s->wait[i].lane = lane_for(s, s->wait[i].priority, s->wait[i].till);
	s->at++;
}

void runq_free(struct runq_second *r)
{
	if (!r) return;
	free((void *)(uintptr_t)r->head);
	free(r->leads);
	free(r->at);
	free(r);
}

struct runq_second *runq_read(void *answer, size_t n)
{
	const size_t each = sizeof(struct ftrace_step);
	const struct ftrace_raw *h = answer;
	struct runq_second *r = calloc(1, sizeof *r);
	struct runq_state *s = calloc(1, sizeof *s);
	unsigned char next[RUNQ_CORES] = { 0 };	/* does the next line of this core come of an interrupt that came before? */
	if (!answer || !r || !s) {
		free(answer);
		goto no;
	}
	r->head = h;
	r->line = (const struct ftrace_step *)(h + 1);
	if (n < sizeof *h || (n - sizeof *h) % each || (n - sizeof *h) / each != h->steps || !h->hz || h->to < h->from) goto no;
	r->lasts = (double)(h->to - h->from) * 1000 / (double)h->hz;
	r->lines = (int)h->steps;
	if (!r->lines || !is(&r->line[0], SCHED_STATE)) goto no;
	/* When more happened than there was room for, the last line is the end of it.  Else the first ones are gone. */
	if (h->written > h->steps && h->to != r->line[r->lines - 1].ts) goto no;
	r->leads = calloc((size_t)r->lines, 1);
	r->at    = calloc((size_t)r->lines / KEPT + 1, sizeof *r->at);
	if (!r->leads || !r->at) goto no;
	for (int i = r->lines - 1; i >= 0; i--) {
		const struct ftrace_step *e = &r->line[i];
		if (!known(e)) goto no;
		r->leads[i] = next[e->cpu];
		next[e->cpu] = e->irq && !is(e, IRQ_HANDLER_ENTRY);
		if (is(e, SCHED_STATE)) memset(next, 0, sizeof next);
	}
	while (s->at < r->lines) {
		happen(s, r);
		if (!r->kept) r->first = s->at;
		if (!r->kept || s->at >= r->kept * KEPT) r->at[r->kept++] = *s;
	}
	r->steps = r->lines - r->first;
	r->eevdf = s->eevdf;
	free(s);
	return r;
no:
	free(s);
	runq_free(r);
	return NULL;
}

const char *runq_name(const struct runq_second *r, int tid)
{
	const struct ftrace_name *name = &r->head->name[(unsigned)tid % FTRACE_NAMES];
	return name->tid == (uint32_t)tid + 1 && memchr(name->name, 0, sizeof name->name) ? name->name : NULL;
}

int runq_times(const struct runq_second *r, struct runq_time to[RUNQ_THREADS])
{
	struct { int tid; double since; } on[RUNQ_CORES] = { { 0 } };
	int n = 0, kept = 0;
	for (int i = 0; i <= r->lines; i++) {
		const struct ftrace_step *e = i < r->lines ? &r->line[i] : NULL;	/* NULL: the end */
		const int anew = e && is(e, SCHED_STATE) && (!i || !is(e - 1, SCHED_STATE));
		const double ms = e ? ms_of(r, i) : r->lasts;
		for (int c = 0; c < RUNQ_CORES; c++) {		/* whose time here is over? */
			const int tid = on[c].tid;
			int k = 0;
			if (!tid || (e && !anew && !(is(e, SCHED_SWITCH) && e->cpu == c))) continue;
			on[c].tid = 0;
			while (k < n && to[k].tid < tid) k++;
			if (k == n || to[k].tid != tid) {
				if (n == RUNQ_THREADS) continue;
				memmove(&to[k + 1], &to[k], (size_t)(n++ - k) * sizeof *to);
				to[k] = (struct runq_time){ .tid = tid };
			}
			to[k].ms += ms - on[c].since;
		}
		if (!e || !(is(e, SCHED_SWITCH) || (is(e, SCHED_STATE) && e->state == 'O'))) continue;
		if ((is(e, SCHED_SWITCH) ? e->next : e->of).mode == FTRACE_KERNEL) continue;
		on[e->cpu].tid   = (int)e->from;	/* 0: the core rests */
		on[e->cpu].since = ms;
	}
	for (int k = 0; k < n; k++)
		if (to[k].ms >= r->lasts / 200) to[kept++] = to[k];
	return kept;
}

/* ---- from one moment to the next -------------------------------------- */

static const struct pace *pace_of(const struct runq *f)
{
	return f->hit ? &pace_hit : f->is.waits ? &pace_busy : &pace_calm;
}

static struct runq_ball *ball_of(struct runq *f, int tid)
{
	for (int i = 0; i < RUNQ_BALLS; i++)
		if (f->ball[i].tid == tid) return &f->ball[i];
	return NULL;
}

static float size_at(const struct runq_place *p)
{
	return p->kind == RUNQ_RUNS ? 1 : SMALL;
}
static int hidden(const struct runq_place *p)
{
	return p->kind == RUNQ_CROWD || (p->kind == RUNQ_ASLEEP && p->where < 0);
}

/* It is there. */
static void arrive(struct runq_ball *b)
{
	b->x     = b->place.x;
	b->y     = b->place.y;
	b->kind  = b->becomes;
	b->size  = size_at(&b->place);
	b->shown = 1;
	b->moves = 0;
	b->trail = 0;
	if (hidden(&b->place)) b->tid = 0;	/* out of sight */
}

/* Send it on its way in `late` ms.  Returns when it will be there, from now on. */
static double send(struct runq *f, struct runq_ball *b, const struct runq_place *go, double late, int lane)
{
	const int waited = b->place.kind == RUNQ_WAITS || b->place.kind == RUNQ_CROWD;
	const int slide  = waited && (b->place.where == go->where || f->is.eevdf)
	                && (go->kind == RUNQ_WAITS || go->kind == RUNQ_CROWD);
	way(&b->way, b, go, lane, slide);
	const float l = length(&b->way);
	b->takes  = (slide ? 420 : fmin(1500, fmax(500, l * 1.75))) * pace_of(f)->moves;
	b->start  = f->now + late;
	b->size0  = b->size;
	b->shown0 = b->shown;
	b->place  = *go;
	b->moves  = 1;
	b->done   = 0;
	b->trail  = 0;
	b->bright = !slide && l > 60 ? 0.75f : 0;	/* a short way leaves no trail */
	return late + b->takes;
}

/* The lights of this moment.  One comes on with the line that says so, and goes out at the end of the moment after
 * which kappara has nothing more to do with it.  Without a line `e` they are on already. */
static void lights(struct runq *f, const struct ftrace_step *e, double lasts)
{
	for (int i = 0; i < RUNQ_CORES; i++) {
		const int on = f->is.core[i].irq;
		int calls = 0;
		for (int k = 0; k < RUNQ_CORES; k++) calls |= (f->is.core[k].callers | f->is.core[k].called) >> i & 1;
		if (on && f->light[i].till != HUGE_VAL) {
			f->light[i].came  = e ? f->now : -HUGE_VAL;
			f->light[i].hands = on == 1 ? HUGE_VAL : f->now;
			f->light[i].till  = HUGE_VAL;
			f->core[i].source = f->is.core[i].kind;
		}
		if (on != 1 && f->light[i].hands == HUGE_VAL) f->light[i].hands = f->now + 90;
		if (!on && f->light[i].till == HUGE_VAL) f->light[i].till = f->now + lasts;
		if (calls && f->light[i].hangs != HUGE_VAL) {
			f->light[i].calls = e ? f->now : -HUGE_VAL;
			f->light[i].hangs = HUGE_VAL;
			f->core[i].box    = f->is.core[i].box;
		}
		if (!calls && f->light[i].hangs == HUGE_VAL) f->light[i].hangs = f->now + lasts;
	}
}

/* So long is this line seen in any case. */
static double at_least(const struct ftrace_step *e)
{
	if (!e) return 0;
	return is(e, IRQ_HANDLER_ENTRY) ? A_HIT : is(e, IPI_SEND_CPU) ? A_CALL
	     : is(e, SYS_ENTER) || is(e, SYS_EXIT) ? A_COLOUR : AN_END;
}

struct thread { int tid, rank; enum runq_kind kind; struct runq_place go; };

/* Everybody goes to where he is in this moment.  First those who leave a core, then those who take one, then the
 * queues close up, and at last those who come from sleep.  In a replay it is the line `e` that has happened, at `at`,
 * and the next one came `ms` later.  `by`: through this lane somebody comes to this core; -1, or NULL: from his own.
 * Returns how long it lasts here. */
static double show(struct runq *f, const struct ftrace_step *e, double at, double ms, const int *by)
{
	struct thread all[RUNQ_CORES + RUNQ_THREADS + RUNQ_BALLS];
	struct runq_state *s = &f->is;
	int n = 0, of[RUNQ_LANES] = { 0 }, nth[RUNQ_LANES] = { 0 }, running = 0;
	double longest = 0, late = 0, there = 0;
	f->hit = e && e->irq;
	const struct pace *pace = pace_of(f);
	for (int i = 0; i < RUNQ_SOURCES && f->second; i++) f->source[i].came = s->came[i];
	for (int i = 0; i < RUNQ_BALLS; i++) {
		struct runq_ball *b = &f->ball[i];
		const struct runq_thread *p = b->tid ? person(s, b->tid) : NULL;
		if (p && p->woken) b->woken = p->woken;
		else if (b->woken && f->light[b->woken - 1].till <= f->now) b->woken = 0;
		if (!b->tid || b->moves) continue;
		b->x    = b->place.x;		/* a handler has pushed one aside: it goes from its place */
		b->size = size_at(&b->place);
	}
	for (int i = 0; i < RUNQ_CORES; i++)
		if (s->core[i].tid) {
			running++;
			all[n++] = (struct thread){ s->core[i].tid, 0, RUNQ_PROGRAM,
			                            { RUNQ_RUNS, i, 0, runq_core_x(i), CORE_Y } };
		}
	for (int i = 0; i < s->waits; i++) of[s->wait[i].lane]++;
	for (int i = 0; i < s->waits; i++) {
		const int lane = s->wait[i].lane;
		all[n++] = (struct thread){ s->wait[i].tid, 0, RUNQ_PROGRAM, place_in(lane, nth[lane]++, of[lane]) };
	}
	for (int i = 0; i < n; i++) {
		const struct runq_thread *p = person(s, all[i].tid);
		if (p) all[i].kind = kind_of(p);
	}
	const int wanted = n;			/* the others sleep, or are no more */
	for (int i = 0; i < RUNQ_BALLS; i++) {
		const struct runq_ball *b = &f->ball[i];
		int k = 0;
		if (!b->tid) continue;
		while (k < wanted && all[k].tid != b->tid) k++;
		if (k < wanted) continue;
		const struct runq_thread *p = person(s, b->tid);
		all[n++] = (struct thread){ b->tid, 0, p && f->second ? kind_of(p) : b->kind, seat(p ? p->seat : -1) };
	}
	for (int i = 0; i < n; i++) {
		const struct runq_ball *b = ball_of(f, all[i].tid);
		all[i].rank = !b ? 1000 + all[i].go.nth : b->place.kind == RUNQ_RUNS ? 0
		            : all[i].go.kind == RUNQ_RUNS ? 10 + b->place.nth : 900;
		for (int k = i; k && (all[k - 1].rank > all[k].rank
		                  || (all[k - 1].rank == all[k].rank && all[k - 1].tid > all[k].tid)); k--) {
			const struct thread x = all[k];
			all[k]     = all[k - 1];
			all[k - 1] = x;
		}
	}
	for (int i = 0; i < n; i++) {
		const struct runq_place *go = &all[i].go;
		struct runq_ball *b = ball_of(f, all[i].tid);
		const int known_here = b != NULL;
		int moves = 1;
		if (b) {
			const struct runq_place *from = &b->place;
			moves = from->kind != go->kind || from->where != go->where;
			b->becomes = all[i].kind;
			if (!moves && (go->kind == RUNQ_RUNS || fabsf(from->x - go->x) < 0.5f)) {
				b->place = *go;
				b->kind  = b->becomes;
				continue;
			}
		} else {
			if (hidden(go) || !(b = ball_of(f, 0))) continue;
			/* It comes from sleep, or it waited already where nobody saw it. */
			const struct runq_thread *p = person(s, all[i].tid);
			*b = (struct runq_ball){ .tid = all[i].tid, .kind = all[i].kind, .becomes = all[i].kind,
			                         .size = SMALL * 0.7f, .place = seat(p ? p->seat : -1), .woken = p ? p->woken : 0 };
			for (int k = 0; k < f->had; k++)
				if (f->waited[k].tid == all[i].tid)
					b->place = place_in(f->waited[k].lane, RUNQ_THREADS, RUNQ_THREADS);
			b->x = b->place.x;
			b->y = b->place.y;
		}
		const double takes = send(f, b, go, moves ? late : 160, by && go->kind == RUNQ_RUNS ? by[go->where] : -1);
		longest = fmax(longest, takes);
		if (go->kind == RUNQ_RUNS) there = fmax(there, takes);
		if (moves) late += known_here ? 110 : 140;
	}
	double lasts = longest;
	if (f->second) {
		lasts = fmax(at_least(e), longest > 0 ? longest + 120 : 0);
		/* Whoever came to a core stays long enough for his name to be read. */
		if (there > 0) lasts = fmax(lasts, there + pace->stays);
		if (running || s->waits) lasts = fmax(lasts, fmin(MOST, ms * pace->slower));
		lights(f, e, lasts);
	}

	for (int i = 0; i < RUNQ_CORES; i++) {
		const int tid = s->core[i].tid, before = f->box[i].tid;
		const struct runq_ball *b = tid ? ball_of(f, tid) : NULL, *old = before ? ball_of(f, before) : NULL;
		f->box[i].before = before;
		f->box[i].last   = f->core[i].used;
		f->box[i].tid    = tid;
		f->box[i].leaves = old && before != tid && old->moves ? old->start : f->now;
		f->box[i].comes  = b && before != tid && b->moves ? b->start + b->takes * 0.9 : f->now;
		f->box[i].ends   = f->now + lasts;
		f->box[i].from   = (float)(s->core[i].used + at - s->core[i].since);
		f->box[i].to     = f->box[i].from + (float)ms;
	}
	for (int i = 0; i < RUNQ_LANES; i++) {
		f->lane[i].waits = of[i];
		f->lane[i].more  = of[i] > 10 ? of[i] - 8 : 0;
	}
	f->running = running;
	f->waiting = s->waits;
	f->asleep  = s->people > running + s->waits ? s->people - running - s->waits : 0;
	f->unseen  = f->asleep;
	for (int i = 0; i < RUNQ_BALLS; i++)
		f->unseen -= f->ball[i].tid && f->ball[i].place.kind == RUNQ_ASLEEP && f->ball[i].place.where >= 0;
	if (f->unseen < 0) f->unseen = 0;
	memcpy(f->waited, s->wait, (size_t)s->waits * sizeof s->wait[0]);
	f->had = s->waits;
	return lasts;
}

/* All that show() has begun, in less time if it needs more than `room`. */
static double hurry(struct runq *f, double lasts, double room)
{
	const double k = lasts > room ? room / lasts : 1;
	for (int i = 0; i < RUNQ_BALLS; i++) {
		struct runq_ball *b = &f->ball[i];
		if (!b->tid || !b->moves) continue;
		b->start  = f->now + (b->start - f->now) * k;
		b->takes *= k;
	}
	for (int i = 0; i < RUNQ_CORES; i++) {
		f->box[i].leaves = f->now + (f->box[i].leaves - f->now) * k;
		f->box[i].comes  = f->now + (f->box[i].comes - f->now) * k;
	}
	return lasts * k;
}

/* Whoever is on the way is there. */
static void settle(struct runq *f)
{
	for (int i = 0; i < RUNQ_BALLS; i++)
		if (f->ball[i].tid && f->ball[i].moves) arrive(&f->ball[i]);
}

/* A light comes and goes softly. */
static float glow(double now, double comes, double goes)
{
	return (float)fmin(1, fmax(0, fmin((now - comes) / 70, (goes - now) / 90)));
}

/* What is to be seen now, `ms` after the time before. */
static void draw(struct runq *f, double ms)
{
	for (int i = 0; i < RUNQ_CORES; i++) {
		f->core[i].lit     = glow(f->now, f->light[i].came, f->light[i].till);
		f->core[i].handles = fminf(f->core[i].lit, glow(f->now, f->light[i].came, f->light[i].hands));
		f->core[i].calls   = glow(f->now, f->light[i].calls, f->light[i].hangs);
	}
	for (int i = 0; i < RUNQ_BALLS; i++) {
		struct runq_ball *b = &f->ball[i];
		int stopped = -1;		/* by an interrupt of this core */
		if (!b->tid) continue;
		for (int k = 0; k < RUNQ_CORES; k++)
			if (f->core[k].handles > 0 && f->is.core[k].stopped == b->tid && b->place.kind == RUNQ_RUNS
			 && b->place.where == k) stopped = k;
		const float aside = stopped < 0 ? 0 : f->core[stopped].handles;
		b->ring  = b->woken ? f->core[b->woken - 1].lit : 0;
		b->light = b->moves || b->place.kind != RUNQ_ASLEEP ? 1 - 0.75f * aside
		                                                    : fmaxf(0, b->light - (float)ms / 1000);
		if (b->light <= 0 && b->kind == RUNQ_CALL) b->kind = b->becomes = RUNQ_PROGRAM;	/* it sleeps */
		/* On its core it is small and dim beside the handler, until that goes. */
		if (!b->moves && b->place.kind == RUNQ_RUNS) {
			b->x    = b->place.x - 19.5f * aside;
			b->size = b->size0 = 1 - 0.38f * aside;
		}
		if (!b->moves || f->now < b->start) continue;
		const float p = (float)fmin(1, (f->now - b->start) / b->takes);
		const float q = p < 0.5f ? 2 * p * p : 1 - 2 * (1 - p) * (1 - p);
		const int hides = hidden(&b->place);
		b->kind = b->becomes;
		along(&b->way, q * length(&b->way), &b->x, &b->y);
		b->size  = b->size0 + (size_at(&b->place) - b->size0) * q;
		b->shown = hides ? 1 - fmaxf(0, (p - 0.85f) / 0.15f) : fminf(1, fmaxf(b->shown0, p * 5));
		b->done  = q;
		b->trail = b->bright * (1 - p);
		if (p >= 1) arrive(b);
	}
	for (int i = 0; i < RUNQ_CORES; i++) {
		const int there = f->now >= f->box[i].comes, gone = f->now >= f->box[i].leaves;
		const double all = f->box[i].ends - f->box[i].comes;
		const double p = all > 0 ? fmin(1, (f->now - f->box[i].comes) / all) : 1;
		const double used = f->box[i].from + (f->box[i].to - f->box[i].from) * p;
		f->core[i].tid  = there && f->box[i].tid ? f->box[i].tid : gone ? 0 : f->box[i].before;
		const struct runq_ball *b = f->core[i].tid ? ball_of(f, f->core[i].tid) : NULL;
		if (b) f->core[i].kind = b->kind;
		const double turn = f->is.eevdf ? PIECE : 50;
		f->core[i].used = there && f->box[i].tid ? (float)(fmod(used, turn + 0.01) / turn) : gone ? 0 : f->box[i].last;
		f->core[i].idle = !f->box[i].tid && gone ? fminf(1, f->core[i].idle + (float)ms / 300) : 0;
	}
	for (int i = 0; i < RUNQ_LANES; i++)
		f->lane[i].light = fminf(1, fmaxf(0, f->lane[i].light + (f->lane[i].waits ? 1 : -1) * (float)ms / 300));
}

/* ---- now ------------------------------------------------------------- */

static int waited(struct runq *f, int tid)
{
	const struct runq_ball *b = ball_of(f, tid);
	return b && (b->place.kind == RUNQ_WAITS || b->place.kind == RUNQ_CROWD);
}

/* Who sleeps has a ball at his place, and those that are no more have none. */
static void lay_down(struct runq *f)
{
	struct runq_state *s = &f->is;
	for (int i = 0; i < s->people; i++) {
		const struct runq_thread *p = &s->person[i];
		struct runq_ball *b = ball_of(f, p->tid);
		if (b && b->place.kind == RUNQ_ASLEEP) b->place = seat(p->seat), arrive(b);
		else if (!b && p->seat >= 0 && (b = ball_of(f, 0))) {
			*b = (struct runq_ball){ .tid = p->tid, .becomes = kind_of(p), .place = seat(p->seat) };
			arrive(b);
		}
	}
	for (int i = 0; i < RUNQ_BALLS; i++)
		if (f->ball[i].tid && !person(s, f->ball[i].tid)) f->ball[i].tid = 0;
}

void runq_now(struct runq *f, const struct runq_record *r, const struct runq_thread *all, int n)
{
	struct runq_state *s = &f->is;
	const int opened = !s->people;
	int by[RUNQ_CORES] = { -1, -1, -1, -1 };
	settle(f);
	f->second = NULL;
	memset(s, 0, sizeof *s);
	memset(f->light, 0, sizeof f->light);
	s->eevdf = r->eevdf;
	for (int i = 0; i < n; i++) add_person(s, all[i].tid, all[i].kernel);
	for (int i = 0; i < r->steps; i++) add_person(s, r->step[i].tid, r->step[i].kind == RUNQ_KERNEL);
	take_seats(s);
	lay_down(f);
	for (int i = 0; i < RUNQ_BALLS; i++) f->ball[i].woken = 0;
	for (int i = 0; i < RUNQ_SOURCES; i++) f->source[i].came = f->source[i].last;
	for (int i = 0; i < r->steps; i++) {
		const struct runq_step *t = &r->step[i];
		struct runq_thread *p = person(s, t->tid);
		if (p) p->calls = t->kind == RUNQ_CALL;
		if (has_account(s, t->priority)) s->share = t->share;
		if (!t->runs) {
			enter(s, t->tid, t->priority, t->share + t->due, 0);
			continue;
		}
		/* That queue it came from.  With EEVDF one that waited comes from where it is. */
		if (!r->eevdf || !waited(f, t->tid)) by[t->core] = lane_for(s, t->priority, t->share + t->due);
		s->core[t->core].tid  = t->tid;
		s->core[t->core].used = used_of(r->eevdf, t->priority, t->used, t->owed, t->due);
	}
	f->ends = f->now + hurry(f, show(f, NULL, 0, 0, by), A_LOOK * PACE);
	if (opened) {				/* everybody has been there before */
		f->now = f->ends;
		settle(f);
	}
	draw(f, opened ? 1000 : 0);
}

void runq_came(struct runq *f, int source, const char *name, double times)
{
	if (source < 0 || source >= RUNQ_SOURCES) return;
	snprintf(f->source[source].name, sizeof f->source[source].name, "%s", name);
	f->source[source].last = times < 0 ? -1 : (int)(times + 0.5);
	if (!f->second) f->source[source].came = f->source[source].last;
}

/* ---- the replay ------------------------------------------------------ */

static double ms_after(const struct runq_second *r, int line)	/* until the one after it, or the end */
{
	return fmax(0, (line + 1 < r->lines ? ms_of(r, line + 1) : r->lasts) - ms_of(r, line));
}

/* From the last state that was kept, or from where it is now if that is nearer. */
void runq_goto(struct runq *f, int step)
{
	const struct runq_second *r = f->second;
	if (!r) return;
	const int line = r->first + (step < 0 ? 0 : step > r->steps ? r->steps : step);
	int i = line / KEPT < r->kept ? line / KEPT : r->kept - 1;
	while (i && r->at[i].at > line) i--;
	if (f->is.at > line || f->is.at < r->at[i].at) f->is = r->at[i];
	while (f->is.at < line) happen(&f->is, r);
	memset(f->ball, 0, sizeof f->ball);
	memset(f->light, 0, sizeof f->light);
	memset(f->box, 0, sizeof f->box);
	f->had = 0;
	lay_down(f);
	show(f, NULL, ms_of(r, f->is.at - 1), 0, NULL);
	settle(f);
	for (int k = 0; k < RUNQ_CORES; k++) f->box[k].leaves = f->box[k].comes = f->box[k].ends = f->now;
	f->until = f->now + A_HIT;		/* and then it goes on */
	draw(f, 1000);
}

int runq_at(const struct runq *f) { return f->second ? f->is.at - f->second->first : 0; }

void runq_part(struct runq *f, int from, int to)
{
	if (!f->second) return;
	const int most = f->second->steps;
	f->to   = to < 1 ? 1 : to > most ? most : to;
	f->from = from < 0 ? 0 : from >= f->to ? f->to - 1 : from;
	if (runq_at(f) < f->from || runq_at(f) >= f->to) runq_goto(f, f->from);
}

void runq_play(struct runq *f, const struct runq_second *r, int from, int to)
{
	if (r->steps < 1) return;
	settle(f);
	f->second = r;
	f->is     = r->at[0];
	if (f->speed <= 0) f->speed = 1;
	runq_part(f, from, to);
	runq_goto(f, f->from);
}

int runq_over(const struct runq *f) { return f->second && runq_at(f) >= f->to && f->now >= f->until; }

double runq_speed(double part) { return 0.25 * pow(1000, part); }

void runq_go(struct runq *f, double ms)
{
	if (!f->second) {
		ms *= PACE;
	} else {
		ms = fmin(ms, 50) * REPLAY * f->speed;	/* after a pause a replay goes on where it was */
		if (f->now + ms >= f->until && runq_at(f) < f->to) {
			/* The next line.  However fast it goes, each of them has at least one picture of its own, with
			 * its balls on their way. */
			const int line = f->is.at;
			settle(f);
			f->now = f->until;
			happen(&f->is, f->second);
			const double lasts = show(f, &f->second->line[line], ms_of(f->second, line),
			                          ms_after(f->second, f->is.at - 1), NULL);
			f->until = f->now + lasts;
			ms = fmin(ms, lasts / 2);
		}
	}
	f->now += ms;
	draw(f, ms);
}

double runq_left(const struct runq *f)
{
	return !f->second && f->ends > f->now ? (f->ends - f->now) / 1000 / PACE : 0;
}

int runq_rests(const struct runq *f)
{
	if (f->second || f->now < f->ends) return 0;
	for (int i = 0; i < RUNQ_BALLS; i++) {
		const struct runq_ball *b = &f->ball[i];
		if (b->tid && (b->moves || (b->place.kind == RUNQ_ASLEEP && b->light > 0))) return 0;
	}
	for (int i = 0; i < RUNQ_LANES; i++)
		if (f->lane[i].light < 1 ? f->lane[i].waits || f->lane[i].light > 0 : !f->lane[i].waits) return 0;
	for (int i = 0; i < RUNQ_CORES; i++)
		if (!f->box[i].tid && f->core[i].idle < 1) return 0;
	return 1;
}

/* Nobody is there.  Only the names of those that interrupt stay. */
void runq_clear(struct runq *f)
{
	char name[RUNQ_SOURCES][sizeof f->source[0].name];
	for (int i = 0; i < RUNQ_SOURCES; i++) memcpy(name[i], f->source[i].name, sizeof name[i]);
	memset(f, 0, sizeof *f);
	for (int i = 0; i < RUNQ_SOURCES; i++) runq_came(f, i, name[i], -1);
}
