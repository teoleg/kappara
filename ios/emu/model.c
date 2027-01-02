/*
 * ios/emu/model.c -- the device that computes the language model (ADR-0007)
 *
 * The host does the arithmetic, with the code that kappara would use, cmd/bigmodel.h.  What
 * a request means is in include/kappara/io/model_req.h.
 *
 * Every open /dev/model has a text of its own, but what the model keeps while it reads takes
 * 20 MB, so there is only one of that.  When another text has a turn, that one is read again.
 * So that this is rare, model_thread in dev/virtio_model.c stays with one text while that keeps asking
 * (ADR-0015).
 *
 * Only the weights are mapped, 1.2 GB.  What the file has for each of its 262144 tokens,
 * 1.8 GB more, stays on storage, and a token's part is read when the token comes (ADR-0014).
 * That may be a second file, since the app gets the model in two parts.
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
static struct model_history work;		/* the dashboard asks from another thread: work_lock */
static pthread_mutex_t work_lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t     piece_of;		/* the text that `piece` is about; 0: none goes on */
static struct model_piece piece;	/* what it cost so far */
static int          after_next;		/* the program has just asked what comes next */
static int          busy;		/* computing right now */
static double       ended;		/* when it was last */
static int          last, n_last;	/* those that were read together at the end */

static int          records_fd = -1;	/* what the file has for each token: where, */
static uint64_t     records_at;		/* and from which byte on */
static uint8_t     *record;		/* the one that was read last */
static int          unread;		/* storage did not give one */

/* The most likely tokens after one position of one text, while a program asks for them one
 * by one (MODEL_TOP).  Any other request forgets them. */
static struct {
	const struct text *of;		/* NULL: none */
	int     at;
	int32_t token[MODEL_LIKELY];
	float   score[MODEL_LIKELY];
} top;

static const uint8_t *record_from_storage(int token)
{
	const size_t n = big->record;
	if (pread(records_fd, record, n, (off_t)(records_at + (uint64_t)token * n)) != (ssize_t)n) {
		memset(record, 0, n);
		unread = 1;
	}
	return record;
}

static void read_some(int at, int n)
{
	big_read(now->token + at, n, at);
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
	if (top.of == t) top.of = NULL;
	return t;
}

static int number_in(int v, int n) { return v >= 0 && v < n; }

static int answer_one(const struct model_req *r, struct model_ans *a)
{
	struct text *t = text_of(r->text);
	memset(a, 0, sizeof *a);
	if (r->op != MODEL_TOP) top.of = NULL;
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
		a->best = big_rate(r->at - last, r->n, &a->score, &a->wanted);
		return 0;
	}
	case MODEL_CLOSE:
		if (now == t) now = NULL;
		t->id = 0;
		return 0;
	case MODEL_TOP:
		if (!number_in(r->at, t->n) || !number_in(r->n, MODEL_LIKELY)) return EINVAL;
		if (top.of != t || top.at != r->at) {		/* the first of them computes */
			read_up_to(t, r->at + 1);
			if (!number_in(r->at - last, n_last)) read_some(r->at, 1);
			big_top(r->at - last, top.token, top.score, MODEL_LIKELY);
			top.of = t;
			top.at = r->at;
		}
		a->best  = top.token[r->n];
		a->score = top.score[r->n];
		return 0;
	}
	return EINVAL;
}

/* What was computed from a token that storage did not give is of no use. */
static int answer(const struct model_req *r, struct model_ans *a)
{
	int error = answer_one(r, a);
	if (!unread) return error;
	unread = 0;
	now    = NULL;
	top.of = NULL;
	return EIO;
}

