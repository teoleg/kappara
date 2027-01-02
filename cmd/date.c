/*
 * cmd/date.c -- show the date and the time, or set them (ADR-0041)
 *
 *     date                Thu Dec 31 02:10:00 GMT 2026
 *     date -u             the same in UTC
 *     date +%Y-%m-%d      2026-12-31: the letters are those of strftime
 *     date 12312359       sets the clock: month, day, hour, minute
 *     date -a -2.5        the clock loses 2.5 seconds, little by little
 *
 * The command is as old as Unix.  These are the options of System V.  Solaris has got two more
 * since, -r and -R.
 */

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

static int say(const char *what)
{
	printf("date: %s\n", what);
	return 1;
}

static int usage(void)
{
	puts("usage: date [-u] [+format]\n"
	     "       date [-u] [mmdd]HHMM[.SS]\n"
	     "       date [-u] mmddHHMM[cc]yy[.SS]\n"
	     "       date -a [-]sss.fff");
	return 2;
}

/* What TZ=GMT0 in front of the command does in System V.  kappara's programs have no environment. */
static void use_utc(void)
{
	tzset();
	timezone  = altzone = 0;
	daylight  = 0;
	tzname[0] = "GMT";
}

/* strftime has the letters, but for two: %C is the whole line, as without a format, and %N are the
 * nanoseconds.  A mark goes in front, because strftime gives 0 for an empty text and for a mistake. */
static int show(const char *format)
{
	static char f[1200], line[4096];
	struct timespec now;
	size_t n = 0;
	(void)clock_gettime(CLOCK_REALTIME, &now);
	f[n++] = '=';
	while (*format && n < sizeof f - 10) {
		const char c = f[n++] = *format++;
		if (c != '%' || !*format) continue;
		if (*format == 'N') n += (size_t)snprintf(f + n - 1, 10, "%09ld", now.tv_nsec) - 1;
		else f[n++] = *format == 'C' ? '+' : *format;
		format++;
	}
	f[n] = 0;
	const struct tm *tm = localtime(&now.tv_sec);
	if (*format || !tm || !strftime(line, sizeof line, f, tm)) return say("bad conversion");
	puts(line + 1);
	return 0;
}

/* The next two digits of s as a number, or -1 when they are not in these limits. */
static int two(const char **s, int least, int most)
{
	const char *p = *s;
	*s += 2;
	const int v = isdigit(p[0]) && isdigit(p[1]) ? (p[0] - '0') * 10 + p[1] - '0' : -1;
	return v >= least && v <= most ? v : -1;
}

/* [mmdd]HHMM or mmddHHMM[cc]yy, and .SS after it.  What is not there stays as it is now; the seconds
 * begin at 0. */
static int set(const char *s)
{
	const char *dot = strchr(s, '.');
	const size_t n = dot ? (size_t)(dot - s) : strlen(s);
	const time_t now = time(NULL);
	struct tm t = *localtime(&now);
	int bad = (n != 4 && n != 8 && n != 10 && n != 12) || (dot && strlen(dot) != 3);
	if (!bad && n > 4) {
		t.tm_mon  = two(&s, 1, 12) - 1;
		t.tm_mday = two(&s, 1, 31);
		bad = t.tm_mon < 0 || t.tm_mday < 0;
	}
	if (!bad) {
		t.tm_hour = two(&s, 0, 23);
		t.tm_min  = two(&s, 0, 59);
		bad = t.tm_hour < 0 || t.tm_min < 0;
	}
	if (!bad && n > 8) {
		const int cc = n == 12 ? two(&s, 0, 99) : 0, yy = two(&s, 0, 99);
		bad = cc < 0 || yy < 0;
		t.tm_year = n == 12 ? cc * 100 + yy - 1900 : yy < 69 ? yy + 100 : yy;
	}
	t.tm_sec = 0;
	if (dot && !bad) {
		dot++;
		t.tm_sec = two(&dot, 0, 59);
		bad = t.tm_sec < 0;
	}
	const int day = t.tm_mday;
	t.tm_isdst = -1;			/* summer time, if there is then */
	const time_t to = bad ? 0 : mktime(&t);
	/* 30 February would be 1 or 2 March. */
	if (bad || t.tm_mday != day) return say("bad conversion");
	if (stime(&to) < 0) return say("the clock counts from 1970 to 2106");
	return show("%C");
}

/* [-]sss.fff seconds. */
static int adjust(const char *s)
{
	struct timeval by = { 0, 0 };
	const int back = *s == '-';
	int digits = 0;
	if (back) s++;
	for (; isdigit(*s) && by.tv_sec < 1000000000; s++, digits++) by.tv_sec = by.tv_sec * 10 + *s - '0';
	if (*s == '.')
		for (long unit = 100000; isdigit(*++s); unit /= 10, digits++) by.tv_usec += (*s - '0') * unit;
	if (*s || !digits) return say("bad conversion");
	if (back) {
		by.tv_sec  = -by.tv_sec;
		by.tv_usec = -by.tv_usec;
	}
	return adjtime(&by, NULL) < 0 ? say("bad conversion") : 0;
}

int main(int argc, char **argv)
{
	int at = 1;
	if (argc == 3 && !strcmp(argv[1], "-a")) return adjust(argv[2]);
	if (argc > 1 && !strcmp(argv[1], "-u")) {
		use_utc();
		at++;
	}
	if (argc > at + 1 || (argc > at && argv[at][0] == '-')) return usage();
	if (argc <= at) return show("%C");
	return argv[at][0] == '+' ? show(argv[at] + 1) : set(argv[at]);
}
