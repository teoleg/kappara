/*
 * ios/emu/dev/virtio_model.c -- the language model as a device (ADR-0007)
 *
 * The other half is uts/virt/virtio_model.c.  ../model.c computes the answers.
 */
#include <errno.h>
#include <string.h>
#include <time.h>

#include "../../../include/kappara/io/model_req.h"
#include "dev.h"

pthread_cond_t model_work = PTHREAD_COND_INITIALIZER;
static pthread_t model_runs;

static void model_notify(struct virtio *d, unsigned which)
{
	(void)d;
	(void)which;
	pthread_cond_signal(&model_work);
}

/* One request after the other, on a thread of its own: each takes milliseconds.
 *
 * Every program has a text of its own, but what the model keeps while it reads is there once:
 * a change from one text to another reads the whole text again (model.c).  So the machine stays
 * with one text as long as that keeps asking, and a request for another text waits here.  The
 * turn goes on when the text has not asked for TURN_NS, or when its program has closed the file;
 * then the request that has waited longest has it (ADR-0015). */
#define HOLD	128			/* requests that can wait: half of the largest queue */
#define TURN_NS	250000000ULL

/* A request that waits.  The driver resets the device only when kappara starts, and then none
 * waits. */
struct held {
	unsigned         first;		/* its descriptor */
	struct model_req r;
	uint8_t         *answer;	/* where the kernel wants it */
};

static uint64_t host_ns(void) { return host_ticks() * 16; }

static void model_done(struct virtio *d, struct queue *q, const struct held *h,
		       struct model_ans *a, int error)
{
	a->error = error;
	memcpy(h->answer, a, sizeof *a);
	request_done(d, q, h->first, sizeof *a);
}

/* The requests that have come go behind those that wait.  One that computes nothing does not
 * wait.  A close first ends what waits for its own text: that program is gone, and the kernel
 * wants an answer for each request all the same. */
static unsigned model_take(struct virtio *d, struct queue *q, struct held *held, unsigned n,
			   uint32_t *turn)
{
	int first;
	while (q->ready && (first = next_request(q)) >= 0) {
		struct held h = { .first = (unsigned)first };
		struct model_ans a;
		struct desc e;
		uint8_t *p;
		if (!get_desc(q, h.first, &e) || e.len < sizeof h.r || !(e.flags & DESC_NEXT)
		 || !(p = dma(e.addr, sizeof h.r))) continue;
		memcpy(&h.r, p, sizeof h.r);
		if (!get_desc(q, e.next, &e) || e.len < sizeof a || !(e.flags & DESC_WRITE)
		 || !(h.answer = dma(e.addr, sizeof a))) continue;
		memset(&a, 0, sizeof a);
		if (h.r.op == MODEL_CLOSE) {
			unsigned kept = 0;
			for (unsigned i = 0; i < n; i++) {
				if (held[i].r.text == h.r.text) model_done(d, q, &held[i], &a, ECANCELED);
				else held[kept++] = held[i];
			}
			n = kept;
			if (*turn == h.r.text) *turn = 0;
		}
		if (h.r.op == MODEL_HELLO || h.r.op == MODEL_CLOSE)
			model_done(d, q, &h, &a, model_answer(&h.r, &a));
		else if (n == HOLD)
			model_done(d, q, &h, &a, EBUSY);
		else
			held[n++] = h;
	}
	return n;
}

static void *model_thread(void *arg)
{
	struct virtio *d = arg;
	struct queue *q = &d->q[0];
	static struct held held[HOLD];	/* the oldest first */
	unsigned n = 0;
	uint32_t turn = 0;		/* the text that the machine stays with; 0: none */
	uint64_t asked = 0;		/* when that one got its last answer */
	lock();
	while (!machine.stop) {
		n = model_take(d, q, held, n, &turn);
		unsigned i = 0;
		while (i < n && held[i].r.text != turn) i++;
		if (i == n && n) {		/* only other texts wait: is it their turn yet? */
			const uint64_t quiet = host_ns() - asked;
			if (turn && quiet < TURN_NS) {
				struct timespec t;
				clock_gettime(CLOCK_REALTIME, &t);
				t.tv_nsec += (long)(TURN_NS - quiet);
				if (t.tv_nsec >= 1000000000) { t.tv_nsec -= 1000000000; t.tv_sec++; }
				pthread_cond_timedwait(&model_work, &machine.lock, &t);
				continue;
			}
			i = 0;
			turn = held[0].r.text;
		}
		if (i == n) {
			pthread_cond_wait(&model_work, &machine.lock);
			continue;
		}
		const struct held h = held[i];
		memmove(held + i, held + i + 1, (n - i - 1) * sizeof *held);
		n--;
		unlock();
		struct model_ans a;
		int error = model_answer(&h.r, &a);
		lock();
		model_done(d, q, &h, &a, error);
		asked = host_ns();
	}
	unlock();
	return NULL;
}

void model_start(void)
{
	struct virtio *d = &slots[30];
	d->id       = VIRTIO_DEV_MODEL;
	d->features = 1UL << 32;
	d->notify   = model_notify;
	memcpy(d->config, &machine.rom_size, 8);
	start_thread(&model_runs, model_thread, d);
}

void model_stop(void) { pthread_join(model_runs, NULL); }
