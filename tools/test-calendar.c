/*
 * tools/test-calendar.c -- does kappara's calendar say the same as the calendar of this PC?
 *
 * lib/libc/src/calendar.c is compiled for the PC, with other names: k_localtime and so on (see
 * smoke-clock in the Makefile).  Both get the same time zone, and are asked for every fifth hour
 * from 1970 to 2105, and for the seconds around every change to summer time and back.  Other systems
 * call such a file a differential test: two programs that nobody wrote together have to agree.
 *
 * The PC does not know the old dates of the United States from a text such as EST5EDT.  There it
 * gets the dates of each time, written out.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* kappara's functions.  Its struct tm is the first nine numbers of the PC's. */
struct tm *k_gmtime(const time_t *);
struct tm *k_localtime(const time_t *);
time_t     k_mktime(struct tm *);
size_t     k_strftime(char *, size_t, const char *, const struct tm *);
char      *k_asctime(const struct tm *);
char      *k_ctime(const time_t *);
void       k_tzset(void);
extern long  k_timezone, k_altzone;
extern int   k_daylight;
extern char *k_tzname[2];
int k_errno;

#define SAME	(9 * sizeof(int))
#define HOUR	3600L

static const char *tz;			/* the text that both get */
static const char *tz_file;		/* or a file with it, for kappara */
char *k_getenv(const char *name) { return tz_file || strcmp(name, "TZ") ? NULL : (char *)tz; }
int   k_open(const char *path, int flags)
{
	return tz_file && !strcmp(path, "/etc/TIMEZONE") ? open(tz_file, flags) : -1;
}

static int  wrong;
static long asked;

static void zone(const char *kappara, const char *pc)
{
	tz = kappara;
	k_tzset();
	setenv("TZ", pc, 1);
	tzset();
}

static void differ(const char *what, time_t t, const char *a, const char *b)
{
	static const char *last_tz, *last_what;
	static int same;
	same = last_tz == tz && last_what == what ? same + 1 : 0;	/* some of each kind */
	last_tz = tz;
	last_what = what;
	wrong++;
	if (same < 4)
		printf("test-calendar: TZ=%s, %s at %ld: kappara \"%s\", the PC \"%s\"\n",
		       tz, what, (long)t, a, b);
}

/* All letters that both have, but %+ and %v, which the PC does not know. */
static const char all[] = "%a|%A|%b|%B|%c|%C|%d|%D|%e|%F|%g|%G|%h|%H|%I|%j|%k|%l|%m|%M|%n|%p|%r|%R|"
	"%s|%S|%t|%T|%u|%U|%V|%w|%W|%x|%X|%y|%Y|%z|%Z|%%|%Ec|%EC|%Ex|%EX|%Ey|%EY|%Od|%Oe|%OH|%OI|"
	"%Om|%OM|%OS|%Ou|%OU|%OV|%Ow|%OW|%Oy";

static void compare(time_t t, int text)
{
	char a[600], b[600];
	struct tm k = { 0 }, p;
	const struct tm *r = k_localtime(&t);
	asked++;
	if (!r) { differ("localtime", t, "nothing", "a date"); return; }
	memcpy(&k, r, SAME);
	localtime_r(&t, &p);
	if (memcmp(&k, &p, SAME)) {
		snprintf(a, sizeof a, "%.24s, %d", asctime(&k), k.tm_isdst);
		snprintf(b, sizeof b, "%.24s, %d", asctime(&p), p.tm_isdst);
		differ("localtime", t, a, b);
	}
	struct tm back = k;
	if (k_mktime(&back) != t || memcmp(&back, &k, SAME)) differ("mktime", t, "another time", "");
	if (!text) return;
	const size_t na = k_strftime(a, sizeof a, all, &k), nb = strftime(b, sizeof b, all, &p);
	if (na != nb || strcmp(a, b)) {
		size_t i = 0;
		while (a[i] && a[i] == b[i]) i++;
		i = i > 9 ? i - 9 : 0;
		a[i + 30] = b[i + 30] = 0;
		differ("strftime", t, a + i, b + i);
	}
	if (strcmp(k_ctime(&t), ctime(&t))) differ("ctime", t, k_ctime(&t), ctime(&t));
	memcpy(&k, k_gmtime(&t), SAME);
	gmtime_r(&t, &p);
	if (memcmp(&k, &p, SAME)) differ("gmtime", t, "another date", "");
}

