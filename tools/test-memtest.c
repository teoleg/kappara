/*
 * tools/test-memtest.c -- the app's memory test, with small sizes on a PC  (`make check-memtest`)
 */
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <unistd.h>

#include "../ios/app/memtest.h"

#define CHECK(x) do { if (!(x)) { printf("check-memtest: no: %s\n", #x); exit(1); } } while (0)

static int files(const char *folder)
{
	DIR *d = opendir(folder);
	int n = 0;
	CHECK(d);
	while (readdir(d)) n++;
	closedir(d);
	return n - 2;
}

static void *stop_soon(void *t)
{
	usleep(400000);
	__atomic_store_n(&((struct memtest *)t)->stop, 1, __ATOMIC_RELAXED);
	return NULL;
}

int main(int argc, char **argv)
{
	char file[300];
	struct memtest t = { .mb = { 20, 30, 40 }, .seconds = 1, .pause = 1 };
	CHECK(argc == 2);
	snprintf(file, sizeof file, "%s/test", argv[1]);

	CHECK(memtest(&t, file) == 0);
	CHECK(t.runs == MEMTEST_RUNS && t.percent == 100 && files(argv[1]) == 0);
	for (int i = 0; i < t.runs; i++) {
		const struct memtest_run *r = &t.run[i];
		CHECK(r->mb == (i < 2 ? t.mb[i] : 40));
		CHECK(r->first > 0 && r->slowest > 0 && r->rounds > 0);
		CHECK(r->slowest >= 0.99 / r->rounds);	/* the slowest is not faster than the average */
	}
	CHECK(t.run[0].rounds > t.run[2].rounds);	/* half as much to read */

	t.stop = 0;
	t.seconds = 60;
	pthread_t p;
	CHECK(!pthread_create(&p, NULL, stop_soon, &t));
	CHECK(memtest(&t, file) == ECANCELED && files(argv[1]) == 0);
	pthread_join(p, NULL);

	t.stop = 0;
	CHECK(memtest(&t, "/no/such/folder/test") == ENOENT);
	/* No room for the file: that is said, and nothing is left. */
	const struct rlimit small = { 8 << 20, 8 << 20 };
	signal(SIGXFSZ, SIG_IGN);
	CHECK(!setrlimit(RLIMIT_FSIZE, &small));
	CHECK(memtest(&t, file) == EFBIG && t.runs == 0 && files(argv[1]) == 0);
	puts("check-memtest PASS");
	return 0;
}
