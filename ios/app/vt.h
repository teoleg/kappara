/*
 * ios/app/vt.h -- a terminal: bytes in, a screen of characters out
 *
 * It knows what kappara's programs send, and the usual rest of a VT100 with 16 colours.
 * Plain C without iOS, so that tools/test-vt.c can test it on a PC.
 *
 * When the screen gets another width, the lines are laid out again: what does not fit goes on in
 * the next row, and comes back when there is room.  Not while a program like vi has the whole
 * screen (CSI ? 1049 h): it draws everything again itself.
 */
#ifndef KAPPARA_VT_H
#define KAPPARA_VT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VT_COLS		132
#define VT_ROWS		100
#define VT_HISTORY	1000		/* lines that went off the top */

enum { VT_BOLD = 1, VT_INVERSE = 2, VT_UNDERLINE = 4 };
#define VT_DEFAULT	16		/* a colour: not one of the 16 */

struct cell {
	uint32_t ch;			/* Unicode; 0: never written */
	uint8_t  fg, bg, style;
	uint8_t  goes_on;		/* in the last column: the line goes on in the next row */
};

struct vt {
	int  cols, rows;
	int  x, y;			/* the cursor */
	bool cursor_on;
	int  history;			/* lines in it */
	int  mark;			/* a line to follow when the lines are laid out again */
	bool full;			/* a program has the whole screen */
	void (*reply)(const char *s);	/* the terminal's answer to a question, or NULL */

	/* private */
	bool wrap;			/* the last column is full: go on in the next line */
	int  top, bottom;		/* the lines that scroll */
	int  saved_x, saved_y;
	struct cell pen, saved_pen;
	int  state, args[8], n_args;
	bool question;
	uint32_t utf8;
	int  utf8_left;
	int  oldest;			/* where in `old` it starts */
	struct cell line[VT_ROWS][VT_COLS], old[VT_HISTORY][VT_COLS];
};

struct vt *vt_new(int cols, int rows);
void vt_write(struct vt *t, const uint8_t *s, size_t n);
void vt_resize(struct vt *t, int cols, int rows);

/* Line n of the screen; -1 is the last that went off the top, down to -t->history. */
const struct cell *vt_line(const struct vt *t, int n);

/* The text from one cell up to and with another, as UTF-8, which the caller frees.  Lines that
 * went on in the next row are put together again. */
char *vt_text(const struct vt *t, int line, int x, int last_line, int last_x);

/* Can a command be typed for the user?  How many letters stand after kappara's prompt already; -1 when
 * the line is empty and the last one: messages at the start push the prompt away; -2: no, some
 * program has the screen. */
int vt_prompt(const struct vt *t);

#endif
