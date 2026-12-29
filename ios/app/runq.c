/*
 * ios/app/runq.c -- a replay of the scheduler: which thread is where, moment by moment
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "runq.h"

/* The speed of the replay.  All times below are divided by it. */
#define PACE		1.4
/* A moment lasts 95 times as long as in kappara, and at least until its balls have arrived. */
#define SLOWER		95.0
/* What lasts less than this part of a record is not shown: with 8 busy threads that is half a
 * millisecond.  The threads of the kernel that wake with the clock would fill the replay. */
#define SHORT		(1 / 800.0)
#define LONGEST		60.0		/* seconds of a replay */

/* ---- what kappara wrote down ---------------------------------------- */

int runq_read(struct runq_record *r, const char *text)
{
	static const char *const what[] = { "queue", "run", "sleep", "end" };
	static const char *const mode[] = { "user", "call", "kernel", "new" };
	const char *at = strstr(text, "\nrecord, begun ");
	r->steps = 0;
	if (!at || sscanf(at, "\nrecord, begun %lf ms ago, with %d", &r->age, &r->threads) != 2) return 0;
	r->age /= 1000;
	at = strchr(at + 1, '\n');			/* then come the names of the columns */
	at = at ? strchr(at + 1, '\n') : NULL;
	for (; at && at[1] != '\n' && r->steps < RUNQ_STEPS; at = strchr(at + 1, '\n')) {
		char name[8], core[8], where[8];
		double us;
		struct runq_step s = { 0 };
		if (sscanf(at + 1, "%lf %7s %d %d %7s %d %7s", &us, name, &s.tid, &s.priority, core, &s.used, where) != 7)
			break;
		for (int i = 0; i < 4; i++) {
			if (!strcmp(name, what[i])) s.what = i;
			if (!strcmp(where, mode[i])) s.kind = i;
		}
		s.fresh = s.kind == 3;
		if (s.fresh) s.kind = RUNQ_PROGRAM;
		s.ms   = us / 1000;
		s.core = atoi(core);
		if (s.core < 0 || s.core >= RUNQ_CORES || s.tid <= 0) break;
		r->step[r->steps++] = s;
	}
	/* The kernel knows only later that a new thread is one of its own. */
	for (int i = 0; i < r->steps; i++)
		for (int k = i + 1; r->step[i].fresh && k < r->steps; k++)
			if (r->step[k].tid == r->step[i].tid) {
				if (r->step[k].kind == RUNQ_KERNEL) r->step[i].kind = RUNQ_KERNEL;
				break;
			}
	return r->steps > 0;
}

/* ---- the drawing ----------------------------------------------------- */

enum { UP = 44, DOWN = 350, OUT = 18, IN = 138, HOME = 328 };	/* the tracks; where the sleepers go in */
#define CORE_Y		76.0f
#define SMALL		0.8f		/* a ball in a lane */
static const int priority_of[RUNQ_LANES] = { 60, 30, 25, 20, 15, 10, 5, 0 };

float runq_core_x(int core) { return 84 + 76 * (float)core; }
float runq_lane_y(int lane) { return 195 + 33.2f * (float)lane; }
int   runq_lane_priority(int lane) { return priority_of[lane]; }

