/*
 * ios/emu/model.c -- the device that computes the language model (ADR-0007)
 *
 * The host does the arithmetic, with the code that kappara would use, cmd/bigmodel.h.  What
 * a request means is in include/kappara/io/model_req.h.
 *
 * Every open /dev/model has a text of its own, but what the model keeps while it reads takes
 * 100 MB, so there is only one of that.  When another text has a turn, that one is read again.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "emu.h"

#pragma GCC diagnostic ignored "-Wunused-function"
#include "../../cmd/bigmodel.h"

#define TEXTS	32

static struct text {
	uint32_t id;			/* 0: free */
	int      n, token[MODEL_ROOM];
} texts[TEXTS];

static struct text *now;		/* whose tokens the model has read, */
static int          known;		/* and how many of them */
static struct model_speed speed;
static struct { double read_s, write_s; int read, wrote; } spent;	/* on the text `now` */
static int          after_next;		/* the program has just asked what comes next */
static int          busy;		/* computing right now */
static double       ended;		/* when it was last */
static int          last, n_last;	/* those that were read together at the end */
static float        kept[BIG_BATCH][BIG_DIM_MAX];	/* what big_after() needs of them */

static void read_some(int at, int n)
{
	big_read(now->token + at, n, at);
	for (int t = 0; t < n; t++) memcpy(kept[t], big_tok[t].x, big->dim * sizeof(float));
	last   = at;
	n_last = n;
}

/* Make sure that the model has read the first n tokens. */
static void read_up_to(struct text *t, int n)
{
	if (now != t) known = 0;
	now = t;
	while (known < n) {
		int k = n - known >= BIG_BATCH ? BIG_BATCH : 1;
		read_some(known, k);
		known += k;
	}
}

static struct text *text_of(uint32_t id)
{
	struct text *t = NULL;
	for (int i = 0; i < TEXTS; i++) {
		if (id && texts[i].id == id) return &texts[i];
		if (!texts[i].id && !t) t = &texts[i];
	}
	if (!id || !t) return NULL;
	t->id = id;
	t->n  = 0;
	if (now == t) now = NULL;
	return t;
}

static int number_in(int v, int n) { return v >= 0 && v < n; }

/* Take over what the file has read ahead. */
static int take_ahead(struct text *t, int number)
{
	if (!big->ahead || number < 0) return EINVAL;
	const char *p = (const char *)big + (size_t)big->ahead * 4096;
	for (int k; (k = *(const int *)p) != 0; number--) {
		const char *tokens = p + 4;
		p += (4 * ((size_t)k + 1) + 255) & ~(size_t)255;
		if (!number) {
			if (k > MODEL_ROOM) return EINVAL;
			big_ahead_copy((char *)(uintptr_t)p, k, 0);
			memcpy(t->token, tokens, 4 * (size_t)k);
			now    = t;
			t->n   = known = k;
			n_last = 0;
			return 0;
		}
		p += big_ahead_bytes(k);
	}
	return EINVAL;
}

static int answer(const struct model_req *r, struct model_ans *a)
{
	struct text *t = text_of(r->text);
	memset(a, 0, sizeof *a);
	if (!t) return EINVAL;
	switch (r->op) {
	case MODEL_HELLO:
		return 0;
	case MODEL_READ:
		if ((r->n != 1 && r->n != BIG_BATCH) || !number_in(r->at, t->n + 1)
		 || r->at + r->n > MODEL_ROOM) return EINVAL;
		for (int i = 0; i < r->n; i++)
			if (!number_in(r->token[i], (int)big->vocab)) return EINVAL;
		read_up_to(t, r->at);
		memcpy(t->token + r->at, r->token, 4 * (size_t)r->n);
		read_some(r->at, r->n);
		t->n = known = r->at + r->n;
		return 0;
	case MODEL_NEXT: {
		if (!number_in(r->at, t->n) || !number_in(r->n, (int)big->vocab)) return EINVAL;
		read_up_to(t, r->at + 1);
		if (!number_in(r->at - last, n_last)) read_some(r->at, 1);
		int i = r->at - last;
		big_n = n_last;
		memcpy(big_tok[i].x, kept[i], big->dim * sizeof(float));
		a->best = big_rate(i, r->n, &a->score, &a->wanted);
		return 0;
	}
	case MODEL_AHEAD:
		return take_ahead(t, r->n);
	case MODEL_CLOSE:
		if (now == t) now = NULL;
		t->id = 0;
		return 0;
	}
	return EINVAL;
}

static double seconds(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static const double rest = 0.5;	/* after so many seconds without a request it is idle */

/* Whoever writes asks for the next token and gives it back to be read; everything else is
 * reading.  Few tokens say little about the speed. */
int model_answer(const struct model_req *r, struct model_ans *a)
{
	const struct text *before = now;
	const double start = seconds();
	if (r->op == MODEL_READ || r->op == MODEL_NEXT) {
		const int does = r->op == MODEL_NEXT || (after_next && r->n == 1) ? NOW_WRITES : NOW_READS;
		if (speed.does != does || start - ended > rest) speed.tokens = 0;
		speed.does = does;
	}
	__atomic_store_n(&busy, 1, __ATOMIC_RELAXED);
	int error = answer(r, a);
	ended = seconds();
	__atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
	const double took = ended - start;
	if (!error && r->op == MODEL_READ) speed.tokens += r->n;
	if (now != before || r->op == MODEL_AHEAD) memset(&spent, 0, sizeof spent);
	if (error || (r->op != MODEL_READ && r->op != MODEL_NEXT)) return error;
	if (r->op == MODEL_NEXT || (after_next && r->n == 1)) {
		spent.write_s += took;
		spent.wrote   += r->op == MODEL_READ;
	} else {
		spent.read_s += took;
		spent.read   += r->n;
	}
	after_next = r->op == MODEL_NEXT;
	if (spent.read  >= 8) speed.read  = spent.read  / spent.read_s;
	if (spent.wrote >= 4) speed.write = spent.wrote / spent.write_s;
	return 0;
}

struct model_speed model_speed(void)
{
	const int now_busy = __atomic_load_n(&busy, __ATOMIC_ACQUIRE);
	struct model_speed s = speed;
	if (!now_busy && seconds() - ended > rest) s.does = NOW_IDLE;
	return s;
}

static void *helper(void *unused) { big_worker(); return unused; }

/* Map the file and start the helpers.  Returns 0 or -1. */
int model_open(const char *path)
{
	static const struct big_file *here;
	struct stat st;
	memset(texts, 0, sizeof texts);
	now = NULL;
	if (here) {
		machine.rom      = (const uint8_t *)here;
		machine.rom_size = here->size;
		return 0;
	}
	int fd = open(path, O_RDONLY);
	if (fd < 0 || fstat(fd, &st) < 0 || st.st_size < 4096) return -1;
	void *p = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_SHARED, fd, 0);
	close(fd);
	if (p == MAP_FAILED) return -1;
	const struct big_file *f = p;
	if (memcmp(f->magic, "KAPMODEL", 8) || f->size > (uint64_t)st.st_size) {
		errno = EINVAL;
		return -1;
	}
	big_open(f, MODEL_ROOM);
	if (pipe(big_pipe) < 0) return -1;
	for (int i = 0; i < BIG_WORKERS; i++) {
		pthread_t t;
		if (start_thread(&t, helper, NULL)) break;
		pthread_detach(t);
	}
	machine.rom      = p;
	machine.rom_size = f->size;
	here = f;
	return 0;
}
