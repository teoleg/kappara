/*
 * ios/app/memtest.c -- would a bigger model fit into this phone's memory?
 */
#include "memtest.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

enum { THREADS = 4, MB = 1000000, PIECE = 4 << 20, WORDS = PIECE / 8 };

/* One run.  Whoever is free takes the next piece; after the last one comes the first again. */
struct job {
	struct memtest *t;
	const uint64_t *map;
	long     pieces, next;		/* in one round; the next one to take */
	double   start, end;		/* end: 0 until the first round is over */
	double   round_at;		/* when the last round began */
	struct memtest_run run;
	uint64_t sum;			/* so that the compiler does not leave the reading out */
	pthread_mutex_t lock;
};

static double seconds(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static int stopped(const struct memtest *t) { return __atomic_load_n(&t->stop, __ATOMIC_RELAXED); }

/* The number of the next piece, or -1.  Notes when rounds begin.  It ends with a whole round, and
 * not before the second one. */
static long take(struct job *j)
{
	pthread_mutex_lock(&j->lock);
	const long n = j->next;
	if (n && n % j->pieces == 0) {
		const double now = seconds(), took = now - j->round_at;
		const long rounds = n / j->pieces - 1;
		j->round_at = now;
		if (!rounds) {
			j->run.first = took;
			j->start = now;
			j->end   = now + j->t->seconds;
		} else {
			j->run.rounds = (double)rounds / (now - j->start);
			if (took > j->run.slowest) j->run.slowest = took;
			if (now >= j->end) {
				pthread_mutex_unlock(&j->lock);
				return -1;
			}
		}
	}
	j->next++;
	pthread_mutex_unlock(&j->lock);
	return n % j->pieces;
}

static void *reader(void *arg)
{
	struct job *j = arg;
	uint64_t sum = 0;
	for (long n; !stopped(j->t) && (n = take(j)) >= 0; ) {
		const uint64_t *p = j->map + n * WORDS;
		for (int i = 0; i < WORDS; i++) sum += p[i];
	}
	__atomic_fetch_add(&j->sum, sum, __ATOMIC_RELAXED);
	return NULL;
}

static int read_again_and_again(struct memtest *t, const uint64_t *map, int mb)
{
	struct job j = { .t = t, .map = map, .pieces = (long)mb * MB / PIECE, .run.mb = mb };
	pthread_t thread[THREADS];
	int n = 0;
	pthread_mutex_init(&j.lock, NULL);
	j.round_at = seconds();
	while (n < THREADS && !pthread_create(&thread[n], NULL, reader, &j)) n++;
	for (int i = 0; i < n; i++) pthread_join(thread[i], NULL);
	pthread_mutex_destroy(&j.lock);
	if (stopped(t)) return ECANCELED;
	if (!n) return EAGAIN;
	t->run[t->runs] = j.run;
	__atomic_store_n(&t->runs, t->runs + 1, __ATOMIC_RELEASE);
	return 0;
}

static void done(struct memtest *t, int percent) { __atomic_store_n(&t->percent, percent, __ATOMIC_RELAXED); }

/* Random bytes, each piece different, past the memory of the system if it can be. */
static int fill(struct memtest *t, int fd, long pieces)
{
	uint64_t *b = malloc(PIECE), x = 88172645463325252u;
	int error = b ? 0 : ENOMEM;
#ifdef __APPLE__
	fcntl(fd, F_NOCACHE, 1);
#endif
	for (long n = 0; n < pieces && !error; n++) {
		for (int i = 0; i < WORDS; i++) {
			x ^= x << 13;
			x ^= x >> 7;
			x ^= x << 17;
			b[i] = x;
		}
		for (size_t at = 0; at < PIECE && !error; ) {
			ssize_t k = write(fd, (char *)b + at, PIECE - at);
			if (k > 0) at += (size_t)k;
			else if (k == 0 || errno != EINTR) error = k ? errno : ENOSPC;
		}
		if (stopped(t)) error = ECANCELED;
		done(t, (int)(30 * (n + 1) / pieces));
	}
	free(b);
	return error;
}

int memtest(struct memtest *t, const char *file)
{
	const int  most   = t->mb[MEMTEST_SIZES - 1];
	const long pieces = (long)most * MB / PIECE;
	t->runs = 0;
	done(t, 0);
	int fd = open(file, O_RDWR | O_CREAT | O_TRUNC, 0600);
	if (fd < 0) return errno;
	unlink(file);			/* now it goes away with the app, whatever happens */
	int error = fill(t, fd, pieces);
	void *map = MAP_FAILED;
	if (!error) {
		map = mmap(NULL, (size_t)pieces * PIECE, PROT_READ, MAP_SHARED, fd, 0);
		if (map == MAP_FAILED) error = errno;
	}
	close(fd);
	for (int i = 0; i < MEMTEST_SIZES && !error; i++) {
		error = read_again_and_again(t, map, t->mb[i]);
		done(t, 30 + 15 * (i + 1));
	}
	/* Between two questions nobody reads the model.  Is it still there? */
	for (int i = 0; i < 10 * t->pause && !error; i++) {
		usleep(100000);
		if (stopped(t)) error = ECANCELED;
		done(t, 75 + 15 * (i + 1) / (10 * t->pause));
	}
	if (!error) error = read_again_and_again(t, map, most);
	if (map != MAP_FAILED) munmap(map, (size_t)pieces * PIECE);
	done(t, 100);
	return error;
}
