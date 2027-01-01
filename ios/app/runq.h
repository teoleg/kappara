/*
 * ios/app/runq.h -- the run queues as a drawing: which thread is where, now and in a snapshot
 *
 * /proc/runq says who runs and who waits now.  /proc/dispq has the steps that kappara's scheduler
 * made in a second, a snapshot, and they are played in slow motion (ADR-0032).  A thread is a ball
 * that moves only on tracks: out of its queue and up to a core, and from there back into a queue,
 * or to those that sleep.  When an interrupt is seen, nothing else moves (ADR-0052).  SchedulerView.m
 * draws what stands here.
 *
 * Plain C, so that `make check-status` can test it on a PC with a real kappara.
 */
#ifndef KAPPARA_RUNQ_H
#define KAPPARA_RUNQ_H

enum { RUNQ_CORES = 4, RUNQ_LANES = 8, RUNQ_BALLS = 192, RUNQ_POINTS = 96,
       RUNQ_STEPS   = 2048,		/* a record has no more: DISP_STEPS in kappara */
       RUNQ_THREADS = 256,		/* nor has kappara */
       RUNQ_SEATS   = 30,		/* for those that sleep */
       RUNQ_SOURCES = 5 };		/* boxes for those that interrupt */

/* ---- what kappara says ----------------------------------------------- */

/* What a thread does, which its colour says. */
enum runq_kind {
	RUNQ_PROGRAM,			/* its program works */
	RUNQ_CALL,			/* the kernel works for its program: a system call */
	RUNQ_KERNEL,			/* it is one of the kernel's own threads */
};
enum runq_what { RUNQ_QUEUE, RUNQ_RUN, RUNQ_SLEEP, RUNQ_END };
struct runq_step {
	double ms;			/* since the record began */
	enum runq_what what;
	int    tid, priority, core;
	int    used;			/* ms of its turn */
	enum runq_kind kind;
	int    fresh;			/* it was made just now */
	double owed, due, share;	/* with EEVDF, in ms: what it is owed, how far away its deadline is, and
					 * what each should have got since the record began */
	int    by;			/* the interrupt that put it there, its place in intr[]; -1: none did */
};
/* An interrupt, and what kappara says that came of it (ADR-0047).  It is no step: the thread stays on its
 * core while the handler works there. */
struct runq_intr {
	double ms, took;		/* since the record began, and how long the handler worked */
	int    core, tid;		/* the thread that it interrupted; 0: the core had nothing to do */
	int    queued;			/* so many threads came into a queue because of it, */
	int    switched;		/* and the core went to another thread because of it */
	int    step;			/* so many steps stand before it in the record, */
	int    made;			/* and so many right behind it came of it.  0: nothing did, or another core did
					 * something at the same time, whose step is between them */
	int    from;			/* the core that called this one (ADR-0053); -1: none did, or it is not known */
	char   who[9];
};
struct runq_record {
	double age;			/* it began so many ms ago, */
	double lasts;			/* and had no room after so many, or that look ended it */
	int    full;			/* it had no room: it ended before that look */
	int    threads;			/* so many there were at its beginning, without the idle threads */
	int    eevdf;			/* the scheduler that the programs have: this one, or 0: System V */
	int    steps;
	struct runq_step step[RUNQ_STEPS];
	int    intrs;
	struct runq_intr intr[RUNQ_STEPS];
};

/* From the text of /proc/dispq.  0: there is no record in it. */
int runq_read(struct runq_record *r, const char *text);
/* From the text of /proc/runq: only steps, of one moment.  0: that is not what it is. */
int runq_read_now(struct runq_record *r, const char *text);

/* How long each thread of a program had a core while the record went on.  They are in the order of their
 * numbers; those that had less than half a percent of that time are left out. */
struct runq_time { int tid; double ms; };
int runq_times(const struct runq_record *r, struct runq_time to[RUNQ_THREADS]);

/* ---- the drawing ----------------------------------------------------- */

/* It is so big.  At the top is a row of boxes, 50 wide and 28 high, for those that interrupt.  The box of a
 * core is 64 wide and 84 high, a lane 270 and 27, and the box for those that sleep 270 and 86: three rows
 * of ten seats. */
#define RUNQ_WIDE	364.0f
#define RUNQ_HIGH	544.0f
#define RUNQ_ROW	38.0f		/* of that is the row, and its line to the cores */
#define RUNQ_CORE_TOP	(RUNQ_ROW + 38.0f)
#define RUNQ_LANE_LEFT	62.0f
#define RUNQ_LANE_HIGH	27.0f
#define RUNQ_ASLEEP_Y	(RUNQ_ROW + 462.0f)	/* the middle of that box */
#define RUNQ_ASLEEP_HIGH 86.0f
float runq_core_x(int core);		/* the middle of its box */
float runq_lane_y(int lane);		/* the middle of a lane, */
/* System V has a lane for each priority that kappara uses.  EEVDF has one queue: there the first lane is
 * for the kernel's threads, and the others say how far away the deadline of a thread is, in ms. */
const char *runq_lane_name(int eevdf, int lane);	/* what stands before it */