/* Every fifth hour from one time to the next, so every day and in time every hour of it, and the
 * seconds around every change to summer time and back. */
static void range(const char *kappara, const char *pc, time_t from, time_t to)
{
	zone(kappara, pc);
	struct tm p;
	localtime_r(&from, &p);
	int summer = p.tm_isdst;
	for (time_t t = from; t < to; t += 5 * HOUR) {
		compare(t, asked % 3 == 0);	/* the text of some: it takes longest */
		localtime_r(&t, &p);
		if (p.tm_isdst == summer) continue;
		time_t before = t - 5 * HOUR, after = t;
		while (after - before > 1) {
			const time_t mid = before + (after - before) / 2;
			localtime_r(&mid, &p);
			if (p.tm_isdst == summer) before = mid; else after = mid;
		}
		summer = !summer;
		for (time_t s = after - 3; s <= after + 3; s++) compare(s, 1);
		for (int m = -90; m <= 90; m++) compare(after + m * 60, 1);
	}
}

/* 1 January of a year, 0:00 UTC */
static time_t start_of(int y)
{
	struct tm tm = { .tm_year = y - 1900, .tm_mday = 1 };
	return timegm(&tm);
}

/* What mktime makes of a date that somebody has written down: every quarter of an hour of a year.
 * One hour in spring does not exist, and one in autumn comes twice.  When it is not said whether
 * summer time is meant (below 0), each calendar may take either then, and only then. */
static void written(const char *z, int y)
{
	char a[80], b[80];
	zone(z, z);
	const long shift = labs(k_timezone - k_altzone);
	/* The PC takes off an hour also where there is no summer time. */
	for (int isdst = -1; isdst <= k_daylight; isdst++) {
		int either = 0;
		for (int q = 0; q < 366 * 96; q++) {
			struct tm k = { .tm_year = y - 1900, .tm_min = 15 * q, .tm_mday = 1, .tm_isdst = isdst };
			struct tm p = k;
			const time_t tk = k_mktime(&k), tp = mktime(&p);
			asked++;
			if (tk == tp && !memcmp(&k, &p, SAME)) continue;
			if (isdst < 0 && labs(tk - tp) == shift && ++either <= 2 * shift / 900) continue;
			snprintf(a, sizeof a, "%.24s, %d, %ld", asctime(&k), k.tm_isdst, (long)tk);
			snprintf(b, sizeof b, "%.24s, %d, %ld", asctime(&p), p.tm_isdst, (long)tp);
			differ("mktime of what was written", q, a, b);
		}
	}
	static const struct tm odd[] = {
		{ .tm_year = 126, .tm_mon = 0, .tm_mday = 32 }, { .tm_year = 126, .tm_mon = 14, .tm_mday = 0 },
		{ .tm_year = 126, .tm_mon = -2, .tm_mday = 5 }, { .tm_year = 126, .tm_mon = 1, .tm_mday = 29 },
		{ .tm_year = 128, .tm_mon = 1, .tm_mday = 29 }, { .tm_year = 126, .tm_mday = 1, .tm_hour = -1 },
		{ .tm_year = 126, .tm_mday = 1, .tm_sec = 100000 }, { .tm_year = 70, .tm_mday = 1, .tm_sec = -1 },
		{ .tm_year = 126, .tm_mon = -1201, .tm_mday = -400, .tm_hour = 999, .tm_min = -999 },
	};
	for (unsigned i = 0; i < sizeof odd / sizeof odd[0]; i++) {
		struct tm k = odd[i], p = odd[i];
		const time_t tk = k_mktime(&k), tp = mktime(&p);
		asked++;
		if (tk == tp && !memcmp(&k, &p, SAME)) continue;
		snprintf(a, sizeof a, "%.24s, %ld", asctime(&k), (long)tk);
		snprintf(b, sizeof b, "%.24s, %ld", asctime(&p), (long)tp);
		differ("mktime of an odd date", i, a, b);
	}
}

