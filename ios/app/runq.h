/*
 * ios/app/runq.h -- a replay of the scheduler: which thread is where, moment by moment
 *
 * /proc/dispq has the steps that kappara's scheduler made in a fraction of a second (ADR-0032).
 * This plays them in slow motion.  A thread is a ball that moves only on tracks: out of its queue
 * and up to a core, and from there back into a queue, or to those that sleep.  SchedulerView.m
 * draws what stands here.
 *
 * Plain C, so that `make check-status` can test it on a PC with a real kappara.
 */
#ifndef KAPPARA_RUNQ_H
#define KAPPARA_RUNQ_H

enum { RUNQ_CORES = 4, RUNQ_LANES = 8, RUNQ_STEPS = 512, RUNQ_BALLS = 192, RUNQ_POINTS = 96 };

/* ---- what kappara wrote down ---------------------------------------- */

/* What a thread does, which its colour says. */
enum runq_kind {
	RUNQ_PROGRAM,			/* its program works */
	RUNQ_CALL,			/* the kernel works for its program: a system call */
	RUNQ_KERNEL,			/* it is one of the kernel's own threads */
};
struct runq_step {
	double ms;			/* since the record began */
	enum { RUNQ_QUEUE, RUNQ_RUN, RUNQ_SLEEP, RUNQ_END } what;
	int    tid, priority, core;
	int    used;			/* ms of its turn */
	enum runq_kind kind;
	int    fresh;			/* it was made just now */
};
struct runq_record {
	double age;			/* it began so many seconds ago, */
	int    threads;			/* with so many threads, those that are idle threads not counted */
	int    steps;
	struct runq_step step[RUNQ_STEPS];
};

/* From the text of /proc/dispq.  0: there is no record in it. */
int runq_read(struct runq_record *r, const char *text);

/* ---- the drawing ----------------------------------------------------- */

/* It is so big.  The box of a core is 64 wide and 84 high, a lane 270 and 32. */
#define RUNQ_WIDE	364.0f
#define RUNQ_HIGH	500.0f
#define RUNQ_CORE_TOP	38.0f
#define RUNQ_LANE_LEFT	62.0f
#define RUNQ_ASLEEP_Y	480.0f		/* the middle of the box for those that sleep */
float runq_core_x(int core);		/* the middle of its box */
float runq_lane_y(int lane);		/* the middle of a lane, */
int   runq_lane_priority(int lane);	/* and what stands before it */

struct runq_path {
	int   points;
	float x[RUNQ_POINTS], y[RUNQ_POINTS];
	float at[RUNQ_POINTS];		/* how long the way is up to this point */
};
int runq_rail(int n, struct runq_path *p);	/* the tracks, one after the other; 0: no more */

/* ---- the replay ------------------------------------------------------ */

struct runq_place {
	enum { RUNQ_ASLEEP, RUNQ_CROWD, RUNQ_WAITS, RUNQ_RUNS } kind;
	int   where;			/* the core, or the lane */
	int   nth;			/* in the lane; 0 is the first */
	float x, y;
};

struct runq_ball {
	int   tid;			/* 0: this one is free */
	enum runq_kind kind;
	float x, y, size, shown;	/* size: 1 on a core.  shown: 0 to 1 */
	int   moves;			/* on its way now, */
	float done, trail;		/* with so much of it behind it, and a trail so strong: 0 to 1 */
	struct runq_path way;

	struct runq_place place;	/* where it is, or goes, */
	enum runq_kind becomes;		/* and what it is from the start of its way on */
	double start, takes;
	float  size0, shown0, bright;
};

struct runq {
	struct runq_ball ball[RUNQ_BALLS];
	struct {
		int   tid;		/* whose name stands in it; 0: nobody's */
		enum runq_kind kind;	/* of that thread */
		float used;		/* how much of its turn it has used, 0 to 1 */
		float idle;		/* how much of the idle thread is to be seen */
	} core[RUNQ_CORES];
	struct {
		float light;		/* 1: somebody waits here */
		int   more;		/* that have no room in the drawing */
	} lane[RUNQ_LANES];
	int    running, waiting, asleep;	/* threads, in this moment */
	double times;			/* real life is so many times faster; 0: there is nothing to see */

	/* The rest is for runq.c. */
	double now, until, ends, begins[RUNQ_STEPS + 1];
	int    moment, moments, next, first, visits, waits, threads;
	struct runq_record record;
	struct { int tid, used; double since; enum runq_kind kind; } on[RUNQ_CORES], was_on[RUNQ_CORES];
	struct { int tid, priority; enum runq_kind kind; } wait[RUNQ_STEPS], waited[RUNQ_STEPS];
	int    had;
	struct runq_visit { int tid, core, lane; enum runq_kind kind; } visit[RUNQ_STEPS];	/* since the moment before */
	struct { int tid, before; double leaves, comes, ends; float from, to, last; } box[RUNQ_CORES];
};

/* A new replay.  The balls go on from where they are. */
void runq_start(struct runq *f, const struct runq_record *r);
/* So many milliseconds went by. */
void runq_go(struct runq *f, double ms);
/* How many seconds it still has. */
double runq_left(const struct runq *f);
void runq_clear(struct runq *f);

#endif
