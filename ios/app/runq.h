/*
 * ios/app/runq.h -- the run queues as a drawing: which thread is where, now and in a snapshot
 *
 * /proc/runq says who runs and who waits now.  A snapshot is all that ftrace has written down in a
 * second, or until its buffer was full (ADR-0076): each interrupt, each wake-up, each switch, each call from
 * core to core and each system call.
 * It is played in slow motion, one line after the other, and nothing is left out (ADR-0074).  A thread is
 * a ball that moves only on tracks: out of its queue and up to a core, and from there back into a queue,
 * or to those that sleep.  SchedulerView.m draws what stands here.
 *
 * Plain C, so that `make check-status` can test it on a PC with a real kappara.
 */
#ifndef KAPPARA_RUNQ_H
#define KAPPARA_RUNQ_H

#include <stddef.h>

#include "../../include/kappara/core/ftrace.h"

enum { RUNQ_CORES = 4, RUNQ_LANES = 8, RUNQ_BALLS = 192, RUNQ_POINTS = 96,
       RUNQ_THREADS = 256,		/* kappara has no more, */
       RUNQ_STEPS   = RUNQ_THREADS + RUNQ_CORES,	/* and /proc/runq no more lines */
       RUNQ_SEATS   = 30,		/* for those that sleep */
       RUNQ_SOURCES = 5 };		/* boxes for those that interrupt: enum intr_kind in kappara */

/* ---- now: /proc/runq ------------------------------------------------- */

/* What a thread does, which its colour says. */
enum runq_kind {
	RUNQ_PROGRAM,			/* its program works */
	RUNQ_CALL,			/* the kernel works for its program: a system call */
	RUNQ_KERNEL,			/* it is one of the kernel's own threads */
};
struct runq_step {
	int    runs;			/* it has this core; 0: it waits */
	int    tid, priority, core;
	int    used;			/* ms of its turn */
	enum runq_kind kind;
	double owed, due, share;	/* with EEVDF, in ms: what it is owed, how far away its deadline is, and
					 * what each should have got */
};
struct runq_record {
	int    eevdf;			/* the scheduler that the programs have: this one, or 0: System V */
	int    steps;
	struct runq_step step[RUNQ_STEPS];
};

/* 0: that is not what it is. */
int runq_read_now(struct runq_record *r, const char *text);

/* ---- a snapshot: what ftrace has written down ------------------------ */

struct runq_thread {
	int           tid;
	unsigned char kernel;		/* it is one of the kernel's own */
	unsigned char calls;		/* 1: it is in a system call.  2: it needs the kernel for something else, and
					 * waits for it */
	unsigned char woken;		/* an interrupt of this core woke it, or put it into a higher queue, and is still
					 * to be seen: the core, and 1 more */
	signed char   seat;		/* where it sleeps; -1: there is no room for it */
};
struct runq_wait {
	int    tid, priority, lane;
	double till;			/* with EEVDF: its deadline, on the scale of `share` */
};
/* How everything is after so many lines. */
struct runq_state {
	int    at;
	int    people;			/* the threads, in the order of their numbers */
	struct runq_thread person[RUNQ_THREADS];
	int    waits;			/* those that wait, the next one first */
	struct runq_wait wait[RUNQ_THREADS];
	struct {
		int    tid;		/* who has it; 0: nobody */
		double used, since;	/* so much of its turn it had used then, both in ms */
		int    irq;		/* 1: an interrupt's handler is at work here.  2: it is over, and the core goes to
					 * another thread because of it */
		int    kind, stopped;	/* which box it came from, and the thread that it interrupted */
		int    callers, called;	/* bit i: core i has called this one, and its interrupt has not come, or is here */
		int    box;		/* and that is the box of such a call */
	} core[RUNQ_CORES];
	int    came[RUNQ_SOURCES];	/* so many interrupts */
	int    eevdf;
	double share;			/* what each should have got by now */
};