struct runq_path {
	int   points;
	float x[RUNQ_POINTS], y[RUNQ_POINTS];
	float at[RUNQ_POINTS];		/* how long the way is up to this point */
};
int runq_rail(int n, struct runq_path *p);	/* the tracks, one after the other; 0: no more */
float runq_source_x(int source);	/* the middle of the box of one that interrupts */
int runq_line(int n, struct runq_path *p);	/* the thin lines from these boxes to the cores, as runq_rail(), */
void runq_wire(int source, int core, struct runq_path *p);	/* and the way of one interrupt along them */

/* ---- what moves ------------------------------------------------------ */

struct runq_place {
	enum { RUNQ_ASLEEP, RUNQ_CROWD, RUNQ_WAITS, RUNQ_RUNS } kind;
	int   where;			/* the core, the lane, or the seat of one that sleeps; -1: it has none */
	int   nth;			/* in the lane; 0 is the first */
	float x, y;
};

struct runq_ball {
	int   tid;			/* 0: this one is free */
	enum runq_kind kind;
	float x, y, size, shown;	/* size: 1 on a core.  shown: 0 to 1 */
	float light;			/* 1: awake.  It goes out while a thread sleeps */
	float ring;			/* the interrupt that is seen put it into its queue: so much of a ring, 0 to 1 */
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
		int   source;		/* the box of the interrupt that is seen here, */
		float lit;		/* how much of its light: on the box, on the line and here, */
		float handles;		/* and how much of its handler, which goes when the core gets another thread */
		float calls;		/* this core called that one: so much of a light of its own, and on its line */
	} core[RUNQ_CORES];
	struct {			/* who interrupts, in the order of kappara */
		char  name[9];		/* empty: there is no such one */
		int   came;		/* so often in the last second, or since the snapshot began; -1: not known */
		int   last;		/* so often in the last second, also while a snapshot plays */
	} source[RUNQ_SOURCES];
	struct {
		float light;		/* 1: somebody waits here */
		int   waits;		/* so many do, */
		int   more;		/* and so many of them have no room in the drawing */
	} lane[RUNQ_LANES];
	int    running, waiting, asleep;	/* threads, in this moment */
	int    unseen;			/* of those that sleep: so many have no seat */
	int    moment, moments;		/* of a replay: the one that is on, and how many there are */
	double times;			/* a replay is so many times slower than kappara was */

	/* The rest is for runq.c. */
	double now, until, began, ends, begins[2 * RUNQ_STEPS + 2];
	int    many;			/* so many of the moments are shown, */
	short  nth[RUNQ_STEPS];		/* in this order, */
	unsigned char keep[RUNQ_STEPS];	/* and these besides: */
	int    adds;			/* 1: with a moment for each thread and queue not in them, which is */
	short  runs[RUNQ_THREADS], fills[RUNQ_LANES];	/* after this step; -1: it is never there */
	int    hits;			/* which interrupts are seen.  2: those below, and each that has made a moment that
					 * is shown.  1: one from each box.  0: none */
	unsigned char want[RUNQ_STEPS];	/* of each interrupt.  1: it is seen in any case.  2: and it is the one of its box */
	int    next, first, visits, waits, threads;
	int    hit;			/* the interrupt that is seen in this moment, its place in intr[]; -1: none is */
	int    upto;			/* the boxes have counted so many interrupts */
	double came, hands, till;	/* when its light comes, when its handler goes, and when the light goes out */
	int    people;			/* the threads, in the order of their numbers */
	struct runq_thread {
		int tid, kernel;
		int seat, gone;		/* for runq.c */
	} person[RUNQ_THREADS];
	struct runq_record record;
	double at, share;		/* so far has the record been read, and what each should have got then */
	struct { int tid; double used, since; enum runq_kind kind; } on[RUNQ_CORES], was_on[RUNQ_CORES];
	struct runq_wait {
		int tid, priority, lane;
		enum runq_kind kind;
		double till;		/* with EEVDF: its deadline, on the scale of `share` */
	} wait[RUNQ_THREADS], waited[RUNQ_THREADS];
	int    had;
	struct runq_visit { int tid, core, lane, before; enum runq_kind kind; } visit[RUNQ_STEPS];
	struct { int tid, before; double leaves, comes, ends; float from, to, last; } box[RUNQ_CORES];
};

/* How things are now: the balls go there from where they are, in less than a second.  `all` are the
 * threads of ps, the idle threads left out: who neither runs nor waits sleeps, and has a seat. */
void runq_now(struct runq *f, const struct runq_record *r, const struct runq_thread *all, int n);
/* In the last second so many interrupts came from the one in this box; below 0: nobody knows yet.  A replay
 * counts its own. */
void runq_came(struct runq *f, int source, const char *name, double times);
/* A replay of a snapshot, with the threads that were there then. */
void runq_play(struct runq *f, const struct runq_record *r, const struct runq_thread *all, int n);
/* So many milliseconds went by. */
void runq_go(struct runq *f, double ms);
double runq_left(const struct runq *f);		/* so many seconds until it is over, */
double runq_done(const struct runq *f);		/* and so much of it is behind: 0 to 1 */
int runq_rests(const struct runq *f);		/* nothing moves, and no light goes on or out */
void runq_clear(struct runq *f);

#endif