static double seconds(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static const double rest = 0.5;	/* after so many seconds without a request it is idle */

/* For the dashboard: this request, in all and for the text that it belongs to.  The text comes
 * into the list of answers with the first token that is written for it: one that the model only
 * reads, as for `test model`, is no answer. */
static void count_work(uint32_t text, int writes, int tokens, double took)
{
	pthread_mutex_lock(&work_lock);
	if (piece_of != text) {				/* another text */
		memset(&piece, 0, sizeof piece);
		piece_of = text;
	}
	if (writes && tokens && !piece.wrote) {		/* an answer begins */
		memmove(work.last + 1, work.last, (MODEL_PIECES - 1) * sizeof work.last[0]);
		work.pieces++;
	}
	work.seconds += took;
	if (writes) {
		work.wrote    += tokens;
		piece.wrote   += tokens;
		piece.write_s += took;
	} else {
		work.read    += tokens;
		piece.read   += tokens;
		piece.read_s += took;
	}
	if (piece.wrote) work.last[0] = piece;
	pthread_mutex_unlock(&work_lock);
}

struct model_history model_history(void)
{
	pthread_mutex_lock(&work_lock);
	const struct model_history w = work;
	pthread_mutex_unlock(&work_lock);
	return w;
}

/* Whoever writes asks for the next token and gives it back to be read; everything else is
 * reading.  Few tokens say little about the speed.  MODEL_TOP is in neither: it reads no
 * token and writes none. */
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
	if (now != before) memset(&spent, 0, sizeof spent);
	if (r->op == MODEL_CLOSE) {			/* the next text may get the same number */
		pthread_mutex_lock(&work_lock);
		if (piece_of == r->text) piece_of = 0;
		pthread_mutex_unlock(&work_lock);
	}
	if (error || (r->op != MODEL_READ && r->op != MODEL_NEXT)) return error;
	if (r->op == MODEL_NEXT || (after_next && r->n == 1)) {
		spent.write_s += took;
		spent.wrote   += r->op == MODEL_READ;
		count_work(r->text, 1, r->op == MODEL_READ, took);
	} else {
		spent.read_s += took;
		spent.read   += r->n;
		count_work(r->text, 0, r->n, took);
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

static int threads;			/* that compute: the one that asks, and the helpers */

const char *model_loops(int *on_threads)
{
	*on_threads = threads;
	return big_loops();
}

/* The file with what the model has for each token: the model's own file when that is whole,
 * else a second one, NAME.2.  Returns 0 or -1. */
static int open_records(const char *path, int fd, const struct big_file *f, uint64_t bytes)
{
	char second[1024];
	struct stat st;
	if (bytes >= f->size) {
		records_fd = dup(fd);
		records_at = f->records;
		return records_fd < 0 ? -1 : 0;
	}
	if ((size_t)snprintf(second, sizeof second, "%s.2", path) >= sizeof second) return -1;
	records_fd = open(second, O_RDONLY);
	records_at = 0;
	if (records_fd >= 0 && !fstat(records_fd, &st) && (uint64_t)st.st_size >= f->size - f->records)
		return 0;
	if (records_fd >= 0) close(records_fd);
	return -1;
}

/* Map the weights and start the helpers.  Returns 0 or -1. */
int model_open(const char *path)
{
	static const struct big_file *here;
	struct big_file head;
	struct stat st;
	memset(texts, 0, sizeof texts);
	now = NULL;
	pthread_mutex_lock(&work_lock);			/* kappara starts: its counts begin again */
	memset(&work, 0, sizeof work);
	piece_of = 0;
	pthread_mutex_unlock(&work_lock);
	if (here) {
		machine.rom      = (const uint8_t *)here;
		machine.rom_size = here->records;
		return 0;
	}
	int fd = open(path, O_RDONLY);
	if (fd < 0) return -1;
	if (fstat(fd, &st) < 0 || pread(fd, &head, sizeof head, 0) != (ssize_t)sizeof head
	 || memcmp(head.magic, "KAPMODEL", 8) || head.records < 4096 || head.records > head.size
	 || head.records > (uint64_t)st.st_size || !head.record
	 || open_records(path, fd, &head, (uint64_t)st.st_size) < 0) {
		close(fd);
		errno = EINVAL;
		return -1;
	}
	void *p = mmap(NULL, (size_t)head.records, PROT_READ, MAP_SHARED, fd, 0);
	close(fd);
	record = malloc(head.record);
	if (p == MAP_FAILED || !record) return -1;
	const struct big_file *f = p;
	big_record = record_from_storage;
	big_open(f, MODEL_ROOM);
	if (pipe(big_pipe) < 0) return -1;
	/* Never more threads than CPUs (ADR-0014): one too many halved the speed on an M1. */
	const long cpus = sysconf(_SC_NPROCESSORS_ONLN);
	threads = 1;
	for (int i = 0; i < BIG_WORKERS && i + 1 < cpus; i++) {
		pthread_t t;
		if (start_thread(&t, helper, NULL)) break;
		pthread_detach(t);
		threads++;
	}
	machine.rom      = p;
	machine.rom_size = f->records;	/* programs in kappara need the tables at its start */
	here = f;
	return 0;
}
