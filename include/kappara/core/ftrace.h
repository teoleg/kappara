/*
 * include/kappara/core/ftrace.h -- ftrace: which functions of the kernel run
 *
 * As in Linux (ADR-0065).  docs/FTRACE.md says how to use it and how it works.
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

/* `function` for the start of the kernel, in one that was built with TRACE=1. */
void ftrace_start(void);

/* What somebody has written into /proc/ftrace, and what stands in it. */
void ftrace_command(const char *s, size_t n);
void ftrace_dump_to_q(struct queue *q);

/* For a backtrace: where a function really returns to.  lr is its return address as it was found, and
 * sp a place on the stack below its frame.  sp 0: it is the one that an exception has interrupted. */
uint64_t ftrace_real(uint64_t lr, uint64_t sp);

#endif
