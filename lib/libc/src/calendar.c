/*
 * calendar.c -- from seconds to a date and back, in the time zone of /etc/TIMEZONE (ADR-0041)
 *
 * gmtime, localtime, mktime, strftime, asctime, ctime and tzset, as System V describes them.
 *
 * The kernel knows only UTC.  What the clocks of a place show follows from the text of TZ:
 *
 *     EST 5 EDT , M3.2.0 , M11.1.0
 *      |  |  |      |         `-- it ends on the first Sunday of November, at 2:00
 *      |  |  |      `------------ summer time begins on the second Sunday of March, at 2:00
 *      |  |  `------------------- its name.  It is one hour ahead when no number follows
 *      |  `---------------------- the hours to add to get UTC: above 0 west of Greenwich
 *      `------------------------- the name of the time in winter
 *
 * With EST5EDT alone the dates are those of the United States, which changed over the years.
 */

#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define DAY		86400L
#define NAME_MOST	15		/* letters in the name of a zone */
#define LINE_MOST	128		/* longer than any text that TZ can have */

time_t timezone, altzone;		/* seconds to add to get UTC, in winter and in summer */
int    daylight;			/* is there summer time? */
char  *tzname[2] = { "GMT", " " };

/* When summer time begins or ends in a year.
 *   'M'   the `day` of the week, 0 is Sunday, for the `week`th time in `month`; 5 is the last time
 *   'J'   day 1 to 365, and 60 is always 1 March
 *   'n'   day 0 to 365, with 29 February */
struct change { char kind; int month, week, day; long at; };

static struct {
	int  known;			/* TZ has been read */
	int  dates;			/* it says when summer time is */
	struct change begins, ends;
	char name[2][NAME_MOST + 1];
} zone;

/* The dates of the United States. */
static const struct { int since; struct change begins, ends; } us[] = {
	{ 2007, { 'M', 3, 2, 0, 7200 }, { 'M', 11, 1, 0, 7200 } },
	{ 1987, { 'M', 4, 1, 0, 7200 }, { 'M', 10, 5, 0, 7200 } },
	{ 1976, { 'M', 4, 5, 0, 7200 }, { 'M', 10, 5, 0, 7200 } },
	{ 1975, { 'n', 0, 0, 53, 7200 }, { 'M', 10, 5, 0, 7200 } },	/* 23 February */
	{ 1974, { 'n', 0, 0, 5, 7200 }, { 'M', 10, 5, 0, 7200 } },	/* 6 January, to save oil */
	{ 1967, { 'M', 4, 5, 0, 7200 }, { 'M', 10, 5, 0, 7200 } },	/* and all years before */
};

/* ---- days ----------------------------------------------------------- */

/* Divided and rounded down, also below 0. */
static long down(long a, long b) { return a / b - (a % b < 0); }

