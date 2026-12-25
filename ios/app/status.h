/*
 * ios/app/status.h -- what kappara's files in /proc say, as numbers for the dashboard
 *
 * Plain C, so that `make check-status` can test it on a PC with a real kappara.
 */
#ifndef KAPPARA_STATUS_H
#define KAPPARA_STATUS_H

enum { STATUS_CORES = 4, STATUS_THREADS = 64 };

struct status_thread {
	int    tid;
	int    kernel;			/* one of the kernel's own */
	int    idle;			/* stands for a CPU with nothing to do */
	char   state[8], name[32];	/* RUN, READY, BLOCK */
	double seconds;			/* CPU time used */
};

struct status {
	int    cores, threads;
	double busy[STATUS_CORES];	/* seconds that each core has worked */
	long   ram_kb, ram_free_kb;
	long   home_kb, home_free_kb;	/* 0: /home is not there */
	struct status_thread thread[STATUS_THREADS];
};

/* Each takes the text of one file, and returns 0 if it is not what it should be. */
int status_ps(struct status *s, const char *text);
int status_cpuload(struct status *s, const char *text);
int status_meminfo(struct status *s, const char *text);
int status_mounts(struct status *s, const char *text);

#endif