static void want(const char *what, const char *got, const char *wanted)
{
	asked++;
	if (strcmp(got ? got : "(nothing)", wanted)) differ(what, 0, got ? got : "(nothing)", wanted);
}

/* The text of TZ: what is one, and what is not. */
static void texts(void)
{
	static const struct { const char *tz, *says; } t[] = {
		{ "EST5EDT",                       "EST EDT 18000 14400 1" },
		{ "EST+5EDT",                      "EST EDT 18000 14400 1" },
		{ "EST5EDT4,116/2:00:00,298/2:00:00", "EST EDT 18000 14400 1" },	/* System V's own */
		{ "KDT9:30KST10:00,63/5:00,302/20:00", "KDT KST 34200 36000 1" },	/* examples */
		{ "CET-1CEST,M3.5.0,M10.5.0/3",    "CET CEST -3600 -7200 1" },
		{ "JST-9",                         "JST   -32400 -32400 0" },
		{ "<+1245>-12:45<+1345>,M9.5.0/2:45,M4.1.0/3:45", "+1245 +1345 -45900 -49500 1" },
		{ "GMT0",                          "GMT   0 0 0" },
		{ "XYZ1:02:03",                    "XYZ   3723 3723 0" },
		/* Not a time zone: then it is GMT0. */
		{ "",                              "GMT   0 0 0" },
		{ "America/New_York",              "GMT   0 0 0" },
		{ ":EST5EDT",                      "GMT   0 0 0" },
		{ "ES5",                           "GMT   0 0 0" },
		{ "EST",                           "GMT   0 0 0" },
		{ "EST25",                         "GMT   0 0 0" },
		{ "EST5:60",                       "GMT   0 0 0" },
		{ "EST5:",                         "GMT   0 0 0" },
		{ "EST5 ",                         "GMT   0 0 0" },
		{ "EST5ED",                        "GMT   0 0 0" },
		{ "EST5EDT,",                      "GMT   0 0 0" },
		{ "EST5EDT,M3.2.0",                "GMT   0 0 0" },
		{ "EST5EDT,M3.2.0,M11.1",          "GMT   0 0 0" },
		{ "EST5EDT,M13.2.0,M11.1.0",       "GMT   0 0 0" },
		{ "EST5EDT,M3.6.0,M11.1.0",        "GMT   0 0 0" },
		{ "EST5EDT,M3.2.7,M11.1.0",        "GMT   0 0 0" },
		{ "EST5EDT,J0,J300",               "GMT   0 0 0" },
		{ "EST5EDT,J60,J366",              "GMT   0 0 0" },
		{ "EST5EDT,M3.2.0,M11.1.0,",       "GMT   0 0 0" },
		{ "EST5EDT,M3.2.0/-1,M11.1.0",     "GMT   0 0 0" },
		{ "<EST5EDT",                      "GMT   0 0 0" },
		{ "<E_T>5",                        "GMT   0 0 0" },
		{ "ABCDEFGHIJKLMNOP5",             "GMT   0 0 0" },
		{ "EST99999999999999999999",       "GMT   0 0 0" },
	};
	char got[100];
	for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
		zone(t[i].tz, "GMT0");
		snprintf(got, sizeof got, "%s %s %ld %ld %d", k_tzname[0], k_tzname[1], k_timezone,
		         k_altzone, k_daylight);
		want("tzset", got, t[i].says);
	}
}

