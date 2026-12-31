/*
 * ios/emu/dev/virtio_console.c -- how is kappara?  And how large is its window?
 *
 * The other half is uts/virt/virtio_console.c.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "dev.h"

pthread_cond_t answered = PTHREAD_COND_INITIALIZER;	/* see monitor_ask */
/* An answer of kappara has no fixed length: the list of open streams grows with every
 * connection.  The room for it begins small and doubles, up to MONITOR_MOST. */
#define MONITOR_FIRST	4096
#define MONITOR_MOST	(1u << 20)

/* A virtio console.  kappara puts a buffer for the question into queue 0, and the answer, in
 * pieces and with a 0 at the end, into queue 1. */
static struct {
	char    ask[32];		/* empty: nothing to ask, or kappara has it */
	char   *text;			/* the answer so far */
	size_t  n, room;		/* its length, and the room that it has */
	bool    complete;
	unsigned late;			/* answers to come for which nobody waits any more */
} monitor;

/* One byte of an answer; a 0 ends it.  What does not fit is left out, but the end still ends
 * the answer: else the next question would get the rest of this one, and so on for ever. */
static void monitor_byte(uint8_t c)
{
	if (monitor.n + 1 >= monitor.room && monitor.room < MONITOR_MOST) {
		char *more = realloc(monitor.text, monitor.room * 2);
		if (more) {
			monitor.text  = more;
			monitor.room *= 2;
		}
	}
	if (!c) {
		monitor.text[monitor.n] = 0;
		monitor.complete = true;
	} else if (monitor.n + 1 < monitor.room) {
		monitor.text[monitor.n++] = (char)c;
	}
}

static void monitor_notify(struct virtio *d, unsigned which)
{
	struct queue *q = &d->q[which];
	struct desc e;
	uint8_t *p;
	int first;
	if (which == 0) {
		size_t n = strlen(monitor.ask);
		if (!n || !q->ready || (first = next_request(q)) < 0) return;
		if (!get_desc(q, (unsigned)first, &e) || e.len < n || !(p = dma(e.addr, n))) return;
		memcpy(p, monitor.ask, n);
		monitor.ask[0] = 0;
		request_done(d, q, (unsigned)first, (uint32_t)n);
		return;
	}
	while ((first = next_request(q)) >= 0) {
		if (!get_desc(q, (unsigned)first, &e) || !(p = dma(e.addr, e.len))) return;
		for (uint32_t i = 0; i < e.len; i++) {
			if (monitor.late) {
				monitor.late -= !p[i];
			} else if (monitor.text && !monitor.complete) {
				monitor_byte(p[i]);
			}
		}
		if (monitor.complete) pthread_cond_broadcast(&answered);
		request_done(d, q, (unsigned)first, 0);
	}
}

/* The size of the window belongs to the same device. */
static uint16_t window[2];		/* columns and rows; 0: not known */

void monitor_start(void)
{
	/* Somebody may still wait for an answer of the machine before: the room is theirs to free. */
	char *text = monitor.text;
	const size_t room = monitor.room;
	memset(&monitor, 0, sizeof monitor);
	monitor.text = text;
	monitor.room = room;
	struct virtio *d = &slots[29];
	d->id       = 3;
	d->features = 1UL << 32 | 1UL << 0;	/* VERSION_1, SIZE */
	d->notify   = monitor_notify;
	memcpy(d->config, window, sizeof window);
}

void window_size(unsigned cols, unsigned rows)
{
	struct virtio *d = &slots[29];
	const uint16_t size[2] = { (uint16_t)cols, (uint16_t)rows };
	lock();
	if (memcmp(size, window, sizeof size)) {
		memcpy(window, size, sizeof size);
		memcpy(d->config, size, sizeof size);
		if (machine.ncpus && d->status & 4) {	/* the driver is there */
			d->interrupt |= 2;
			set_level(d->intid, true);
		}
	}
	unlock();
}

char *monitor_ask(const char *what)
{
	static pthread_mutex_t turn = PTHREAD_MUTEX_INITIALIZER;
	struct virtio *d = &slots[29];
	struct timespec until;
	char *text = NULL;
	pthread_mutex_lock(&turn);
	lock();
	if (machine.ncpus && !machine.stop && d->status & 4		/* the driver is there */
	 && (monitor.text = malloc(MONITOR_FIRST))) {
		clock_gettime(CLOCK_REALTIME, &until);
		until.tv_sec += 2;
		snprintf(monitor.ask, sizeof monitor.ask, "%s\n", what);
		monitor.n        = 0;
		monitor.room     = MONITOR_FIRST;
		monitor.complete = false;
		monitor_notify(d, 0);
		while (!monitor.complete && !machine.stop
		    && !pthread_cond_timedwait(&answered, &machine.lock, &until)) { }
		text = monitor.text;		/* it may have moved as it grew */
		if (!monitor.complete) {
			if (!monitor.ask[0]) monitor.late++;
			monitor.ask[0] = 0;
			free(text);
			text = NULL;
		}
		monitor.text = NULL;
	}
	if (!strcmp(what, "halt")) stop_locked();	/* it did not do it itself */
	unlock();
	pthread_mutex_unlock(&turn);
	return text;
}
