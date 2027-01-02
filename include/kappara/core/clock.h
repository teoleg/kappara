/*
 * include/kappara/core/clock.h -- what time is it?  (ADR-0041)
 *
 * Two clocks, both in nanoseconds:
 *
 *   clock_up     since the machine was switched on.  Nobody can set it.
 *   clock_real   the time of day: since the start of 1970, in UTC.
 *
 * Solaris calls them gethrtime and gethrestime.  uts/os/core/clock.c has the second one,
 * uts/virt/pl031.c the chip that starts it.
 */

#ifndef KAPPARA_CLOCK_H
#define KAPPARA_CLOCK_H

#include <stdint.h>

#define NSEC		1000000000L

/* The clocks by number, for programs: <time.h> has the same two. */
#define CLOCK_REALTIME	0
#define CLOCK_MONOTONIC	1

/* The chip counts seconds in 32 bits: until February 2106. */
#define CLOCK_LAST	0xffffffffL

int64_t clock_up(void);
int64_t clock_real(void);

void    clock_start(int64_t ns);	/* it is this time now; the chip is not told */
void    clock_set(int64_t ns);		/* the same, and the chip is told */

/* Run a little faster or slower from now on, until this many ns are made up for.  What was left of
 * the last correction is forgotten. */
void    clock_adjust(int64_t ns);
int64_t clock_left(void);		/* what is still to be made up for */

/* The clock chip.  `at` is its address; 0 when the machine has none. */
void    tod_init(uintptr_t at);
void    tod_set(int64_t seconds);

#endif
