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
#define REPLAY		(PACE / 1.5)	/* the same in a replay, which somebody wants to follow */
/* A moment of a replay lasts so many times as long as in kappara, but until its balls have arrived and
 * have stayed on their cores for a while, and never longer than MOST ms.  While threads wait for a
 * core there is more to see, and all of it is quicker.  What an interrupt does has more time. */
static const struct pace { double slower, stays, moves; } pace_calm = { 95, 800, 1 },
                                                          pace_busy = { 24, 250, 0.55 },
                                                          pace_hit  = { 24, 400, 0.8 };
#define A_HIT		700.0		/* ms: first the interrupt is seen, then the balls go, */
#define GOES_OUT	250.0		/* and its light goes out so long after the last one has arrived */
#define MOST		2500.0
#define LONGEST		39.0		/* seconds that a replay may take */
#define A_LOOK		850.0		/* ms: the balls have arrived before the next look at kappara */

/* ---- what kappara says ----------------------------------------------- */

/* An interrupt has no priority, and at the end of its line is who it was and what came of it. */
static int read_intr(struct runq_record *r, const char *line)
{
	struct runq_intr i = { .step = r->steps, .from = -1 };
	double us, took;
	char then[8] = "";
	if (sscanf(line, "%lf intr %d - %d %lf %8s %d %7[a-z]", &us, &i.tid, &i.core, &took, i.who, &i.queued, then) < 6)
		return 0;
	if (i.core < 0 || i.core >= RUNQ_CORES || r->intrs == RUNQ_STEPS) return 1;
	i.ms       = us / 1000;
	i.took     = took / 1000;
	i.switched = !strcmp(then, "switch");
	const char *from = strstr(line, "  from ");	/* one core called another */
	if (from) i.from = atoi(from + 7);
	if (i.from >= RUNQ_CORES || i.from == i.core) i.from = -1;
	r->intr[r->intrs++] = i;
	return 1;
}

/* The clock writes a step for the thread that it has stopped, when that is in a system call now and was not, or
 * the other way round.  It stays on its core. */
static int only_looks(const struct runq_intr *is, const struct runq_step *s)
{
	return s->what == RUNQ_RUN && s->tid == is->tid;
}

/* Which interrupt has made this step (ADR-0052)?  A thread that one put into a queue has its name at the end of its
 * line.  Only the first core's do that, for no other core runs the kernel.  `last` is the interrupt that came last
 * to each core; -1: the core has gone on since. */
static int made_by(const struct runq_record *r, const struct runq_step *s, const char *name, int last[RUNQ_CORES])
{
	const int i = last[s->what == RUNQ_QUEUE ? 0 : s->core];
	if (i < 0) return -1;
	const struct runq_intr *is = &r->intr[i];
	if (s->what == RUNQ_QUEUE) return strcmp(is->who, name) ? -1 : i;
	if (only_looks(is, s)) return i;
	last[s->core] = -1;
	return s->what == RUNQ_RUN && is->switched ? i : -1;
}

/* How many steps right behind an interrupt came of it: all that it made, or 0. */
static int made_of(const struct runq_record *r, int i)
{
	const struct runq_intr *is = &r->intr[i];
	int n = 0, looks = 0;
	while (is->step + n < r->steps && r->step[is->step + n].by == i) {
		looks += only_looks(is, &r->step[is->step + n]);
		n++;
	}
	return n > looks && n - looks == is->queued + is->switched ? n : 0;
}

/* The lines behind the names of the columns, until an empty one or the end.  Returns 0 if there are
 * no such names. */
static int read_steps(struct runq_record *r, const char *at)
{
	static const char *const what[] = { "queue", "run", "sleep", "end" };
	static const char *const mode[] = { "user", "call", "kernel" };
	int last[RUNQ_CORES];
	for (int i = 0; i < RUNQ_CORES; i++) last[i] = -1;
	r->steps = r->eevdf = r->intrs = 0;
	if (!(at = strstr(at, "US  STEP "))) return 0;
	const char *owed = strstr(at, " OWED");	/* a column that only EEVDF has */
	at = strchr(at, '\n');
	r->eevdf = owed && at && owed < at;
	for (; at && at[1] && at[1] != '\n' && r->steps < RUNQ_STEPS; at = strchr(at + 1, '\n')) {
		char line[128], name[8], core[8], where[8], by[9] = "";
		double us;
		struct runq_step s = { 0 };
		snprintf(line, sizeof line, "%.*s", (int)strcspn(at + 1, "\n"), at + 1);
		const int intrs = r->intrs;
		if (read_intr(r, line)) {
			if (r->intrs > intrs) last[r->intr[intrs].core] = intrs;
			continue;
		}
		if (r->eevdf ? sscanf(line, "%lf %7s %d %d %7s %d %7s %lf %lf %lf %8s", &us, name, &s.tid, &s.priority,
		                      core, &s.used, where, &s.owed, &s.due, &s.share, by) < 10
		             : sscanf(line, "%lf %7s %d %d %7s %d %7s %8s", &us, name, &s.tid, &s.priority, core,
		                      &s.used, where, by) < 7) break;
		for (int i = 0; i < 4; i++) {
			if (!strcmp(name, what[i])) s.what = (enum runq_what)i;
			if (i < 3 && !strcmp(where, mode[i])) s.kind = (enum runq_kind)i;
		}
		s.fresh = !strcmp(where, "new");
		s.ms   = us / 1000;
		s.core = atoi(core);
		if (s.core < 0 || s.core >= RUNQ_CORES || s.tid <= 0) break;
		s.by = made_by(r, &s, by, last);
		r->step[r->steps++] = s;
	}
	for (int i = 0; i < r->intrs; i++) r->intr[i].made = made_of(r, i);
	/* The kernel knows only later that a new thread is one of its own. */
	for (int i = 0; i < r->steps; i++)
		for (int k = i + 1; r->step[i].fresh && k < r->steps; k++)
			if (r->step[k].tid == r->step[i].tid) {
				if (r->step[k].kind == RUNQ_KERNEL) r->step[i].kind = RUNQ_KERNEL;
				break;
			}
	return 1;
}