/* kappara uses these eight priorities.  Another one would go into the nearest lane. */
static int lane_of(int priority)
{
	int best = 0;
	for (int i = 1; i < RUNQ_LANES; i++)
		if (abs(priority_of[i] - priority) < abs(priority_of[best] - priority)) best = i;
	return best;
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

static const struct runq_place asleep = { .kind = RUNQ_ASLEEP, .x = HOME, .y = RUNQ_ASLEEP_Y };

/* From one place to the next: always on the tracks, never through the air.  `core` is the one that
 * the thread was on in between, `lane` the queue that it went through, both -1 if there was none. */
static void way(struct runq_path *p, const struct runq_ball *b, const struct runq_place *go, int core, int lane)
{
	const struct runq_place *from = &b->place;
	const int waited = from->kind == RUNQ_WAITS || from->kind == RUNQ_CROWD;
	struct corners c = { 0 };
	to(&c, b->x, b->y);
	if (waited && from->where == go->where && core < 0 && (go->kind == RUNQ_WAITS || go->kind == RUNQ_CROWD)) {
		to(&c, go->x, go->y);
		return track(p, &c);
	}
	if (from->kind == RUNQ_RUNS) {
		to(&c, runq_core_x(from->where), OUT);
		to(&c, DOWN, OUT);
	} else if (from->kind == RUNQ_ASLEEP) {
		to(&c, DOWN, RUNQ_ASLEEP_Y);
	}
	if (go->kind == RUNQ_RUNS) {
		const int through = waited ? from->where : lane >= 0 ? lane : lane_of(30);
		if (!waited) to(&c, DOWN, runq_lane_y(through));
		to(&c, UP, runq_lane_y(through));
		to(&c, UP, IN);
		to(&c, runq_core_x(go->where), IN);
		to(&c, runq_core_x(go->where), CORE_Y);
		return track(p, &c);
	}
	if (waited) {
		const float x = runq_core_x(core < 0 ? 0 : core);
		to(&c, UP, runq_lane_y(from->where));
		to(&c, UP, IN);
		to(&c, x, IN);
		to(&c, x, OUT);
		to(&c, DOWN, OUT);
	}
	to(&c, DOWN, go->y);
	to(&c, go->x, go->y);
	track(p, &c);
}

/* ---- from the steps to the moments ----------------------------------- */

/* Where a thread went since the moment before, and what it is now.  Each step tells of one thread, so
 * there are never more visits than steps. */
static struct runq_visit *visit(struct runq *f, int tid, enum runq_kind kind)
{
	int i = 0;
	while (i < f->visits && f->visit[i].tid != tid) i++;
	if (i == f->visits) f->visit[f->visits++] = (struct runq_visit){ .tid = tid, .core = -1, .lane = -1 };
	f->visit[i].kind = kind;
	return &f->visit[i];
}
static const struct runq_visit *visited(const struct runq *f, int tid)
{
	static const struct runq_visit nowhere = { .core = -1, .lane = -1 };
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

/* To the end of the queue of its priority. */
static void enter(struct runq *f, int tid, int priority, enum runq_kind kind)
{
	int i = 0;
	visit(f, tid, kind)->lane = lane_of(priority);
	leave(f, tid);
	if (f->waits == RUNQ_STEPS) return;
	while (i < f->waits && f->wait[i].priority >= priority) i++;
	memmove(&f->wait[i + 1], &f->wait[i], (size_t)(f->waits - i) * sizeof f->wait[0]);
	f->wait[i].tid      = tid;
	f->wait[i].priority = priority;
	f->wait[i].kind     = kind;
	f->waits++;
}

static void step(struct runq *f)
{
	struct runq_step *s = &f->record.step[f->next++];
	if (!s->tid) return;			/* done already, see below */
	if (s->what == RUNQ_RUN) {
		const int before = f->on[s->core].tid;
		visit(f, s->tid, s->kind)->core = s->core;
		f->on[s->core].kind = s->kind;
		if (before == s->tid) return;	/* it stays: a system call began, or ended */
		leave(f, s->tid);
		f->on[s->core].tid   = s->tid;
		f->on[s->core].used  = s->used;
		f->on[s->core].since = s->ms;
		/* Who was there goes back into a queue a few steps later.  For the replay that is one step. */
		for (int i = f->next; before && i < f->next + 12 && i < f->record.steps; i++) {
			struct runq_step *q = &f->record.step[i];
			if (q->what != RUNQ_QUEUE || q->tid != before) continue;
			enter(f, before, q->priority, q->kind);
			q->tid = 0;
			break;
		}
		return;
	}
	for (int i = 0; i < RUNQ_CORES; i++)
		if (f->on[i].tid == s->tid) f->on[i].tid = 0;
	leave(f, s->tid);
	visit(f, s->tid, s->kind);
	f->threads += s->fresh - (s->what == RUNQ_END);
	if (s->what == RUNQ_QUEUE) enter(f, s->tid, s->priority, s->kind);
}

static int as_before(const struct runq *f)
{
	if (f->first || f->had != f->waits || memcmp(f->wait, f->waited, (size_t)f->waits * sizeof f->wait[0])) return 0;
	for (int i = 0; i < RUNQ_CORES; i++)
		if (f->on[i].tid != f->was_on[i].tid
		 || (f->on[i].tid && (f->on[i].since != f->was_on[i].since || f->on[i].kind != f->was_on[i].kind)))
			return 0;
	return 1;
}

/* On to the next moment that lasts and in which something is different.  It begins at *from.
 * 0: the record is over. */
static int moment(struct runq *f, double *from)
{
	const int n = f->record.steps;
	const double shortest = (f->record.step[n - 1].ms - f->record.step[0].ms) * SHORT;
	while (f->next < n) {
		*from = f->record.step[f->next].ms;
		step(f);
		if ((f->next == n || f->record.step[f->next].ms - *from >= shortest) && !as_before(f)) return 1;
	}
	return 0;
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

static struct runq_ball *ball_of(struct runq *f, int tid)
{
	for (int i = 0; i < RUNQ_BALLS; i++)
		if (f->ball[i].tid == tid) return &f->ball[i];
	return NULL;
}

/* It is there. */
static void arrive(struct runq_ball *b)
{
	b->x     = b->place.x;
	b->y     = b->place.y;
	b->kind  = b->becomes;
	b->size  = b->place.kind == RUNQ_RUNS ? 1 : SMALL;
	b->shown = 1;
	b->moves = 0;
	b->trail = 0;
	if (b->place.kind == RUNQ_ASLEEP || b->place.kind == RUNQ_CROWD) b->tid = 0;	/* out of sight */
}

/* Send it on its way in `late` ms.  Returns when it will be there, from now on. */
static double send(struct runq *f, struct runq_ball *b, const struct runq_place *go, double late, int core, int lane)
{
	const int waited = b->place.kind == RUNQ_WAITS || b->place.kind == RUNQ_CROWD;
	const int slide  = waited && go->kind != RUNQ_ASLEEP && go->kind != RUNQ_RUNS && b->place.where == go->where && core < 0;
	way(&b->way, b, go, core, lane);
	const float l = length(&b->way);
	b->takes  = slide ? 420 : fmin(1500, fmax(500, l * 1.75));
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

struct thread { int tid, rank; enum runq_kind kind; struct runq_place go; };

/* Everybody goes to where he is in this moment.  First those who leave a core, then those who take
 * one, then the queues close up, and at last those who come from sleep.  Returns how long the
 * moment lasts in the replay. */
static double show(struct runq *f, double from, double until)
{
	static const struct runq_place nowhere = asleep;
	struct thread *all = calloc(RUNQ_STEPS + RUNQ_CORES + RUNQ_BALLS, sizeof *all);
	int n = 0, of[RUNQ_LANES] = { 0 }, nth[RUNQ_LANES] = { 0 }, busy = 0;
	double longest = 0, late = 0;
	if (!all) return 1000;
	for (int i = 0; i < RUNQ_CORES; i++)
		if (f->on[i].tid) {
			busy++;
			all[n++] = (struct thread){ f->on[i].tid, 0, f->on[i].kind,
			                            { RUNQ_RUNS, i, 0, runq_core_x(i), CORE_Y } };
		}
	for (int i = 0; i < f->waits; i++) of[lane_of(f->wait[i].priority)]++;
	for (int i = 0; i < f->waits; i++) {
		const int lane = lane_of(f->wait[i].priority);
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
		all[n++] = (struct thread){ b->tid, 0, v->tid ? v->kind : b->kind, nowhere };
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
		const int core = go->kind == RUNQ_RUNS ? -1 : v->core, lane = v->lane;
		const int known = b != NULL, hidden = go->kind == RUNQ_ASLEEP || go->kind == RUNQ_CROWD;
		int moves = 1;
		if (b) {
			const struct runq_place *is = &b->place;
			moves = is->kind != go->kind || is->where != go->where || core >= 0;
			b->becomes = all[i].kind;
			if (!moves && (go->kind == RUNQ_RUNS || fabsf(is->x - go->x) < 0.5f)) {
				b->place = *go;
				b->kind  = b->becomes;
				continue;
			}
		} else {
			if (hidden || !(b = ball_of(f, 0))) continue;
			/* It comes from sleep, or it waited already where nobody saw it. */
			*b = (struct runq_ball){ .tid = all[i].tid, .kind = all[i].kind, .becomes = all[i].kind,
			                         .size = SMALL * 0.7f, .place = asleep };
			for (int k = 0; k < f->had; k++)
				if (f->waited[k].tid == all[i].tid)
					b->place = place_in(lane_of(f->waited[k].priority), RUNQ_STEPS, RUNQ_STEPS);
			b->x = b->place.x;
			b->y = b->place.y;
		}
		longest = fmax(longest, send(f, b, go, moves ? late : 160, core, lane));
		if (moves) late += known ? 110 : 140;
	}
	double lasts = fmax(longest + 120, busy || f->waits ? (until - from) * SLOWER : 1200);

	for (int i = 0; i < RUNQ_CORES; i++) {
		const int tid = f->on[i].tid, before = f->box[i].tid;
		const struct runq_ball *b = tid ? ball_of(f, tid) : NULL, *old = before ? ball_of(f, before) : NULL;
		f->box[i].before = before;
		f->box[i].last   = f->core[i].used;
		f->box[i].tid    = tid;
		f->box[i].leaves = old && before != tid && old->moves ? old->start : f->now;
		f->box[i].comes  = b && before != tid && b->moves ? b->start + b->takes * 0.9 : f->now;
		f->box[i].ends   = f->now + lasts;
		f->box[i].from   = (float)(f->on[i].used + from - f->on[i].since);
		f->box[i].to     = (float)(f->on[i].used + until - f->on[i].since);
	}
	for (int i = 0; i < RUNQ_LANES; i++) f->lane[i].more = of[i] > 10 ? of[i] - 8 : 0;
	f->running = busy;
	f->waiting = f->waits;
	f->asleep  = f->threads > busy + f->waits ? f->threads - busy - f->waits : 0;
	remember(f);
	free(all);
	return lasts;
}

/* ---- the replay ------------------------------------------------------ */

static void draw(struct runq *f, double ms)
{
	for (int i = 0; i < RUNQ_BALLS; i++) {
		struct runq_ball *b = &f->ball[i];
		if (!b->tid || !b->moves || f->now < b->start) continue;
		const float p = (float)fmin(1, (f->now - b->start) / b->takes);
		const float q = p < 0.5f ? 2 * p * p : 1 - 2 * (1 - p) * (1 - p);
		const int hides = b->place.kind == RUNQ_ASLEEP || b->place.kind == RUNQ_CROWD;
		b->kind = b->becomes;
		along(&b->way, q * length(&b->way), &b->x, &b->y);
		b->size  = b->size0 + ((b->place.kind == RUNQ_RUNS ? 1 : SMALL) - b->size0) * q;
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
		f->core[i].used = there && f->box[i].tid ? (float)(fmod(used, 50.01) / 50) : gone ? 0 : f->box[i].last;
		f->core[i].idle = !f->box[i].tid && gone ? fminf(1, f->core[i].idle + (float)ms / 300) : 0;
	}
	for (int i = 0; i < RUNQ_LANES; i++) {
		int lit = 0;
		for (int k = 0; k < f->had; k++) lit |= lane_of(f->waited[k].priority) == i;
		f->lane[i].light = fminf(1, fmaxf(0, f->lane[i].light + (lit ? 1 : -1) * (float)ms / 300));
	}
}

/* The next moment.  A moment lasts until the one after it begins.  Returns how long that is in
 * the replay; 0: there is no more. */
static double next(struct runq *f, double *real)
{
	double from;
	const int k = f->moment;
	if (k == f->moments || !moment(f, &from)) return 0;
	*real = f->begins[k + 1] - from;
	f->moment++;
	return show(f, from, f->begins[k + 1]);
}

/* When the moments begin, how long the replay takes, and how much slower than kappara it is.  For
 * that it is played twice without being drawn. */
static void measure(struct runq *f)
{
	struct runq *g = malloc(sizeof *g);
	const double last = f->record.step[f->record.steps - 1].ms;
	double from, lasts, part, real = 0, slow = 0, all = 0;
	f->times = 0;
	f->moment = f->moments = 0;
	if (!g) return;
	*g = *f;
	while (moment(g, &from)) {
		remember(g);
		f->begins[f->moments++] = from;
	}
	f->begins[f->moments] = last + (last - f->record.step[0].ms) * SHORT;
	*g = *f;
	while (all < LONGEST * 1000 * PACE && (lasts = next(g, &part)) > 0) {
		if (g->running || g->waiting) {
			real += part;
			slow += lasts;
		}
		all    += lasts;
		g->now += lasts;
		for (int i = 0; i < RUNQ_BALLS; i++)
			if (g->ball[i].tid && g->ball[i].moves) arrive(&g->ball[i]);
	}
	f->ends = f->now + all;
	if (real > 0) f->times = slow / PACE / real;
	free(g);
}

void runq_start(struct runq *f, const struct runq_record *r)
{
	for (int i = 0; i < RUNQ_BALLS; i++)
		if (f->ball[i].tid && f->ball[i].moves) arrive(&f->ball[i]);
	f->record = *r;
	f->next = f->waits = f->visits = 0;
	f->threads = r->threads;
	f->first = 1;
	memset(f->on, 0, sizeof f->on);
	f->until = f->ends = f->now;
	if (r->steps) measure(f);
}

void runq_go(struct runq *f, double ms)
{
	double real;
	ms = fmin(ms, 50) * PACE;		/* after a pause it goes on where it was */
	f->now += ms;
	if (f->now >= f->until && f->now < f->ends) f->until = f->now + next(f, &real);
	draw(f, ms);
}

double runq_left(const struct runq *f)
{
	return f->ends > f->now ? (f->ends - f->now) / 1000 / PACE : 0;
}

void runq_clear(struct runq *f) { memset(f, 0, sizeof *f); }
