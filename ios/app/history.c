/*
 * ios/app/history.c -- the lines that went off the top of the screen, and other widths (history.h)
 */
#include "history.h"

#include <stdlib.h>
#include <string.h>

#include "../../uts/os/io/vt.c"		/* kappara's terminal, with the app's number of rows */

static int limit(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static void keep(struct history *h, const struct vt_cell *line)
{
	int at = (h->oldest + h->lines) % HISTORY_MAX;
	if (h->lines < HISTORY_MAX) h->lines++;
	else h->oldest = (h->oldest + 1) % HISTORY_MAX;
	memcpy(h->old[at], line, sizeof h->old[at]);
}

/* A line goes off the top.  What a program like vi has drawn is no text to keep. */
static void gone(struct vt *v, const struct vt_cell *line)
{
	if (!v->full) keep((struct history *)v, line);
}

static bool blank(struct vt_cell c)
{
	return c.ch == ' ' && c.bg == VT_COLOR_DEFAULT && !(c.flags & VT_FLAG_REVERSE);
}

/* Lay out all lines for another width.  Each is made of all its rows again, and divided anew. */
static bool lay_out(struct history *h, int cols, int rows)
{
	struct vt *v = &h->vt;
	const struct vt_cell empty = { .ch = ' ', .fg = VT_COLOR_DEFAULT, .bg = VT_COLOR_DEFAULT };
	int last = v->rows - 1, x = last;
	for (; last > v->row; last--) {
		for (x = 0; x < v->cols && blank(v->cells[last][x]); x++) { }
		if (x < v->cols) break;
	}
	const int n = h->lines + last + 1, top = h->lines;
	const int mark = top + limit(h->mark, -top, last), cursor = top + v->row;
	struct vt_cell (*was)[VT_COLS_MAX] = malloc((size_t)n * sizeof *was);
	if (!was) return false;
	for (int i = 0; i < n; i++) memcpy(was[i], history_line(h, i - top), sizeof *was);

	int all = 0, new_top = 0, new_mark = 0, new_cursor = 0;
	bool wrap = false;
	h->lines = h->oldest = 0;
	for (int i = 0, end; i < n; i = end) {
		for (end = i + 1; end < n && was[end - 1][v->cols - 1].flags & VT_FLAG_GOES_ON; end++) { }
		#define AT(k) was[i + (k) / v->cols][(k) % v->cols]
		int len = (end - i) * v->cols, make = 1;
		while (len && blank(AT(len - 1))) len--;
		/* What stands before the cursor stays, blanks too: the space after the shell's
		 * prompt, and one that was typed last.  history_prompt looks for that space. */
		const bool here = cursor >= i && cursor < end;
		const int at = here ? (cursor - i) * v->cols + v->col + v->wrap_pending : 0;
		if (len < at) len = at;
		if (len > cols) {
			/* A rule is only cut.  Its end would look odd alone in a row. */
			int k = 0;
			while (k < len && AT(k).ch == 0x2500) k++;
			if (k == len) len = cols;
			make = (len + cols - 1) / cols;
		}
		if (here) {
			wrap = v->wrap_pending && at % cols == 0;
			x = wrap ? cols - 1 : at % cols;
			new_cursor = all + at / cols - wrap;
			if (make <= new_cursor - all) make = new_cursor - all + 1;
		}
		#define NEW(j) all + limit(((j) - i) * v->cols / cols, 0, make - 1)
		if (top >= i && top < end) new_top = NEW(top);
		if (mark >= i && mark < end) new_mark = NEW(mark);
		for (int r = 0; r < make; r++) {
			struct vt_cell row[VT_COLS_MAX];
			for (int c = 0; c < VT_COLS_MAX; c++) {
				const int k = r * cols + c;
				row[c] = c < cols && k < len ? AT(k) : empty;
				row[c].flags &= ~(unsigned)VT_FLAG_GOES_ON;
			}
			if (r < make - 1) row[cols - 1].flags |= VT_FLAG_GOES_ON;
			keep(h, row);
		}
		all += make;
		#undef AT
		#undef NEW
	}
	free(was);

	/* The top row stays the top row, unless the cursor's would fall out at the end. */
	const int gone_for_ever = all - h->lines;
	int first = new_cursor - rows + 1;
	if (first < new_top) first = new_top;
	if (first < gone_for_ever) first = gone_for_ever;
	for (int y = 0; y < VT_ROWS_MAX; y++)
		for (int c = 0; c < VT_COLS_MAX; c++) v->cells[y][c] = empty;
	for (int y = 0; y < rows && first + y < all; y++)
		memcpy(v->cells[y], history_line(h, first + y - all), sizeof v->cells[y]);
	h->lines = first - gone_for_ever;
	h->mark  = limit(new_mark - first, -h->lines, 0);
	v->cols  = cols;
	v->rows  = rows;
	v->col   = x;
	v->row   = new_cursor - first;
	v->scroll_top   = 0;
	v->scroll_bot   = rows - 1;
	v->wrap_pending = wrap;
	vt_clamp_cursor(v);
	return true;
}

void history_resize(struct history *h, int cols, int rows)
{
	struct vt *v = &h->vt;
	cols = limit(cols, 2, VT_COLS_MAX);
	rows = limit(rows, 2, VT_ROWS_MAX);
	if (cols != v->cols && !v->full && lay_out(h, cols, rows)) return;
	const int off = v->row - (rows - 1);	/* so many go off the top: the cursor's line has to stay */
	vt_resize(v, cols, rows);
	if (off > 0) h->mark = limit(h->mark - off, -h->lines, 0);
}

const struct vt_cell *history_line(const struct history *h, int n)
{
	if (n >= 0) return h->vt.cells[n];
	return h->old[(h->oldest + h->lines + n) % HISTORY_MAX];
}

char *history_text(const struct history *h, int line, int x, int last_line, int last_x)
{
	const int cols = h->vt.cols;
	line      = limit(line, -h->lines, h->vt.rows - 1);
	last_line = limit(last_line, line, h->vt.rows - 1);
	char *s = malloc((size_t)(last_line - line + 1) * ((size_t)cols * 4 + 1) + 1);
	size_t n = 0;
	if (!s) return NULL;
	for (int y = line; y <= last_line; y++) {
		const struct vt_cell *c = history_line(h, y);
		int from = y == line ? limit(x, 0, cols - 1) : 0;
		int to   = y == last_line ? limit(last_x, 0, cols - 1) : cols - 1;
		int used = to;
		while (used >= from && c[used].ch == ' ') used--;
		for (int i = from; i <= used; i++) n += (size_t)vt_utf8(c[i].ch, s + n);
		if (y < last_line && !(c[cols - 1].flags & VT_FLAG_GOES_ON)) s[n++] = '\n';
	}
	s[n] = 0;
	return s;
}

int history_prompt(const struct history *h)
{
	static const char name[] = "kappara:/";
	const struct vt *v = &h->vt;
	int y = v->row, n = 0;
	bool empty = v->col == 0;
	for (int i = v->row; i < v->rows; i++)
		for (int x = 0; x < v->cols; x++) if (v->cells[i][x].ch > ' ') empty = false;
	if (empty) return -1;
	/* A long line goes on in the next one. */
	while (y > 0 && v->cells[y - 1][v->cols - 1].flags & VT_FLAG_GOES_ON) y--;
	#define AT(i) v->cells[y + (i) / v->cols][(i) % v->cols].ch
	const int end = (v->row - y) * v->cols + v->col + v->wrap_pending;
	for (; name[n]; n++) if (n >= end || AT(n) != (uint32_t)name[n]) return -2;
	while (n + 1 < end && !(AT(n) == '#' && AT(n + 1) == ' ')) n++;
	#undef AT
	return n + 1 < end ? end - n - 2 : -2;
}

struct history *history_new(int cols, int rows)
{
	struct history *h = calloc(1, sizeof *h);
	if (!h) abort();
	vt_init(&h->vt);
	h->vt.gone = gone;
	vt_resize(&h->vt, limit(cols, 2, VT_COLS_MAX), limit(rows, 2, VT_ROWS_MAX));
	return h;
}
