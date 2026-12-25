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

int model_answer(const struct model_req *r, struct model_ans *a)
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

static void *helper(void *unused) { big_worker(); return unused; }

/* Map the file and start the helpers.  Returns 0 or -1. */
int model_open(const char *path)
{
	struct stat st;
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
		if (pthread_create(&t, NULL, helper, NULL)) break;
		pthread_detach(t);
	}
	machine.rom      = p;
	machine.rom_size = f->size;
	return 0;
}