/* The same from a file. */
static void files(const char *dir)
{
	static const struct { const char *text, *name; } t[] = {
		{ "TZ=JST-9\n", "JST" }, { "TZ=JST-9", "JST" }, { "TZ=\"JST-9\"\n", "JST" },
		{ "TZ='JST-9'\r\n", "JST" }, { "# TZ=EST5\n\nTZ=JST-9;\n", "JST" },
		{ "CMASK=022\nTZ=EST5\nTZ=JST-9\nLANG=C\n", "JST" }, { " TZ=JST-9\n", "GMT" },
		{ "XTZ=JST-9\n", "GMT" }, { "TZ =JST-9\n", "GMT" }, { "TZ=\n", "GMT" }, { "", "GMT" },
		{ "TZ=JST-9 # Tokyo\n", "GMT" }, { "#", "GMT" }, { "T", "GMT" }, { "TZ", "GMT" },
	};
	char path[300], big[5000];
	snprintf(path, sizeof path, "%s/TIMEZONE", dir);
	for (unsigned i = 0; i <= sizeof t / sizeof t[0] + 1; i++) {
		const int more = i >= sizeof t / sizeof t[0];
		/* A long remark in front: the line does not come in the first piece that is read.  And a
		 * value that is far too long. */
		memset(big, 'T', sizeof big);
		memcpy(big, more && i & 1 ? "#" : "TZ=", more && i & 1 ? 1 : 3);
		if (more) strcpy(big + 4000, i & 1 ? "\nTZ=JST-9\n" : "\n");
		FILE *f = fopen(path, "w");
		if (!f || fputs(more ? big : t[i].text, f) < 0 || fclose(f)) { perror(path); exit(1); }
		tz_file = path;
		k_tzset();
		tz = more ? "(a long file)" : t[i].text;
		want("the file", k_tzname[0], more ? i & 1 ? "JST" : "GMT" : t[i].name);
	}
	remove(path);
	tz = "(no file)";
	k_tzset();
	want("the file", k_tzname[0], "GMT");
	tz_file = NULL;
}

static void rest(void)
{
	char s[80];
	const time_t t = 1798683000;			/* Thu Dec 31 02:10:00 2026 */
	zone("EST5EDT", "EST5EDT");
	const struct tm *tm = k_localtime(&t);
	k_strftime(s, sizeof s, "%+", tm);
	want("%+", s, "Wed Dec 30 21:10:00 EST 2026");
	k_strftime(s, sizeof s, "%v", tm);
	want("%v", s, "30-Dec-2026");
	k_strftime(s, sizeof s, NULL, tm);
	want("no format", s, "Wed Dec 30 21:10:00 2026");
	want("an unknown letter", k_strftime(s, sizeof s, "a%Qb", tm) ? "text" : "0", "0");
	want("% at the end", k_strftime(s, sizeof s, "a%", tm) ? "text" : "0", "0");
	want("%Ed", k_strftime(s, sizeof s, "%Ed", tm) ? "text" : "0", "0");
	want("too little room", k_strftime(s, 10, "%F", tm) ? "text" : "0", "0");
	want("just enough room", k_strftime(s, 11, "%F", tm) ? s : "0", "2026-12-30");
	want("no room", k_strftime(s, 0, "", tm) ? "text" : "0", "0");
	struct tm odd = { .tm_wday = 9, .tm_mon = 77, .tm_isdst = -1 };
	k_strftime(s, sizeof s, "%a %b [%Z%z]", &odd);
	want("fields that no calendar has", s, "? ? []");
	want("asctime", k_asctime(tm), "Wed Dec 30 21:10:00 2026\n");
	/* Summer time from 31 December, 23:00, to 1 January, 1:00.  The PC gets this wrong: it looks
	 * at the dates of one year only. */
	static const struct { long t; const char *says; } eve[] = {
		{ 7199, "31 22:59:59 AAA" }, { 7200, "01 00:00:00 BBB" }, { 10799, "01 00:59:59 BBB" },
		{ 10800, "01 00:00:00 AAA" }, { 0, "31 21:00:00 AAA" }, { 86400, "01 21:00:00 AAA" },
	};
	zone("AAA3BBB,J365/23,J1/1", "GMT0");
	for (unsigned i = 0; i < sizeof eve / sizeof eve[0]; i++) {
		k_strftime(s, sizeof s, "%d %T %Z", k_localtime(&eve[i].t));
		want("New Year", s, eve[i].says);
	}
	zone("EST5EDT", "GMT0");
	static const struct { long t; const char *says; } old[] = {		/* before 1970 */
		{ -21488401, "Sun Apr 27 01:59:59 EST 1969" }, { -21488400, "Sun Apr 27 03:00:00 EDT 1969" },
		{ -5767201, "Sun Oct 26 01:59:59 EDT 1969" }, { -5767200, "Sun Oct 26 01:00:00 EST 1969" },
	};
	for (unsigned i = 0; i < sizeof old / sizeof old[0]; i++) {
		k_strftime(s, sizeof s, "%+", k_localtime(&old[i].t));
		want("1969", s, old[i].says);
	}
	/* mktime may get what localtime has given. */
	struct tm *same = k_localtime(&t);
	same->tm_mday += 2;
	want("mktime(localtime())", k_mktime(same) == t + 2 * 86400 && same->tm_mon == 0 &&
	     same->tm_mday == 1 && same->tm_year == 127 ? "ok" : "wrong", "ok");
	/* Numbers at the edge of what fits.  The PC says the same. */
	static const long far[] = { 0, -1, 1L << 31, -(1L << 31), 1L << 32, 67767976233532799L,
		67768036191676800L, -67768040609740800L, -67768100567755200L, __LONG_MAX__,
		-__LONG_MAX__ - 1 };
	zone("GMT0", "GMT0");
	for (unsigned i = 0; i < sizeof far / sizeof far[0]; i++) {
		k_errno = 0;
		const struct tm *k = k_gmtime(&far[i]), *p = gmtime(&far[i]);
		asked++;
		/* The year has to fit into an int, and kappara leaves one year free on both sides. */
		if (!k && (!p || p->tm_year >= __INT_MAX__ - 1 || p->tm_year <= -__INT_MAX__ + 1)) {
			if (k_errno != 79) differ("errno", far[i], "?", "EOVERFLOW");
		} else if (!k || !p || memcmp(k, p, SAME)) {
			differ("gmtime", far[i], k ? "another date" : "nothing", p ? "a date" : "nothing");
		}
	}
}