int runq_read(struct runq_record *r, const char *text)
{
	const char *at = strstr(text, "\nrecord, begun ");
	r->steps = 0;
	if (!at || sscanf(at, "\nrecord, begun %lf ms ago, with %d", &r->age, &r->threads) != 2) return 0;
	if (!read_steps(r, at) || !r->steps) return 0;
	r->lasts = r->step[r->steps - 1].ms;
	if (r->intrs) r->lasts = fmax(r->lasts, r->intr[r->intrs - 1].ms);
	r->full  = r->steps + r->intrs == RUNQ_STEPS;
	if (!r->full && r->lasts < r->age) r->lasts = r->age;
	return 1;
}

int runq_read_now(struct runq_record *r, const char *text)
{
	r->age = r->lasts = r->threads = r->full = 0;
	return read_steps(r, text);
}

int runq_times(const struct runq_record *r, struct runq_time to[RUNQ_THREADS])
{
	struct { int tid; double since; } on[RUNQ_CORES] = { { 0 } };
	int n = 0, kept = 0;
	for (int i = 0; i <= r->steps; i++) {
		const struct runq_step *s = i < r->steps ? &r->step[i] : NULL;	/* NULL: the end */
		for (int c = 0; c < RUNQ_CORES; c++) {
			const int here = s && s->what == RUNQ_RUN && s->core == c, same = s && s->tid == on[c].tid;
			if (!on[c].tid || (s && here == same)) continue;
			const int tid = on[c].tid;
			int k = 0;
			on[c].tid = 0;
			while (k < n && to[k].tid < tid) k++;
			if (k == n || to[k].tid != tid) {
				if (n == RUNQ_THREADS) continue;
				memmove(&to[k + 1], &to[k], (size_t)(n++ - k) * sizeof *to);
				to[k] = (struct runq_time){ .tid = tid };
			}
			to[k].ms += (s ? s->ms : r->lasts) - on[c].since;
		}
		if (!s || s->what != RUNQ_RUN || s->kind == RUNQ_KERNEL || on[s->core].tid) continue;
		on[s->core].tid   = s->tid;
		on[s->core].since = s->ms;
	}
	for (int k = 0; k < n; k++)
		if (to[k].ms >= r->lasts / 200) to[kept++] = to[k];
	return kept;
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
static int has_account(const struct runq *f, int priority) { return f->record.eevdf && priority <= 30; }

/* The lane of one that waits. */
static int lane_for(const struct runq *f, const struct runq_wait *w)
{
	if (!has_account(f, w->priority)) return lane_of(w->priority);
	const double lane = 1 + (w->till - f->share) / STEP;
	return lane < 1.5 ? 1 : lane > RUNQ_LANES - 1.5 ? RUNQ_LANES - 1 : (int)(lane + 0.5);
}

/* The record goes on to this step.  With EEVDF the deadlines of those that wait come nearer while others
 * have a core, and they climb: not while an interrupt is seen, but in the next moment. */
static void go_on(struct runq *f, const struct runq_step *s)
{
	for (int i = 0; i < RUNQ_CORES; i++) f->on[i].used += s->ms - f->at;
	f->at = s->ms;
	if (!has_account(f, s->priority)) return;
	f->share = s->share;
	for (int i = 0; i < f->waits && f->hit < 0; i++) f->wait[i].lane = lane_for(f, &f->wait[i]);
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

static struct runq_thread *person(struct runq *f, int tid)
{
	for (int i = 0; i < f->people; i++)
		if (f->person[i].tid == tid) return &f->person[i];
	return NULL;
}
static struct runq_place seat_of(struct runq *f, int tid)
{
	const struct runq_thread *p = person(f, tid);
	return seat(p && !p->gone ? p->seat : -1);
}

/* From one place to the next: always on the tracks, never through the air.  `lane` is the queue that the
 * thread went into last, and `core` the core that it had been on before that; -1: none.  `climbs`: it
 * waited all the time and still does, and moves up. */
static void way(struct runq_path *p, const struct runq_ball *b, const struct runq_place *go, int core, int lane,
                int climbs)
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
	} else if (waited && (core >= 0 || go->kind == RUNQ_ASLEEP)) {
		const float x = runq_core_x(core < 0 ? 0 : core);	/* a program goes to sleep from there */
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

/* ---- from the steps to the moments ----------------------------------- */

/* Where a thread was since the moment before, and what it is now.  Each step tells of one thread, so
 * there are never more visits than steps. */
static struct runq_visit *visit(struct runq *f, int tid, enum runq_kind kind)
{
	int i = 0;
	while (i < f->visits && f->visit[i].tid != tid) i++;
	if (i == f->visits)
		f->visit[f->visits++] = (struct runq_visit){ .tid = tid, .core = -1, .lane = -1, .before = -1 };
	f->visit[i].kind = kind;
	return &f->visit[i];
}
static const struct runq_visit *visited(const struct runq *f, int tid)
{
	static const struct runq_visit nowhere = { .core = -1, .lane = -1, .before = -1 };
	for (int i = 0; i < f->visits; i++)
		if (f->visit[i].tid == tid) return &f->visit[i];
	return &nowhere;
}

static void leave(struct runq *f, int tid)
{
	for (int i = 0; i < f->waits; i++)
		if (f->wait[i].tid == tid) {
			f->waits--;
			memmove(&f->wait[i], &f->wait[i + 1], (size_t)(f->waits - i) * sizeof f->wait[0]);
			return;
		}
}

/* To the end of the queue of its priority.  EEVDF has one queue, in the order of the deadlines. */
static void enter(struct runq *f, const struct runq_step *s)
{
	int i = 0;
	struct runq_visit *v = visit(f, s->tid, s->kind);
	struct runq_wait  w;
	memset(&w, 0, sizeof w);		/* they are compared as bytes */
	w.tid      = s->tid;
	w.priority = s->priority;
	w.kind     = s->kind;
	w.till     = s->share + s->due;
	w.lane     = lane_for(f, &w);
	v->lane    = w.lane;
	v->before  = v->core;
	leave(f, s->tid);
	if (f->waits == RUNQ_THREADS) return;
	while (i < f->waits && (f->wait[i].priority > w.priority || (f->wait[i].priority == w.priority
	       && (!f->record.eevdf || f->wait[i].till <= w.till + 0.006)))) i++;
	memmove(&f->wait[i + 1], &f->wait[i], (size_t)(f->waits - i) * sizeof f->wait[0]);
	f->wait[i] = w;
	f->waits++;
}

/* So much of its turn it has used, in ms. */
static double used_of(const struct runq *f, const struct runq_step *s)
{
	return has_account(f, s->priority) ? fmin(PIECE, fmax(0, PIECE - s->due - s->owed)) : s->used;
}

/* Who was on a core when another one took it goes back into a queue a few steps later, if it does not sleep: the
 * place of that step, or -1. */
static int goes_back(const struct runq_record *r, int tid, int from)
{
	for (int i = from; tid && i < from + 12 && i < r->steps; i++)
		if (r->step[i].what == RUNQ_QUEUE && r->step[i].tid == tid) return i;
	return -1;
}

static void step(struct runq *f)
{
	struct runq_step *s = &f->record.step[f->next++];
	if (!s->tid) return;			/* done already, see below */
	go_on(f, s);
	if (s->what == RUNQ_RUN) {
		const int before = f->on[s->core].tid;
		visit(f, s->tid, s->kind)->core = s->core;
		f->on[s->core].kind = s->kind;
		if (before == s->tid) return;	/* it stays: a system call began, or ended */
		leave(f, s->tid);
		f->on[s->core].tid   = s->tid;
		f->on[s->core].used  = used_of(f, s);
		f->on[s->core].since = s->ms;
		/* For the replay that is one step. */
		const int back = goes_back(&f->record, before, f->next);
		if (back < 0) return;
		enter(f, &f->record.step[back]);
		f->record.step[back].tid = 0;
		return;
	}
	for (int i = 0; i < RUNQ_CORES; i++)
		if (f->on[i].tid == s->tid) f->on[i].tid = 0;
	leave(f, s->tid);
	visit(f, s->tid, s->kind);
	f->threads += s->fresh - (s->what == RUNQ_END);
	if (s->what == RUNQ_END) {
		struct runq_thread *p = person(f, s->tid);
		if (p) p->gone = 1;
	}
	if (s->what == RUNQ_QUEUE) enter(f, s);
}

static int as_before(const struct runq *f)
{
	if (f->first || f->had != f->waits) return 0;
	if (memcmp(f->wait, f->waited, (size_t)f->waits * sizeof f->wait[0])) return 0;
	for (int i = 0; i < RUNQ_CORES; i++)
		if (f->on[i].tid != f->was_on[i].tid
		 || (f->on[i].tid && (f->on[i].since != f->was_on[i].since || f->on[i].kind != f->was_on[i].kind)))
			return 0;
	return 1;
}

static int chosen(const struct runq *f, int step) { return f->nth[step] < f->many || f->keep[step]; }

/* The interrupt whose steps come next, when it is to be seen; -1: there is none.  It is one of those that are seen
 * in any case, or it has made a moment that is shown. */
static int seen_next(const struct runq *f)
{
	const struct runq_record *r = &f->record;
	const int i = f->next < r->steps ? r->step[f->next].by : -1;
	if (i < 0 || !f->hits || r->intr[i].step != f->next || !r->intr[i].made) return -1;
	const int end = f->next + r->intr[i].made;
	if (f->want[i] + f->hits > 2) return i;
	if (f->hits < 2) return -1;
	for (int k = f->next; k < end; k++) if (chosen(f, k)) return i;
	/* What lasts is mostly the step after these, with which the thread that has lost its core comes into a queue. */
	const int back = r->intr[i].switched ? goes_back(r, r->intr[i].tid, end) : -1;
	return back >= 0 && chosen(f, back) ? i : -1;
}

/* On to the next moment that is to be shown and in which something is different.  It begins at *from.
 * An interrupt that is seen has one moment for the threads that it woke, and one for its core when that goes to
 * another thread.  Before them comes one with all that was before, so that nothing else moves then.
 * 0: the record is over. */
static int moment(struct runq *f, double *from)
{
	const struct runq_record *r = &f->record;
	const int was = f->hit;
	*from = f->next ? r->step[f->next - 1].ms : 0;
	if (was >= 0 && f->next < r->intr[was].step + r->intr[was].made) {
		*from = r->step[f->next].ms;
		step(f);
		return 1;
	}
	f->hit = -1;
	while (f->next < r->steps) {
		const int i = seen_next(f);
		if (i >= 0 && (f->upto < i || !as_before(f))) {
			f->upto = i;
			return 1;
		}
		if (i >= 0) {
			f->hit    = i;
			f->upto   = i + 1;
			f->visits = 0;		/* whoever had a core for a moment before it has nothing to do with it */
			for (int n = r->intr[i].made - (r->intr[i].queued && r->intr[i].switched); n; n--) {
				*from = r->step[f->next].ms;
				step(f);
			}
			return 1;
		}
		*from = r->step[f->next].ms;
		step(f);
		if ((f->next < r->steps && !chosen(f, f->next - 1)) || as_before(f)) continue;
		while (f->upto < r->intrs && r->intr[f->upto].step < f->next) f->upto++;
		return 1;
	}
	*from = r->lasts;
	return was >= 0;			/* its light goes out, and the boxes count what came after it */
}

static int source_of(const struct runq *f, const char *who)
{
	int i = 0;
	while (i < RUNQ_SOURCES && strcmp(f->source[i].name, who)) i++;
	return i;
}

/* Has this interrupt put the thread into a queue? */
static int woke(const struct runq_record *r, const struct runq_intr *is, int tid)
{
	for (int i = is->step; i < is->step + is->made; i++)
		if (r->step[i].what == RUNQ_QUEUE && r->step[i].tid == tid) return 1;
	return 0;
}

/* The boxes count the interrupts up to this moment, so a number goes up by one when its interrupt is seen, and at the
 * end all that kappara wrote down. */
static void count(struct runq *f)
{
	const struct runq_record *r = &f->record;
	const int n = f->moment == f->moments ? r->intrs : f->upto;
	for (int i = 0; i < RUNQ_SOURCES; i++) f->source[i].came = 0;
	for (int i = 0; i < n; i++) {
		const int from = source_of(f, r->intr[i].who);
		if (from < RUNQ_SOURCES) f->source[from].came++;
	}
}

/* It is on the screen now. */
static void remember(struct runq *f)
{
	memcpy(f->waited, f->wait, sizeof f->wait);
	memcpy(f->was_on, f->on, sizeof f->on);
	f->had    = f->waits;
	f->first  = 0;
	f->visits = 0;
}

/* ---- from one moment to the next -------------------------------------- */

static const struct pace *pace_of(const struct runq *f)
{
	return f->hit >= 0 ? &pace_hit : f->waits ? &pace_busy : &pace_calm;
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
static double send(struct runq *f, struct runq_ball *b, const struct runq_place *go, double late,
                   int core, int lane)
{
	const int waited = b->place.kind == RUNQ_WAITS || b->place.kind == RUNQ_CROWD;
	const int slide  = waited && core < 0 && (b->place.where == go->where || f->record.eevdf)
	                && (go->kind == RUNQ_WAITS || go->kind == RUNQ_CROWD);
	way(&b->way, b, go, core, lane, slide);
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

/* When the thread that is on this core now leaves it, but no later than `until`. */
static double leaves(const struct runq *f, int core, double until)
{
	const struct runq_record *r = &f->record;
	for (int i = f->next; i < r->steps && r->step[i].ms < until; i++) {
		const struct runq_step *s = &r->step[i];
		const int here = s->what == RUNQ_RUN && s->core == core, same = s->tid == f->on[core].tid;
		if (here != same) return s->ms;
	}
	return until;
}

struct thread { int tid, rank; enum runq_kind kind; struct runq_place go; };

/* Everybody goes to where he is in this moment.  First those who leave a core, then those who take
 * one, then the queues close up, and at last those who come from sleep.  In the record the moment is
 * from `from` to `until`; it has no length when it is now.  When an interrupt is seen, its light comes first.
 * Returns how long it lasts here. */
static double show(struct runq *f, double from, double until)
{
	struct thread all[RUNQ_CORES + RUNQ_THREADS + RUNQ_BALLS];
	const struct pace *pace = pace_of(f);
	int n = 0, of[RUNQ_LANES] = { 0 }, nth[RUNQ_LANES] = { 0 }, running = 0;
	const struct runq_intr *is = f->hit < 0 ? NULL : &f->record.intr[f->hit];
	const int more = is && f->next < is->step + is->made;	/* its core goes to another thread, but not yet; */
	const int goes = is && is->switched && !more;		/* now it does, */
	const int on   = goes && is->queued;			/* and the light is on since those came that it woke */
	const double hold = !is ? 0 : on ? 100 : A_HIT;
	double longest = 0, late = hold, there = 0;
	if (f->moments) count(f);
	if (is && !on) f->came = f->now;
	for (int i = 0; i < RUNQ_BALLS; i++) {		/* a handler has pushed one aside: it goes from its place */
		struct runq_ball *b = &f->ball[i];
		if (!b->tid || b->moves) continue;
		b->x    = b->place.x;
		b->size = size_at(&b->place);
	}
	for (int i = 0; i < RUNQ_CORES; i++)
		if (f->on[i].tid) {
			running++;
			all[n++] = (struct thread){ f->on[i].tid, 0, f->on[i].kind,
			                            { RUNQ_RUNS, i, 0, runq_core_x(i), CORE_Y } };
		}
	for (int i = 0; i < f->waits; i++) of[f->wait[i].lane]++;
	for (int i = 0; i < f->waits; i++) {
		const int lane = f->wait[i].lane;
		all[n++] = (struct thread){ f->wait[i].tid, 0, f->wait[i].kind, place_in(lane, nth[lane]++, of[lane]) };
	}
	const int wanted = n;			/* the others sleep */
	for (int i = 0; i < RUNQ_BALLS; i++) {
		const struct runq_ball *b = &f->ball[i];
		int k = 0;
		if (!b->tid) continue;
		while (k < wanted && all[k].tid != b->tid) k++;
		if (k < wanted) continue;
		const struct runq_visit *v = visited(f, b->tid);
		all[n++] = (struct thread){ b->tid, 0, v->tid ? v->kind : b->kind, seat_of(f, b->tid) };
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
		const struct runq_visit *v = visited(f, all[i].tid);
		const int runs = go->kind == RUNQ_RUNS;
		int core = runs ? v->before : v->core;
		const int known = b != NULL;
		int moves = 1;
		if (b) {
			const struct runq_place *at = &b->place;
			moves = at->kind != go->kind || at->where != go->where || (!runs && core >= 0 && go->kind != RUNQ_ASLEEP);
			if (runs && v->lane == at->where) core = -1;	/* round to the same queue: too long a way */
			b->becomes = all[i].kind;
			/* It ran for a moment that is too short to be shown: it only lights up. */
			if (core >= 0 && !moves) b->light = 1;
			if (!moves && (go->kind == RUNQ_RUNS || fabsf(at->x - go->x) < 0.5f)) {
				b->place = *go;
				b->kind  = b->becomes;
				continue;
			}
		} else {
			if (hidden(go) || !(b = ball_of(f, 0))) continue;
			/* It comes from sleep, or it waited already where nobody saw it. */
			*b = (struct runq_ball){ .tid = all[i].tid, .kind = all[i].kind, .becomes = all[i].kind,
			                         .size = SMALL * 0.7f, .place = seat_of(f, all[i].tid) };
			for (int k = 0; k < f->had; k++)
				if (f->waited[k].tid == all[i].tid)
					b->place = place_in(f->waited[k].lane, RUNQ_THREADS, RUNQ_THREADS);
			b->x = b->place.x;
			b->y = b->place.y;
		}
		const double takes = send(f, b, go, moves ? late : fmax(160, hold), core, v->lane);
		longest = fmax(longest, takes);
		if (go->kind == RUNQ_RUNS) there = fmax(there, takes);
		if (moves) late += known ? 110 : 140;
	}
	double lasts = longest;
	if (f->moments) {
		/* Whoever came to a core stays long enough for his name to be read. */
		lasts = fmax(longest + 120, there + pace->stays);
		if (running || f->waits) lasts = fmax(lasts, fmin(MOST, (until - from) * pace->slower));
	}
	if (is) {
		const double over = fmax(A_HIT, longest + GOES_OUT);
		f->till  = more ? HUGE_VAL : f->now + over;
		f->hands = goes ? f->now + hold : f->till;
		if (!more) lasts = fmax(lasts, over + 50);	/* before the next moment begins it is dark */
	}

	for (int i = 0; i < RUNQ_CORES; i++) {
		const int tid = f->on[i].tid, before = f->box[i].tid;
		const struct runq_ball *b = tid ? ball_of(f, tid) : NULL, *old = before ? ball_of(f, before) : NULL;
		f->box[i].before = before;
		f->box[i].last   = f->core[i].used;
		f->box[i].tid    = tid;
		f->box[i].leaves = old && before != tid && old->moves ? old->start : f->now;
		f->box[i].comes  = b && before != tid && b->moves ? b->start + b->takes * 0.9 : f->now;
		f->box[i].ends   = f->now + lasts;
		f->box[i].from   = (float)f->on[i].used;
		f->box[i].to     = (float)(f->on[i].used + leaves(f, i, until) - from);
	}
	for (int i = 0; i < RUNQ_LANES; i++) {
		f->lane[i].waits = of[i];
		f->lane[i].more  = of[i] > 10 ? of[i] - 8 : 0;
	}
	f->running = running;
	f->waiting = f->waits;
	f->asleep  = f->threads > running + f->waits ? f->threads - running - f->waits : 0;
	f->unseen  = f->asleep;
	for (int i = 0; i < RUNQ_BALLS; i++)
		f->unseen -= f->ball[i].tid && f->ball[i].place.kind == RUNQ_ASLEEP && f->ball[i].place.where >= 0;
	if (f->unseen < 0) f->unseen = 0;
	remember(f);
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

/* What is to be seen now, `ms` after the time before. */
static void draw(struct runq *f, double ms)
{
	/* The light of an interrupt and its handler come and go softly. */
	const struct runq_intr *is = f->hit < 0 ? NULL : &f->record.intr[f->hit];
	const float lit     = !is ? 0 : (float)fmin(1, fmax(0, fmin((f->now - f->came) / 70, (f->till - f->now) / 90)));
	const float handles = !is ? 0 : (float)fmin(lit, fmax(0, (f->hands - f->now) / 90));
	for (int i = 0; i < RUNQ_CORES; i++) {
		const int here = is && is->core == i;
		if (here || (is && is->from == i)) f->core[i].source = source_of(f, is->who);
		f->core[i].lit     = here ? lit : 0;
		f->core[i].handles = here ? handles : 0;
		f->core[i].calls   = is && is->from == i ? lit : 0;
	}
	for (int i = 0; i < RUNQ_BALLS; i++) {
		struct runq_ball *b = &f->ball[i];
		if (!b->tid) continue;
		const int stopped = is && is->tid == b->tid;
		const float aside = stopped ? handles : 0;
		b->ring  = is && woke(&f->record, is, b->tid) ? lit : 0;
		b->light = b->moves || b->place.kind != RUNQ_ASLEEP ? 1 - 0.75f * aside
		                                                    : fmaxf(0, b->light - (float)ms / 1000);
		if (b->light <= 0 && b->kind == RUNQ_CALL) b->kind = b->becomes = RUNQ_PROGRAM;	/* it sleeps */
		/* On its core it is small and dim beside the handler, until that goes. */
		if (stopped && (b->moves ? f->now < b->start : b->place.kind == RUNQ_RUNS)) {
			b->x    = runq_core_x(is->core) - 19.5f * aside;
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
		const double turn = f->record.eevdf ? PIECE : 50;
		f->core[i].used = there && f->box[i].tid ? (float)(fmod(used, turn + 0.01) / turn) : gone ? 0 : f->box[i].last;
		f->core[i].idle = !f->box[i].tid && gone ? fminf(1, f->core[i].idle + (float)ms / 300) : 0;
	}
	for (int i = 0; i < RUNQ_LANES; i++)
		f->lane[i].light = fminf(1, fmaxf(0, f->lane[i].light + (f->lane[i].waits ? 1 : -1) * (float)ms / 300));
}

/* ---- now ------------------------------------------------------------- */

/* In the order of the numbers: that of ps is another one after some hundred threads. */
static void add_person(struct runq *f, int tid, int kernel)
{
	if (person(f, tid) || f->people == RUNQ_THREADS) return;
	int k = f->people++;
	for (; k && f->person[k - 1].tid > tid; k--) f->person[k] = f->person[k - 1];
	f->person[k] = (struct runq_thread){ .tid = tid, .kernel = kernel };
}

/* Who is there, and where each sleeps: always at the same place, in the order of the numbers.  With
 * more threads than places the last place says how many have none.  A record began with `first`
 * threads, and some came or went since ps was read; for now, and so without one, that is -1. */
static void take_seats(struct runq *f, const struct runq_thread *all, int n, int first)
{
	const struct runq_record *r = &f->record;
	int were = 0;
	f->people = 0;
	for (int i = 0; i < n; i++) add_person(f, all[i].tid, all[i].kernel);
	for (int i = 0; i < r->steps; i++) add_person(f, r->step[i].tid, r->step[i].kind == RUNQ_KERNEL);
	for (int i = 0; i < f->people && first >= 0; i++) {
		struct runq_thread *p = &f->person[i];
		p->gone = -1;			/* not in the record */
		for (int k = 0; k < r->steps && p->gone < 0; k++)
			if (r->step[k].tid == p->tid) p->gone = r->step[k].fresh;
		were += p->gone != 1;
	}
	for (int i = f->people - 1; i >= 0 && first >= 0 && were > first; i--) {	/* the youngest came later */
		if (f->person[i].gone != -1) continue;
		were--;
		f->people--;
		memmove(&f->person[i], &f->person[i + 1], (size_t)(f->people - i) * sizeof f->person[0]);
	}
	for (int i = 0; i < f->people; i++) {
		struct runq_thread *p = &f->person[i];
		p->seat = f->people <= RUNQ_SEATS || i < RUNQ_SEATS - 1 ? i : -1;
		struct runq_ball *b = ball_of(f, p->tid);
		if (b && p->gone == 1) b->tid = 0;	/* it is not there yet when the record begins */
		else if (b && b->place.kind == RUNQ_ASLEEP) b->place = seat(p->seat), arrive(b);
		else if (!b && p->gone != 1 && p->seat >= 0 && (b = ball_of(f, 0))) {
			*b = (struct runq_ball){ .tid = p->tid, .becomes = p->kernel ? RUNQ_KERNEL : RUNQ_PROGRAM,
			                         .place = seat(p->seat) };
			arrive(b);
		}
		p->gone = 0;
	}
	for (int i = 0; i < RUNQ_BALLS; i++)	/* and those that are no more are not */
		if (f->ball[i].tid && !person(f, f->ball[i].tid)) f->ball[i].tid = 0;
}

static void begin(struct runq *f, const struct runq_record *r)
{
	settle(f);
	f->record = *r;
	f->next = f->waits = f->visits = f->moment = f->moments = f->hits = f->upto = 0;
	f->at = f->share = 0;
	f->first = 1;
	f->hit   = -1;
	f->times = 0;
	memset(f->on, 0, sizeof f->on);
	f->until = f->began = f->ends = f->came = f->hands = f->till = f->now;
}

static int waited(struct runq *f, int tid)
{
	const struct runq_ball *b = ball_of(f, tid);
	return b && (b->place.kind == RUNQ_WAITS || b->place.kind == RUNQ_CROWD);
}

void runq_now(struct runq *f, const struct runq_record *r, const struct runq_thread *all, int n)
{
	const int opened = !f->people;
	begin(f, r);
	take_seats(f, all, n, -1);
	f->threads = f->people;
	for (int i = 0; i < RUNQ_SOURCES; i++) f->source[i].came = f->source[i].last;
	for (int i = 0; i < r->steps; i++) {
		const struct runq_step *s = &r->step[i];
		go_on(f, s);
		if (s->what == RUNQ_QUEUE) enter(f, s);
		if (s->what != RUNQ_RUN) continue;
		/* That queue it came from.  With EEVDF one that waited comes from where it is. */
		const struct runq_wait came = { .priority = s->priority, .till = s->share + s->due };
		struct runq_visit *v = visit(f, s->tid, s->kind);
		if (!r->eevdf || !waited(f, s->tid)) v->lane = lane_for(f, &came);
		f->on[s->core].tid  = s->tid;
		f->on[s->core].kind = s->kind;
		f->on[s->core].used = used_of(f, s);
		f->on[s->core].since = 0;
	}
	f->ends = f->until = f->now + hurry(f, show(f, 0, 0), A_LOOK * PACE);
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
	if (!f->moments) f->source[source].came = f->source[source].last;
}

/* ---- the replay ------------------------------------------------------ */

/* The next moment.  It lasts until the one after it begins.  Returns how long that is here; 0: there
 * is no more. */
static double next(struct runq *f)
{
	double from;
	if (f->moment == f->moments || !moment(f, &from)) return 0;
	f->moment++;
	return show(f, from, f->begins[f->moment]);
}

/* So long is it how this step has made it. */
static double stays(const struct runq_record *r, int i)
{
	return (i + 1 < r->steps ? r->step[i + 1].ms : r->lasts) - r->step[i].ms;
}

/* For each person the step after which he has a core for the longest time, and for each queue the one
 * after which somebody waits in it for the longest. */
static void find_best(struct runq *f, struct runq *g)
{
	const struct runq_record *r = &f->record;
	double longest[RUNQ_LANES] = { 0 };
	for (int i = 0; i < f->people; i++) {
		double best = 0;
		f->runs[i] = -1;
		for (int k = 0; k < r->steps; k++) {
			const struct runq_step *s = &r->step[k];
			int e = k + 1;
			if (s->tid != f->person[i].tid || s->what != RUNQ_RUN) continue;
			while (e < r->steps && r->step[e].tid != s->tid
			       && !(r->step[e].what == RUNQ_RUN && r->step[e].core == s->core)) e++;
			const double has = (e < r->steps ? r->step[e].ms : r->lasts) - s->ms;
			if (has > best) best = has, f->runs[i] = (short)k;
		}
	}
	memset(f->fills, -1, sizeof f->fills);
	*g = *f;
	while (g->next < r->steps) {
		step(g);
		const double lasts = stays(r, g->next - 1);
		for (int i = 0; i < g->waits; i++) {
			const int lane = g->wait[i].lane;
			if (lasts > longest[lane]) longest[lane] = lasts, f->fills[lane] = (short)(g->next - 1);
		}
	}
}

/* Does this interrupt show something that those do not which are seen already: a thread that it woke, or that it woke
 * nobody and only took the core from its thread? */
static int shows_more(const struct runq *f, int i)
{
	const struct runq_record *r = &f->record;
	const struct runq_intr *is = &r->intr[i];
	for (int k = is->step; k < is->step + is->made; k++) {
		int seen = 0;
		if (is->queued && r->step[k].what != RUNQ_QUEUE) continue;
		for (int j = 0; j < r->intrs && !seen; j++)
			seen = f->want[j] && !strcmp(r->intr[j].who, is->who)
			    && (is->queued ? woke(r, &r->intr[j], r->step[k].tid) : !r->intr[j].queued);
		if (!seen) return 1;
	}
	return 0;
}

/* Which interrupts are seen in any case (ADR-0052)?  From each box so many that every thread is there that they woke.
 * First come those with which the core goes to another thread, for then there is more to see.  One of a kind that has
 * no box is never seen. */
static void find_hits(struct runq *f)
{
	struct runq_record *r = &f->record;
	memset(f->want, 0, sizeof f->want);
	for (int i = 0; i < r->intrs; i++) if (source_of(f, r->intr[i].who) == RUNQ_SOURCES) r->intr[i].made = 0;
	for (int switched = 1; switched >= 0; switched--)
		for (int i = 0; i < r->intrs; i++)
			if (r->intr[i].made && r->intr[i].switched == switched && shows_more(f, i)) f->want[i] = 1;
	/* When there is time for one from each box only, it is one that woke somebody, if there is such a one. */
	for (int k = 0; k < RUNQ_SOURCES; k++) {
		int best = -1;
		for (int i = 0; i < r->intrs; i++)
			if (f->want[i] && source_of(f, r->intr[i].who) == k
			 && (best < 0 || (r->intr[i].queued && !r->intr[best].queued))) best = i;
		if (best >= 0) f->want[best] = 2;
	}
}

/* There is no time to show every moment.  First come those that last longest.  The clock makes many that
 * last the same but for some µs: however many of those are shown, they are spread evenly over the
 * record.  A moment is what a step has made, until the next step. */
static void put_in_order(struct runq *f)
{
	int at[RUNQ_STEPS], taken = 0;
	for (int size = 12; size >= -20; size--) {	/* of 2048 ms or more, 1024 or more, and so on */
		int m = 0, bits = 0;
		for (int i = 0; i < f->record.steps; i++) {
			const double ms = stays(&f->record, i);
			int e = -20;
			if (ms > 0) frexp(ms, &e);
			if ((e < -20 ? -20 : e > 12 ? 12 : e) == size) at[m++] = i;
		}
		while (1 << bits < m) bits++;
		for (int i = 0; i < 1 << bits; i++) {	/* the first, the one in the middle, those between... */
			int k = 0;
			for (int b = 0; b < bits; b++) k |= (i >> b & 1) << (bits - 1 - b);
			if (k < m) f->nth[at[k]] = (short)taken++;
		}
	}
}

/* With the first `many` moments of that order.  Every thread that ran is seen on a core at least once, and
 * every queue in which somebody waited with somebody in it: if those moments do not show it, there is
 * another one that does. */
static void choose(struct runq *f, struct runq *g, int many)
{
	unsigned char ran[RUNQ_THREADS] = { 0 }, filled[RUNQ_LANES] = { 0 };
	double from;
	f->many = many;
	memset(f->keep, 0, sizeof f->keep);
	if (!f->adds) return;
	*g = *f;
	while (moment(g, &from)) {
		remember(g);
		for (int i = 0; i < RUNQ_CORES; i++) {
			const struct runq_thread *p = g->on[i].tid ? person(g, g->on[i].tid) : NULL;
			if (p) ran[p - g->person] = 1;
		}
		for (int i = 0; i < g->waits; i++) filled[g->wait[i].lane] = 1;
	}
	for (int i = 0; i < f->people; i++)
		if (!ran[i] && f->runs[i] >= 0) f->keep[f->runs[i]] = 1;
	for (int i = 0; i < RUNQ_LANES; i++)
		if (!filled[i] && f->fills[i] >= 0) f->keep[f->fills[i]] = 1;
}

/* Plays the moments that are chosen without a picture.  Returns how long that takes, or something more
 * than `room`. */
static double rehearse(struct runq *f, struct runq *g, int many, double room)
{
	double from, lasts, all = 0;
	choose(f, g, many);
	f->moments = 0;
	*g = *f;
	while (moment(g, &from)) {
		remember(g);
		f->begins[f->moments++] = from;
	}
	f->begins[f->moments] = f->record.lasts;
	*g = *f;
	while (all <= room && (lasts = next(g)) > 0) {
		all    += lasts;
		g->now += lasts;
		settle(g);
	}
	return all;
}

/* The whole record, in LONGEST seconds, with as many of its moments as fit into them.  With very many threads
 * something has to go: first most of the interrupts, then the moments for each thread and queue, then the rest. */
void runq_play(struct runq *f, const struct runq_record *r, const struct runq_thread *all, int n)
{
	static const struct { int hits, adds; } with[] = { { 2, 1 }, { 1, 1 }, { 1, 0 }, { 0, 0 } };
	const double room = LONGEST * 1000 * REPLAY;
	struct runq *g = malloc(sizeof *g);
	int many = 0;
	begin(f, r);
	if (!g) return;
	f->threads = r->threads;
	take_seats(f, all, n, r->threads);
	put_in_order(f);
	find_best(f, g);
	find_hits(f);
	for (int i = 0; i < 4; i++) {
		f->hits = with[i].hits;
		f->adds = with[i].adds;
		if (i == 3 || rehearse(f, g, 0, room) <= room) break;
	}
	for (int most = r->steps; many < most; ) {
		const int half = (many + most + 1) / 2;
		if (rehearse(f, g, half, room) <= room) many = half;
		else most = half - 1;
	}
	const double lasts = rehearse(f, g, many, 1e9);
	f->ends  = f->now + lasts;
	f->times = r->lasts > 0 ? lasts / REPLAY / r->lasts : 0;
	free(g);
}

static double pace(const struct runq *f) { return f->moments ? REPLAY : PACE; }

void runq_go(struct runq *f, double ms)
{
	if (f->moments) ms = fmin(ms, 50);	/* after a pause a replay goes on where it was */
	ms *= pace(f);
	f->now += ms;
	while (f->now >= f->until && f->moment < f->moments) {
		const double lasts = next(f);
		if (lasts <= 0) break;
		f->until += lasts;
	}
	draw(f, ms);
}

double runq_left(const struct runq *f)
{
	return f->ends > f->now ? (f->ends - f->now) / 1000 / pace(f) : 0;
}

double runq_done(const struct runq *f)
{
	return f->ends > f->began ? fmin(1, (f->now - f->began) / (f->ends - f->began)) : 0;
}

int runq_rests(const struct runq *f)
{
	if (f->now < f->ends) return 0;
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
	f->hit = -1;
	for (int i = 0; i < RUNQ_SOURCES; i++) runq_came(f, i, name[i], -1);
}
