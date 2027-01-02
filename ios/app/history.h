/*
 * ios/app/history.h -- the screen, the lines that went off its top, and the text to copy
 *
 * The screen is made by kappara's own terminal, uts/os/io/vt.c (ADR-0042).  Here is what only an
 * app needs.  Plain C without iOS, so that tools/test-vt.c can test it on a PC.
 *
 * When the screen gets another width, the lines are laid out again: what does not fit goes on in
 * the next row, and comes back when there is room.  Not while a program like vi has the whole
 * screen (CSI ? 1049 h): it draws everything again itself.
 */
#ifndef KAPPARA_HISTORY_H
#define KAPPARA_HISTORY_H

#include <stdbool.h>

#define VT_ROWS_MAX	100		/* small letters, phone upright; the kernel has 60 */
#include "kappara/io/vt.h"

#define HISTORY_MAX	1000		/* lines */

struct history {
	struct vt vt;			/* the screen; first, because its hooks get no more than this */
	int  lines;			/* how many went off the top and are kept */
	int  mark;			/* a line to follow when the lines are laid out again */
	int  oldest;			/* private: where in `old` they start */
	struct vt_cell old[HISTORY_MAX][VT_COLS_MAX];
};

struct history *history_new(int cols, int rows);
void history_resize(struct history *h, int cols, int rows);

/* Line n of the screen; -1 is the last that went off the top, down to -h->lines. */
const struct vt_cell *history_line(const struct history *h, int n);

/* The text from one cell up to and with another, as UTF-8, which the caller frees.  Lines that
 * went on in the next row are put together again. */
char *history_text(const struct history *h, int line, int x, int last_line, int last_x);

/* Can a command be typed for the user?  How many letters stand after kappara's prompt already; -1 when
 * the line is empty and the last one: messages at the start push the prompt away; -2: no, some
 * program has the screen. */
int history_prompt(const struct history *h);

#endif
