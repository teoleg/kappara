/*
 * ios/app/status.c -- what kappara's files in /proc say, as numbers for the dashboard
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "status.h"

static const char *next_line(const char *p)
{
	p = strchr(p, '\n');
	return p && p[1] ? p + 1 : NULL;
}

int status_ps(struct status *s, const char *text)
{
	s->threads = 0;
	for (const char *l = text; l && s->threads < STATUS_THREADS; l = next_line(l)) {
		struct status_thread t = { 0 };
		char pri[8], class[8], time[16];
		if (sscanf(l, "%d %7s %7s %7s %15s %31[^\n]", &t.tid, t.state, pri, class, time,
		           t.name) != 6) continue;
		t.kernel  = !strcmp(class, "SYS");
		t.idle    = !strcmp(pri, "-");
		t.seconds = atof(time);
		s->thread[s->threads++] = t;
	}
	return s->threads > 0;
}

int status_cpuload(struct status *s, const char *text)
{
	s->cores = 0;
	for (const char *l = text; l && s->cores < STATUS_CORES; l = next_line(l)) {
		int id, waiting;
		char state[8];
		double busy;
		if (sscanf(l, "%d %7s %d %lf", &id, state, &waiting, &busy) == 4)
			s->busy[s->cores++] = busy;
	}
	return s->cores > 0;
}

static long number(const char *text, const char *name)
{
	const char *p = strstr(text, name);
	return p ? atol(p + strlen(name)) : 0;
}

int status_meminfo(struct status *s, const char *text)
{
	s->ram_kb      = number(text, "\nram_total_KiB:");
	s->ram_free_kb = number(text, "\npmm_free_KiB:");
	return s->ram_kb > 0;
}

int status_mounts(struct status *s, const char *text)
{
	s->home_kb = s->home_free_kb = 0;
	for (const char *l = text; l; l = next_line(l)) {
		char where[32];
		long all, unused;
		if (sscanf(l, "%*s on %31s type %*s %ld KB, %ld KB free", where, &all, &unused) == 3
		 && !strcmp(where, "/home")) {
			s->home_kb      = all;
			s->home_free_kb = unused;
		}
	}
	return strstr(text, "MOUNTPOINT") != NULL;
}
