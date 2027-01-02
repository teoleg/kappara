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
 * connection, and a second of ftrace can have a million lines of 48 bytes (ADR-0074).  The room
 * for it begins small and doubles, up to MONITOR_MOST. */
#define MONITOR_FIRST	4096
#define MONITOR_MOST	(1u << 26)

/* A virtio console.  kappara puts a buffer for the question into queue 0, and the answer, in
 * pieces, into queue 1.  The last piece is one 0 byte, and no other piece is that. */
static struct {
	char    ask[96];		/* empty: nothing to ask, or kappara has it */
	char   *text;			/* the answer so far */
	size_t  n, room;		/* its length, and the room that it has */
	bool    complete;
	unsigned pieces;		/* so many came: kappara still answers */
	unsigned late;			/* answers to come for which nobody waits any more */
} monitor;

/* One piece of an answer.  What does not fit is left out, but the end still ends the answer: else
 * the next question would get the rest of this one, and so on for ever. */
static void monitor_piece(const uint8_t *p, uint32_t len, bool last)
{
	while (monitor.n + len >= monitor.room && monitor.room < MONITOR_MOST) {
		char *more = realloc(monitor.text, monitor.room * 2);
		if (!more) break;
		monitor.text  = more;
		monitor.room *= 2;
	}
	if (last) {
		monitor.text[monitor.n] = 0;
		monitor.complete = true;
	} else if (monitor.n + len < monitor.room) {
		memcpy(monitor.text + monitor.n, p, len);
		monitor.n += len;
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
		const bool last = e.len == 1 && !*p;
		monitor.pieces++;
		if (monitor.late) monitor.late -= last;
		else if (monitor.text && !monitor.complete) monitor_piece(p, e.len, last);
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
	size_t n;
	return monitor_raw(what, &n);
}

/* It waits as long as something comes, every two seconds.  Else kappara has crashed, and "halt" comes behind this question.
 * Only a command of ftrace may take a minute once kappara has it: 48 MB are taken page by page, and a slow Mac needed more
 * than two seconds for that. */
#define STEP		2	/* seconds */
#define AT_WORK		30	/* steps */

void *monitor_raw(const char *what, size_t *n)
{
	static pthread_mutex_t turn = PTHREAD_MUTEX_INITIALIZER;
	const bool command = !strncmp(what, "ftrace ", 7);
	struct virtio *d = &slots[29];
	struct timespec until;
	char *text = NULL;
	pthread_mutex_lock(&turn);
	lock();
	if (machine.ncpus && !machine.stop && d->status & 4		/* the driver is there */
	 && (monitor.text = malloc(MONITOR_FIRST))) {
		unsigned pieces, silent = 0;
		snprintf(monitor.ask, sizeof monitor.ask, "%s\n", what);
		monitor.n        = 0;
		monitor.room     = MONITOR_FIRST;
		monitor.complete = false;
		monitor_notify(d, 0);
		do {
			pieces = monitor.pieces;
			clock_gettime(CLOCK_REALTIME, &until);
			until.tv_sec += STEP;
			while (!monitor.complete && !machine.stop
			    && !pthread_cond_timedwait(&answered, &machine.lock, &until)) { }
			silent = monitor.pieces == pieces ? silent + 1 : 0;
		} while (!monitor.complete && !machine.stop && silent < (command && !monitor.ask[0] ? AT_WORK : 1));
		text = monitor.text;		/* it may have moved as it grew */
		*n   = monitor.n;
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
