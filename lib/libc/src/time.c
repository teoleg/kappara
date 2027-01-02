/*
 * time.c -- what time is it?  The kernel's clock, in UTC (ADR-0041).  calendar.c makes dates of it.
 */

#include <errno.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include "../aarch64/internal.h"

/* 0, or -1 and errno has the reason. */
static int said(long r)
{
    if (r >= 0) return 0;
    errno = (int)-r;
    return -1;
}

int clock_gettime(clockid_t clock, struct timespec *t)
{
    return said(__syscall2(__NR_clock_gettime, clock, (long)t));
}

int clock_settime(clockid_t clock, const struct timespec *t)
{
    return said(__syscall2(__NR_clock_settime, clock, (long)t));
}

int adjtime(const struct timeval *delta, struct timeval *olddelta)
{
    return said(__syscall2(__NR_adjtime, (long)delta, (long)olddelta));
}

time_t time(time_t *t)
{
    struct timespec now;
    if (clock_gettime(CLOCK_REALTIME, &now) < 0) return -1;
    if (t) *t = now.tv_sec;
    return now.tv_sec;
}

int stime(const time_t *t)
{
    const struct timespec now = { *t, 0 };
    return clock_settime(CLOCK_REALTIME, &now);
}

int gettimeofday(struct timeval *t, void *unused)
{
    struct timespec now;
    (void)unused;
    if (!t) return 0;
    if (clock_gettime(CLOCK_REALTIME, &now) < 0) return -1;
    t->tv_sec  = now.tv_sec;
    t->tv_usec = now.tv_nsec / 1000;
    return 0;
}
