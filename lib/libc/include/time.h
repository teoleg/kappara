#ifndef _TIME_H
#define _TIME_H

#include <sys/types.h>

struct timespec {
    time_t tv_sec;
    long   tv_nsec;
};

#define CLOCK_REALTIME  0	/* the time of day.  It can be set */
#define CLOCK_MONOTONIC 1	/* since the machine was switched on.  It cannot be set */

int clock_gettime(clockid_t clock, struct timespec *t);
int clock_settime(clockid_t clock, const struct timespec *t);

time_t time(time_t *t);

struct tm {
    int tm_sec;			/* 0 to 60 */
    int tm_min;
    int tm_hour;
    int tm_mday;		/* 1 to 31 */
    int tm_mon;			/* 0: January */
    int tm_year;		/* 100: the year 2000 */
    int tm_wday;		/* 0: Sunday */
    int tm_yday;		/* 0: 1 January */
    int tm_isdst;		/* 1: summer time; below 0: not known */
};

/* The answers of these four are in one place each, and the next call writes over them. */
struct tm *gmtime(const time_t *clock);
struct tm *localtime(const time_t *clock);
char      *asctime(const struct tm *tm);
char      *ctime(const time_t *clock);

time_t     mktime(struct tm *tm);
size_t     strftime(char *s, size_t maxsize, const char *format, const struct tm *tm);

/* The time zone: the text TZ=... in /etc/TIMEZONE.  It is read when a program first needs it, and
 * again by tzset. */
void tzset(void);
extern time_t timezone, altzone;	/* seconds to add to get UTC: in winter, in summer */
extern int    daylight;			/* is there summer time? */
extern char  *tzname[2];

#endif /* _TIME_H */
