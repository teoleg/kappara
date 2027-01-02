/*
 * cmd/uptime.c -- the time of day, how long kappara has been running, and the load average.
 *
 *      2:10am  up 42s, load average: 0.00, 0.00, 0.00
 *     10:47am  up 1h 03m 12s, load average: 0.52, 0.31, 0.12
 *
 * How long is told by the clock that nobody can set (CLOCK_MONOTONIC).  The load
 * average is the kernel's, taken from its line in /proc/cpuload: how many
 * threads ran or waited for a CPU, on average over the last 1, 5 and 15
 * minutes.
 *
 * uptime is from 3BSD, and SunOS and Solaris kept it.  There the line also has
 * the number of users, which kappara does not have.
 */

#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* "0.52, 0.31, 0.12" from the kernel's "load average: 0.52 0.31 0.12".
 * Empty when /proc/cpuload has no such line. */
static void load_average(char *out, size_t size)
{
	static char text[4096];
	int fd = open("/proc/cpuload", 0), n = 0, r;
	out[0] = 0;
	if (fd < 0) return;
	while (n < (int)sizeof(text) - 1
	    && (r = (int)read(fd, text + n, sizeof(text) - 1 - (size_t)n)) > 0)
		n += r;
	close(fd);
	text[n] = 0;

	const char *p = strstr(text, "\nload average:");
	if (!p) return;
	p += strlen("\nload average:");
	while (*p == ' ') p++;
	size_t o = 0;
	for (; *p && *p != '\n' && o + 2 < size; p++) {
		if (*p == ' ') out[o++] = ',';
		out[o++] = *p;
	}
	out[o] = 0;
}

int main(int argc, char **argv)
{
	(void)argc; (void)argv;

	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) < 0) {
		printf("uptime: clock_gettime failed\n");
		return 1;
	}

	const time_t now = time(NULL);
	const struct tm *t = localtime(&now);
	printf("%2d:%02d%s  ", (t->tm_hour + 11) % 12 + 1, t->tm_min, t->tm_hour < 12 ? "am" : "pm");

	long secs = ts.tv_sec;
	long h = secs / 3600;
	long m = (secs % 3600) / 60;
	long s = secs % 60;

	if (h > 0)
		printf("up %ldh %02ldm %02lds", h, m, s);
	else if (m > 0)
		printf("up %ldm %02lds", m, s);
	else
		printf("up %lds", s);

	char load[48];
	load_average(load, sizeof(load));
	if (load[0])
		printf(", load average: %s", load);
	printf("\n");

	return 0;
}