static int leap(long y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

static int days_in(long y, int month)
{
	static const char days[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	return days[month] + (month == 1 && leap(y));
}

/* Days are counted from 1 January 1970.  This is 1 January of the year y. */
static long first_day(long y)
{
	const long before = y - 1;
	return before * 365 + down(before, 4) - down(before, 100) + down(before, 400) - 719162;
}

static long year_of(long day)
{
	long y = 1970 + down(day * 400, 146097);	/* 400 years have 146097 days: one off at most */
	while (first_day(y) > day) y--;
	while (first_day(y + 1) <= day) y++;
	return y;
}

static int day_of_week(long day) { return (int)(day + 4 - down(day + 4, 7) * 7); }

/* ---- the time zone -------------------------------------------------- */

static int number(const char **s, int most)
{
	int n = 0;
	if (!isdigit((unsigned char)**s)) return -1;
	while (isdigit((unsigned char)**s) && n <= most) n = n * 10 + *(*s)++ - '0';
	return n <= most ? n : -1;
}

/* hh, hh:mm or hh:mm:ss */
static int hours(const char **s, long *sec)
{
	*sec = 0;
	for (long unit = 3600; ; unit /= 60) {
		const int n = number(s, unit == 3600 ? 24 : 59);
		if (n < 0) return 0;
		*sec += n * unit;
		if (unit == 1 || **s != ':') return 1;
		(*s)++;
	}
}

static int offset(const char **s, long *west)
{
	const char sign = **s;
	if (sign == '-' || sign == '+') (*s)++;
	if (!hours(s, west)) return 0;
	if (sign == '-') *west = -*west;
	return 1;
}

/* Letters, or between < and > also digits, + and -. */
static int name(const char **s, char *to)
{
	int n = 0;
	const int quoted = **s == '<';
	*s += quoted;
	while (isalpha((unsigned char)**s) ||
	       (quoted && **s && strchr("0123456789+-", **s))) {
		if (n == NAME_MOST) return 0;
		to[n++] = *(*s)++;
	}
	to[n] = 0;
	return n >= 3 && (!quoted || *(*s)++ == '>');
}

static int change(const char **s, struct change *c)
{
	if (**s != ',') return 0;
	(*s)++;
	c->kind = 'n';
	if (**s == 'J' || **s == 'M') c->kind = *(*s)++;
	if (c->kind == 'M') {
		if ((c->month = number(s, 12)) < 1 || *(*s)++ != '.') return 0;
		if ((c->week = number(s, 5)) < 1 || *(*s)++ != '.') return 0;
	}
	c->day = number(s, c->kind == 'M' ? 6 : 365);
	if (c->day < (c->kind == 'J')) return 0;
	c->at = 7200;
	if (**s != '/') return 1;
	(*s)++;
	return hours(s, &c->at);
}

/* 0: this is not what TZ looks like. */
static int read_zone(const char *s)
{
	long winter, summer;
	if (!name(&s, zone.name[0]) || !offset(&s, &winter)) return 0;
	const int two = *s != 0;
	summer = winter - 3600 * two;
	if (two && !name(&s, zone.name[1])) return 0;
	if (two && *s && *s != ',' && !offset(&s, &summer)) return 0;
	zone.dates = two && *s;
	if (zone.dates && (!change(&s, &zone.begins) || !change(&s, &zone.ends) || *s)) return 0;
	timezone  = winter;
	altzone   = summer;
	daylight  = two;
	tzname[0] = zone.name[0];
	tzname[1] = two ? zone.name[1] : " ";
	return 1;
}

/* The file has lines NAME=value.  The one with TZ stands by itself, from the first column on, and
 * the value may be in quotes. */
static const char *from_file(char *to)
{
	char piece[128];
	int  at = 0, n = 0;		/* how much of "TZ=" has come in this line; -1: another line */
	long got;
	const int fd = open("/etc/TIMEZONE", 0);
	if (fd < 0) return "";
	while ((got = read(fd, piece, sizeof piece)) > 0) {
		for (long i = 0; i < got; i++) {
			const char c = piece[i];
			if (c == '\n')                              at = 0;
			else if (at == 3 && n < LINE_MOST - 1)      to[n++] = c;
			else if (at >= 0 && at < 3 && c == "TZ="[at]) n = ++at == 3 ? 0 : n;
			else                                        at = -1;
		}
	}
	close(fd);
	while (n && strchr(" \t\r;", to[n - 1])) n--;
	to[n] = 0;
	if (n > 1 && (*to == '"' || *to == '\'') && to[n - 1] == *to) {
		to[n - 1] = 0;
		to++;
	}
	return to;
}

void tzset(void)
{
	char line[LINE_MOST];
	const char *tz = getenv("TZ");
	if (!read_zone(tz ? tz : from_file(line))) (void)read_zone("GMT0");
	zone.known = 1;
}

/* The file is read once.  Who wants a new one read calls tzset. */
static void need_zone(void) { if (!zone.known) tzset(); }

/* When a change comes in the year y.  Until then the clocks are `west` seconds behind UTC. */
static long moment(const struct change *c, long y, long west)
{
	long day = first_day(y) + c->day;
	if (c->kind == 'J') {
		day += (leap(y) && c->day >= 60) - 1;
	} else if (c->kind == 'M') {
		long first = first_day(y);
		for (int m = 1; m < c->month; m++) first += days_in(y, m - 1);
		day = first + (c->day - day_of_week(first) + 7) % 7 + (c->week - 1) * 7;
		if (day >= first + days_in(y, c->month - 1)) day -= 7;
	}
	return day * DAY + c->at + west;
}

/* Is it summer time then?  The last change before says so: it may have been in the year before. */
static int is_summer(long t)
{
	long last = -__LONG_MAX__;
	int  is = 0;
	if (!daylight) return 0;
	const long now = year_of(down(t, DAY));
	for (long y = now - 1; y <= now + 1; y++) {
		unsigned i = 0;
		while (y < us[i].since && i + 1 < sizeof us / sizeof us[0]) i++;
		const long ends   = moment(zone.dates ? &zone.ends   : &us[i].ends,   y, altzone);
		const long begins = moment(zone.dates ? &zone.begins : &us[i].begins, y, timezone);
		if (ends <= t && ends > last) { last = ends; is = 0; }
		if (begins <= t && begins >= last) { last = begins; is = 1; }
	}
	return is;
}

/* ---- seconds to a date and back -------------------------------------- */

/* tm_year is an int.  Seconds go further. */
static int fits(long t)
{
	const long y = year_of(down(t, DAY)) - 1900;
	if (y - 1 >= -__INT_MAX__ && y + 1 <= __INT_MAX__) return 1;
	errno = EOVERFLOW;
	return 0;
}

static void split(struct tm *to, long t, long west, int summer)
{
	long day = down(t, DAY), sec = t - day * DAY - west;
	day += down(sec, DAY);
	sec -= down(sec, DAY) * DAY;
	const long y = year_of(day);
	int d = (int)(day - first_day(y)), m = 0;
	to->tm_yday = d;
	while (d >= days_in(y, m)) d -= days_in(y, m++);
	to->tm_sec   = (int)(sec % 60);
	to->tm_min   = (int)(sec / 60 % 60);
	to->tm_hour  = (int)(sec / 3600);
	to->tm_mday  = d + 1;
	to->tm_mon   = m;
	to->tm_year  = (int)(y - 1900);
	to->tm_wday  = day_of_week(day);
	to->tm_isdst = summer;
}

static void split_here(struct tm *to, long t)
{
	const int summer = is_summer(t);
	split(to, t, summer ? altzone : timezone, summer);
}

static struct tm answer;	/* of both functions, as in System V */

struct tm *gmtime(const time_t *clock)
{
	if (!fits(*clock)) return NULL;
	split(&answer, *clock, 0, 0);
	return &answer;
}

struct tm *localtime(const time_t *clock)
{
	need_zone();
	if (!fits(*clock)) return NULL;
	split_here(&answer, *clock);
	return &answer;
}

/* The fields may be too large or below 0: 32 January is 1 February.  They are meant in summer time
 * when tm_isdst is above 0, in winter time when it is 0, and below 0 in the one that there is then. */
time_t mktime(struct tm *tm)
{
	need_zone();
	const long y = tm->tm_year + 1900L + down(tm->tm_mon, 12);
	const int  month = (int)(tm->tm_mon - down(tm->tm_mon, 12) * 12);
	long day = first_day(y) + tm->tm_mday - 1;
	for (int m = 0; m < month; m++) day += days_in(y, m);
	const long shown = day * DAY + tm->tm_hour * 3600L + tm->tm_min * 60L + tm->tm_sec;
	long t = shown + (tm->tm_isdst > 0 ? altzone : timezone);
	if (tm->tm_isdst < 0 && is_summer(t) && is_summer(shown + altzone)) t = shown + altzone;
	if (!fits(t)) return -1;
	split_here(tm, t);
	return t;
}

/* ---- a date as text -------------------------------------------------- */

struct text { char *s; size_t n, room; };	/* n goes on counting when the room is full */

static void put(struct text *t, const char *s, size_t most)
{
	for (; *s && most; s++, most--, t->n++)
		if (t->n < t->room) t->s[t->n] = *s;
}

static void num(struct text *t, long v, int width, char pad)
{
	char b[24];
	int  i = sizeof b - 1;
	unsigned long u = v < 0 ? -(unsigned long)v : (unsigned long)v;
	b[i] = 0;
	do b[--i] = (char)('0' + u % 10); while (u /= 10);
	while ((int)sizeof b - 1 - i < width) b[--i] = pad;
	if (v < 0) b[--i] = '-';
	put(t, b + i, sizeof b);
}

/* A week of ISO 8601 goes from Monday to Sunday, and belongs to the year in which its Thursday is. */
static int iso_week(const struct tm *tm, long *year)
{
	long y = tm->tm_year + 1900L;
	int thursday = tm->tm_yday - (tm->tm_wday + 6) % 7 + 3;
	if (thursday < 0) thursday += 365 + leap(--y);
	else if (thursday >= 365 + leap(y)) thursday -= 365 + leap(y++);
	*year = y;
	return thursday / 7 + 1;
}

/* 0: there is a letter in the format that does not exist. */
static int put_date(struct text *t, const char *f, const struct tm *tm)
{
	static const char *const days[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday",
		"Friday", "Saturday" };
	static const char *const months[] = { "January", "February", "March", "April", "May", "June",
		"July", "August", "September", "October", "November", "December" };
	const char *const day   = tm->tm_wday >= 0 && tm->tm_wday < 7  ? days[tm->tm_wday]  : "?";
	const char *const month = tm->tm_mon >= 0  && tm->tm_mon < 12  ? months[tm->tm_mon] : "?";
	const int  hour12 = tm->tm_hour % 12 ? tm->tm_hour % 12 : 12;
	const long y = tm->tm_year + 1900L;
	long iso;
	for (; *f; f++) {
		int ok = 1;
		if (*f != '%') {
			put(t, f, 1);
			continue;
		}
		f++;
		/* E and O ask for other digits or another calendar, where a country has them. */
		if (*f == 'E' && f[1] && strchr("cCgGxXyY", f[1])) f++;
		else if (*f == 'O' && f[1] && strchr("degHImMSuUVwWy", f[1])) f++;
		switch (*f) {
		case '%': put(t, "%", 1); break;
		case 'n': put(t, "\n", 1); break;
		case 't': put(t, "\t", 1); break;
		case 'a': put(t, day, 3); break;
		case 'A': put(t, day, 9); break;
		case 'h':
		case 'b': put(t, month, 3); break;
		case 'B': put(t, month, 9); break;
		case 'c': ok = put_date(t, "%a %b %e %H:%M:%S %Y", tm); break;
		case '+': ok = put_date(t, "%a %b %e %T %Z %Y", tm); break;
		case 'x':
		case 'D': ok = put_date(t, "%m/%d/%y", tm); break;
		case 'F': ok = put_date(t, "%Y-%m-%d", tm); break;
		case 'v': ok = put_date(t, "%e-%b-%Y", tm); break;
		case 'r': ok = put_date(t, "%I:%M:%S %p", tm); break;
		case 'R': ok = put_date(t, "%H:%M", tm); break;
		case 'X':
		case 'T': ok = put_date(t, "%H:%M:%S", tm); break;
		case 'Y': num(t, y, 1, '0'); break;
		case 'C': num(t, down(y, 100), 2, '0'); break;
		case 'y': num(t, y - down(y, 100) * 100, 2, '0'); break;
		case 'm': num(t, tm->tm_mon + 1, 2, '0'); break;
		case 'd': num(t, tm->tm_mday, 2, '0'); break;
		case 'e': num(t, tm->tm_mday, 2, ' '); break;
		case 'j': num(t, tm->tm_yday + 1, 3, '0'); break;
		case 'H': num(t, tm->tm_hour, 2, '0'); break;
		case 'k': num(t, tm->tm_hour, 2, ' '); break;
		case 'I': num(t, hour12, 2, '0'); break;
		case 'l': num(t, hour12, 2, ' '); break;
		case 'M': num(t, tm->tm_min, 2, '0'); break;
		case 'S': num(t, tm->tm_sec, 2, '0'); break;
		case 'p': put(t, tm->tm_hour < 12 ? "AM" : "PM", 2); break;
		case 'u': num(t, tm->tm_wday ? tm->tm_wday : 7, 1, '0'); break;
		case 'w': num(t, tm->tm_wday, 1, '0'); break;
		case 'U': num(t, (tm->tm_yday + 7 - tm->tm_wday) / 7, 2, '0'); break;
		case 'W': num(t, (tm->tm_yday + 7 - (tm->tm_wday + 6) % 7) / 7, 2, '0'); break;
		case 'V': num(t, iso_week(tm, &iso), 2, '0'); break;
		case 'G': (void)iso_week(tm, &iso); num(t, iso, 4, '0'); break;
		case 'g': (void)iso_week(tm, &iso); num(t, iso - down(iso, 100) * 100, 2, '0'); break;
		case 's': {
			struct tm copy = *tm;
			num(t, mktime(&copy), 1, '0');
			break;
		}
		case 'Z':
			if (tm->tm_isdst >= 0) put(t, tzname[tm->tm_isdst > 0], NAME_MOST);
			break;
		case 'z':
			if (tm->tm_isdst >= 0) {
				const long west = tm->tm_isdst ? altzone : timezone;
				const long min  = (west < 0 ? -west : west) / 60;
				put(t, west > 0 ? "-" : "+", 1);
				num(t, min / 60 * 100 + min % 60, 4, '0');
			}
			break;
		default:
			ok = 0;
		}
		if (!ok) return 0;
	}
	return 1;
}

size_t strftime(char *s, size_t maxsize, const char *format, const struct tm *tm)
{
	struct text t = { s, 0, maxsize };
	need_zone();
	if (!put_date(&t, format ? format : "%c", tm) || t.n >= maxsize) return 0;
	s[t.n] = 0;
	return t.n;
}

char *asctime(const struct tm *tm)
{
	static char line[80];
	return tm && strftime(line, sizeof line, "%c\n", tm) ? line : NULL;
}

char *ctime(const time_t *clock) { return asctime(localtime(clock)); }
