/*
 * include/kappara/core/ftrace.h -- ftrace: which functions of the kernel run, and what happens there
 *
 * As in Linux (ADR-0065, ADR-0067).  docs/FTRACE.md says how to use it and how it works.  The app on the phone draws
 * what is written down here, so it takes this file too (ADR-0074).
 */
#ifndef KAPPARA_FTRACE_H
#define KAPPARA_FTRACE_H

#include <stddef.h>
#include <stdint.h>

struct queue;	/* queue_t, kappara/io/streams.h */

/*
 * Where the functions of a thread return to, while function_graph is on.  They return to ftrace,
 * and ftrace to what stands here.  Each thread has a list of its own, as it has a stack of its own,
 * and keeps it until it ends: a function may be under way when ftrace is switched off.
 */
#define FTRACE_DEPTH	42
struct ftrace_ret {
	uint32_t	turn;	/* for which command it was used last */
	uint16_t	base;	/* so many were under way before that one */
	uint16_t	depth;	/* so many are under way */
	struct {
		uint64_t	to;	/* where it was called */
		uint64_t	since;	/* cntpct_el0 when it began */
		uint32_t	fn;	/* The kernel's own map ends at 2 GB, so 32 bits are enough */
		uint32_t	sp;	/* for a function and for a place on the stack. */
	} f[FTRACE_DEPTH];
};

/* The list for a new thread.  NULL when it needs none, and when there is no memory: then
 * function_graph does not show this thread. */
struct ftrace_ret *ftrace_ret_new(void);

/*
 * What is written down: one of these for each line of /proc/ftrace.
 */
struct ftrace_of {		/* a thread, in a line of the scheduler */
	int8_t		prio;
	uint8_t		mode;		/* one of the three below */
	uint8_t		used;		/* System V: so many ms of its turn it has used */
	uint8_t		zero;
	int16_t		owed, due;	/* EEVDF, in 10 us: so much time it is owed, and so far away its deadline is */
};
enum { FTRACE_USER, FTRACE_CALL, FTRACE_KERNEL };	/* in its program, in a system call, or one of the kernel's own */

struct ftrace_step {
	uint64_t	ts;		/* cntpct_el0 */
	union {
		uint64_t took;		/* FTRACE_LEAVE: how long it was under way, in the same ticks */
		uint64_t a[3];		/* an event: its numbers, in the order of its text */
		struct {		/* an event of the scheduler: */
			struct ftrace_of of;	/* the thread `from`, but with SCHED_SWITCH `tid`, which leaves the CPU */
			struct ftrace_of next;	/* `from`, which gets it.  SCHED_CHANGE_PRI: the priority before */
			int32_t	share;	/* EEVDF, in 10 us: the average of all accounts */
			char	state;	/* O, R, S, T or X */
			uint8_t	eevdf;	/* programs have this scheduler */
			uint8_t	front;	/* R+: it was displaced before its turn was over, and goes to the front of
					 * its queue */
		};
	};
	uint32_t	fn;		/* the function.  An event: the one that its text names, or 0 */
	uint32_t	from;		/* FTRACE_ENTER: where it was called.  An event: the other thread, or the disk */
	uint32_t	tid;
	uint8_t		kind;		/* 0: not written yet */
	uint8_t		cpu;
	uint8_t		depth;		/* how many functions are around it */
	uint8_t		irq;		/* an event: the last interrupt of this CPU has led to it */
};
enum { FTRACE_ENTER = 1, FTRACE_LEAVE, FTRACE_EVENT };	/* FTRACE_EVENT + enum ftrace_what */

/* The names of the threads, each at its number modulo FTRACE_NAMES, as in the kernel's own table.  They stay when the
 * thread has ended.  Linux has the same, and calls it saved_cmdlines. */
#define FTRACE_NAMES	256
struct ftrace_name {
	uint32_t	tid;		/* and 1 more: 0 is free */
	char		name[32];
};

/* All of it for the app: this, and behind it the steps, the oldest first. */
struct ftrace_raw {
	uint64_t	hz;		/* ts goes on so much in a second */
	uint64_t	from, to;	/* when it was switched on, and off, or the time of the last step that had room */
	uint64_t	written;	/* so many steps there were, */
	uint64_t	steps;		/* and so many follow.  When that is less, the buffer was full: trace_options says
					 * whether the first ones are here, or the last ones */
	struct ftrace_name name[FTRACE_NAMES];
};

/*
 * Events: what has happened.  The names are those of Linux, and behind each stands what trace() gets with it.
 */
enum ftrace_what {
	IRQ_HANDLER_ENTRY,	/* enum intr_kind */
	IRQ_HANDLER_EXIT,	/* enum intr_kind */
	SCHED_WAKEUP,		/* struct kthread *: it slept, and is in its queue now */
	SCHED_WAKEUP_NEW,	/* struct kthread *: it was just made */
	SCHED_SWITCH,		/* struct kthread *, struct kthread *: this CPU went from the first to the second */
	SCHED_CHANGE_PRI,	/* struct kthread *, int: it waits, and got another priority.  Before it had that one */
	SCHED_STATE,		/* struct kthread *, int, unsigned: where it is when this begins.  'O': it has that CPU */
	IPI_SEND_CPU,		/* unsigned: this CPU calls that one */
	SYS_ENTER,		/* uintptr_t, long, long, long: the function of the system call, and what it is given */
	SYS_EXIT,		/* uintptr_t, long: the function, and what it gives back */
	BLOCK_RQ_ISSUE,		/* dev_t, struct buf *: the disk is asked for it.  NULL: to write down all that it has */
	BLOCK_RQ_COMPLETE,	/* dev_t, struct buf *, int: the disk has done it.  0, or -1: it could not */
	FTRACE_EVENTS,
	IRQ_RETURNS = FTRACE_EVENTS	/* no event and no line: the CPU goes on where it was interrupted */
};

/* Does somebody want events?  While nobody does, this is 0 and one empty instruction, and nothing is looked up
 * (ADR-0068).  When somebody does, ftrace writes a jump to `yes` in its place.  .ftrace_events is the list of these
 * places for it: where each one is, and where its jump goes. */
static inline __attribute__((always_inline)) int events_asked(void)
{
	__asm__ goto (
		"1:	nop\n"
		"	.pushsection .ftrace_events, \"a\"\n"
		"	.balign	8\n"
		"	.quad	1b, %l[yes]\n"
		"	.popsection"
		:::: yes);
	return 0;
yes:
	return 1;
}

void ftrace_event(enum ftrace_what what, ...) __attribute__((cold));
#define trace(...)	do { if (events_asked()) ftrace_event(__VA_ARGS__); } while (0)

/* `function` for the start of the kernel, in one that was built with TRACE=1. */
void ftrace_start(void);

/* What somebody has written into /proc/ftrace.  Gives back what was wrong with it, or "". */
const char *ftrace_command(const char *s, size_t n);
/* Somebody opens /proc/ftrace, has room for more of its text, and closes it. */
int  ftrace_open(struct queue *q);
int  ftrace_text(struct queue *q);
int  ftrace_close(struct queue *q);
/* struct ftrace_raw and the steps.  `send` gets one piece after the other, and may sleep. */
void ftrace_raw(void (*send)(const void *at, uint32_t size));

/* For a backtrace: where a function really returns to.  lr is its return address as it was found, and
 * sp a place on the stack below its frame.  sp 0: it is the one that an exception has interrupted. */
uint64_t ftrace_real(uint64_t lr, uint64_t sp);

#endif