int main(int argc, char **argv)
{
	static const struct { const char *zone; int from; const char *dates; } us[] = {
		{ "EST5EDT", 1970, "M4.5.0,M10.5.0" }, { "EST5EDT", 1974, "5,M10.5.0" },
		{ "EST5EDT", 1975, "53,M10.5.0" }, { "EST5EDT", 1976, "M4.5.0,M10.5.0" },
		{ "EST5EDT", 1987, "M4.1.0,M10.5.0" }, { "EST5EDT", 2007, "M3.2.0,M11.1.0" },
		{ "PST8PDT", 1970, "M4.5.0,M10.5.0" }, { "PST8PDT", 1974, "5,M10.5.0" },
		{ "PST8PDT", 1975, "53,M10.5.0" }, { "PST8PDT", 1976, "M4.5.0,M10.5.0" },
		{ "PST8PDT", 1987, "M4.1.0,M10.5.0" }, { "PST8PDT", 2007, "M3.2.0,M11.1.0" },
	};
	static const char *const others[] = {
		"GMT0BST,M3.5.0/1,M10.5.0", "CET-1CEST,M3.5.0,M10.5.0/3", "JST-9",
		/* south of the equator, half hours, days by number */
		"AEST-10AEDT,M10.1.0,M4.1.0/3", "<+1245>-12:45<+1345>,M9.5.0/2:45,M4.1.0/3:45",
		"NST3:30NDT,J60/2,J300/2", "EST5EDT4,116/2:00:00,298/2:00:00",
		"KDT9:30KST10:00,63/5:00,302/20:00",
	};
	const int n = sizeof us / sizeof us[0];
	char pc[100];
	setvbuf(stdout, NULL, _IOLBF, 0);
	for (int i = 0; i < n; i++) {
		const int to = i + 1 < n && us[i + 1].from > us[i].from ? us[i + 1].from : 2106;
		snprintf(pc, sizeof pc, "%s,%s", us[i].zone, us[i].dates);
		/* New Year is no change there, so a year may begin at 0:00 UTC. */
		range(us[i].zone, pc, start_of(us[i].from), start_of(to));
	}
	for (unsigned i = 0; i < sizeof others / sizeof others[0]; i++) {
		range(others[i], others[i], start_of(1970), start_of(2106));
		written(others[i], 2026);
		written(others[i], 2028);
	}
	/* Before 1970 the PC does not apply summer time from a text. */
	range("JST-9", "JST-9", start_of(1800), start_of(1970));
	texts();
	files(argc > 1 ? argv[1] : ".");
	rest();
	if (wrong) {
		printf("test-calendar: %d of %ld answers are not the PC's\n", wrong, asked);
		return 1;
	}
	printf("test-calendar: ok, %ld dates are the same as on this PC\n", asked);
	return 0;
}
