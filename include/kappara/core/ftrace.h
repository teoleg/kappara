/*
 * include/kappara/core/ftrace.h -- ftrace: which functions of the kernel run, and what happens there
 *
 * As in Linux (ADR-0065, ADR-0067).  docs/FTRACE.md says how to use it and how it works.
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
 * Events: what has happened.  The names are those of Linux, and behind each stands what trace() gets with it.
 */
enum ftrace_what {
	IRQ_HANDLER_ENTRY,	/* enum intr_kind */
	IRQ_HANDLER_EXIT,	/* enum intr_kind */
	SCHED_WAKEUP,		/* struct kthread *: it slept, and is ready now */
	SCHED_WAKEUP_NEW,	/* struct kthread *: it was just made */
	SCHED_SWITCH,		/* struct kthread *, struct kthread *: this CPU goes from the first to the second */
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

/* What somebody has written into /proc/ftrace, and what stands in it. */
void ftrace_command(const char *s, size_t n);
void ftrace_dump_to_q(struct queue *q);

/* For a backtrace: where a function really returns to.  lr is its return address as it was found, and
 * sp a place on the stack below its frame.  sp 0: it is the one that an exception has interrupted. */
uint64_t ftrace_real(uint64_t lr, uint64_t sp);

#endif
