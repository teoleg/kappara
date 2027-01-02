#ifndef _SYS_TIME_H
#define _SYS_TIME_H

#include <time.h>

struct timeval {
    time_t tv_sec;
    long   tv_usec;
};

#include <sys/select.h>		/* System V has select and its sets here */

int gettimeofday(struct timeval *t, void *unused);

/* Make the clock go a little faster or slower until delta is made up for: it never jumps and never
 * goes back.  olddelta, unless NULL, gets what was left of the last correction.  With NULL for delta
 * only that is told. */
int adjtime(const struct timeval *delta, struct timeval *olddelta);

#endif /* _SYS_TIME_H */