struct runq_second {
	const struct ftrace_raw  *head;
	const struct ftrace_step *line;		/* the oldest first */
	int    lines, first;			/* so many, and so many of them say how it was at the beginning */
	int    steps;				/* the others */
	double lasts;				/* ms */
	int    eevdf;				/* the scheduler that the programs had */
	unsigned char *leads;			/* of each line.  1: here an interrupt ends, and the core goes to another
						 * thread because of it */
	int    kept;
	struct runq_state *at;			/* how it was after each 4,096 lines */
};

/* From kappara's answer to trace_pipe_raw, which belongs to this then.  NULL: that is not all of it. */
struct runq_second *runq_read(void *answer, size_t n);
void runq_free(struct runq_second *r);
const char *runq_name(const struct runq_second *r, int tid);	/* of a thread; NULL: nobody knows any more */

/* How long each thread of a program had a core in that time.  They are in the order of their numbers;
 * those that had less than half a percent of it are left out. */
struct runq_time { int tid; double ms; };
int runq_times(const struct runq_second *r, struct runq_time to[RUNQ_THREADS]);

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
	float ring;			/* an interrupt that is seen put it into its queue: so much of a ring, 0 to 1 */
	int   moves;			/* on its way now, */
	float done, trail;		/* with so much of it behind it, and a trail so strong: 0 to 1 */
	struct runq_path way;

	struct runq_place place;	/* where it is, or goes, */
	enum runq_kind becomes;		/* and what it is from the start of its way on */
	double start, takes;
	float  size0, shown0, bright;
	int    woken;			/* the ring has the light of this core, and 1 more */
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
		float handles;		/* and how much of its handler, which goes when that is over */
		int   box;		/* this core called another one: the box of such a call, */
		float calls;		/* and so much of a light of its own, here and on the line to that box */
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
	double speed;			/* of a replay: 1 is that at which it starts */
	int    from, to;		/* the part that it plays: after so many steps it begins, and after so many it ends */

	/* The rest is for runq.c. */
	const struct runq_second *second;	/* NULL: it shows what is now */
	struct runq_state is;
	double now, until, ends;
	int    hit;			/* what happens in this moment comes of an interrupt */
	struct {
		double came, hands, till;	/* when its light comes, when its handler goes, and when the light goes out */
		double calls, hangs;		/* the same for the light of one that called */
	} light[RUNQ_CORES];
	int    had;
	struct runq_wait waited[RUNQ_THREADS];	/* in the moment before */
	struct { int tid, before; double leaves, comes, ends; float from, to, last; } box[RUNQ_CORES];
};

/* How things are now: the balls go there from where they are, in less than a second.  `all` are the
 * threads of ps, the idle threads left out: who neither runs nor waits sleeps, and has a seat. */
void runq_now(struct runq *f, const struct runq_record *r, const struct runq_thread *all, int n);
/* In the last second so many interrupts came from the one in this box; below 0: nobody knows yet.  A replay
 * counts its own. */
void runq_came(struct runq *f, int source, const char *name, double times);

/* A replay of this part of a snapshot, which has to stay until something else is shown. */
void runq_play(struct runq *f, const struct runq_second *r, int from, int to);
/* Part: it plays only these.  Where it is now stays, or it begins again when that is not in it. */
void runq_part(struct runq *f, int from, int to);
/* The picture after so many steps, while somebody holds a handle.  It goes on from there. */
void runq_goto(struct runq *f, int step);
int  runq_at(const struct runq *f);		/* so many steps are behind */
int  runq_over(const struct runq *f);		/* the part is */
double runq_speed(double part);			/* for so much of the way from the left end of its line, 0 to 1 */
#define RUNQ_SPEED_AT	0.2007			/* there it is 1 */

/* So many milliseconds went by. */
void runq_go(struct runq *f, double ms);
double runq_left(const struct runq *f);		/* so many seconds until the balls are where they are now */
int runq_rests(const struct runq *f);		/* nothing moves, and no light goes on or out */
void runq_clear(struct runq *f);

#endif
