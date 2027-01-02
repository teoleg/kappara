/*
 * uts/os/core/clock.c -- the time of day (ADR-0041)
 *
 * The kernel has one clock, in UTC.  Time zones are the C library's matter
 * (lib/libc/src/calendar.c).
 *
 * The CPU has a counter that runs by itself.  The kernel notes what time it was when the counter
 * stood at some number, and whoever asks for the time works it out from there.  So nothing is done
 * at the clock ticks, and an idle CPU can sleep through them.
 *
 * A clock that is a little wrong is not set but corrected, with adjtime from 4.3BSD: it runs 0.05 %
 * faster or slower until it is right.  So the time never jumps and never goes back.
 *
 *     off by 0.1 s, corrected after 200 s
 *
 * Only the first CPU runs the kernel (ADR-0006), and no interrupt asks for the time.  So there is no
 * lock here.
 */

#include <stdint.h>

#include "kappara/core/clock.h"

static int64_t base;		/* the time of day ... */
static int64_t since;		/* ... when clock_up() was this */
static int64_t left;		/* what adjtime has to make up for since then; below 0: the clock is ahead */

int64_t clock_up(void)
{
	uint64_t n, hz;
	__asm__ volatile ("mrs %0, cntpct_el0" : "=r"(n));
	__asm__ volatile ("mrs %0, cntfrq_el0" : "=r"(hz));
	return (int64_t)(n / hz * NSEC + n % hz * NSEC / hz);
}

/* How much of `left` is done after d ns. */
static int64_t done(int64_t d)
{
	const int64_t most = d / 2000;	/* 0.05 %: more is not allowed by RFC 5905 */
	return left > most ? most : left < -most ? -most : left;
}

int64_t clock_real(void)
{
	const int64_t d = clock_up() - since;
	return base + d + done(d);
}

int64_t clock_left(void) { return left - done(clock_up() - since); }

void clock_start(int64_t ns)
{
	base  = ns;
	since = clock_up();
	left  = 0;
}

void clock_set(int64_t ns)
{
	clock_start(ns);
	tod_set(ns / NSEC);
}

void clock_adjust(int64_t ns)
{
	const int64_t up = clock_up(), d = up - since;
	base += d + done(d);
	since = up;
	left  = ns;
}
