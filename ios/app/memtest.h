/*
 * ios/app/memtest.h -- would a bigger model fit into this phone's memory?
 *
 * For each token a model reads all of its weights once, from a mapped file.  If iOS has
 * no room for them, it drops pages and reads them from the storage again and again.  This does
 * the same with a file of random bytes: read all of it, again and again, with as many threads as the model.
 *
 * Plain C, so that `make check-memtest` can test it on a PC.
 */
#ifndef KAPPARA_MEMTEST_H
#define KAPPARA_MEMTEST_H

enum { MEMTEST_SIZES = 3, MEMTEST_RUNS = MEMTEST_SIZES + 1 };

struct memtest_run {
	int    mb;			/* millions of bytes */
	double first;			/* seconds for the first round */
	double rounds;			/* a second, after the first one */
	double slowest;			/* seconds, of the rounds after the first one */
};

struct memtest {
	int mb[MEMTEST_SIZES];		/* what to try, the biggest one last */
	int seconds, pause;		/* for each size; and before the biggest is tried again */
	int stop;			/* set it to end the test early */
	int percent;			/* how far it is */
	int runs;			/* finished ones */
	struct memtest_run run[MEMTEST_RUNS];	/* the last one is after the pause */
};

/* Takes a file of the biggest size, which is gone afterwards, even if the app is stopped.
 * Returns 0 or an error number: ENOSPC, ECANCELED ... */
int memtest(struct memtest *t, const char *file);

#endif
