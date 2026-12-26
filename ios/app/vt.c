/*
 * ios/app/vt.c -- a terminal: bytes in, a screen of characters out (vt.h)
 */
#include "vt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { TEXT, ESCAPE, CSI, IGNORE_ONE, STRING, STRING_ESCAPE };

static int limit(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* An empty cell has the background of the pen. */
static void clear(struct vt *t, int y, int from, int to)
{
	struct cell empty = { .fg = VT_DEFAULT, .bg = t->pen.bg };
	for (int x = from; x < to; x++) t->line[y][x] = empty;
}

static void clear_lines(struct vt *t, int from, int to)
{
	for (int y = from; y < to; y++) clear(t, y, 0, VT_COLS);
}

static void keep(struct vt *t, const struct cell *line)
{
	int at = (t->oldest + t->history) % VT_HISTORY;
	if (t->history < VT_HISTORY) t->history++;
	else t->oldest = (t->oldest + 1) % VT_HISTORY;
	memcpy(t->old[at], line, sizeof t->old[at]);
}

/* Move the lines from..bottom up by n; empty ones come in below. */
static void up(struct vt *t, int from, int n, bool remember)
{
	n = limit(n, 0, t->bottom - from + 1);
	for (int i = 0; remember && !t->full && i < n; i++) keep(t, t->line[from + i]);
	memmove(t->line[from], t->line[from + n],
	        (size_t)(t->bottom - from + 1 - n) * sizeof t->line[0]);
	clear_lines(t, t->bottom + 1 - n, t->bottom + 1);
}

static void down(struct vt *t, int from, int n)
{
	n = limit(n, 0, t->bottom - from + 1);
	memmove(t->line[from + n], t->line[from],
	        (size_t)(t->bottom - from + 1 - n) * sizeof t->line[0]);
	clear_lines(t, from, from + n);
}

static void line_feed(struct vt *t)
{
	if (t->y == t->bottom) up(t, t->top, 1, t->top == 0);
	else if (t->y < t->rows - 1) t->y++;
	t->wrap = false;
}

static void go(struct vt *t, int x, int y)
{
	t->x = limit(x, 0, t->cols - 1);
	t->y = limit(y, 0, t->rows - 1);
	t->wrap = false;
}

static void put(struct vt *t, uint32_t ch)
{
	if (t->wrap) {
		t->line[t->y][t->x].goes_on = 1;
		t->x = 0;
		line_feed(t);
	}
	t->line[t->y][t->x] = t->pen;
	t->line[t->y][t->x].ch = ch;
	if (t->x < t->cols - 1) t->x++;
	else t->wrap = true;
}

static void reset_pen(struct vt *t)
{
	t->pen = (struct cell){ .fg = VT_DEFAULT, .bg = VT_DEFAULT };
}

static void set_pen(struct vt *t)
{
	for (int i = 0; i < t->n_args; i++) {
		int a = t->args[i];
		if (a == 0) reset_pen(t);
		else if (a == 1) t->pen.style |= VT_BOLD;
		else if (a == 4) t->pen.style |= VT_UNDERLINE;
		else if (a == 7) t->pen.style |= VT_INVERSE;
		else if (a == 22) t->pen.style &= ~VT_BOLD;
		else if (a == 24) t->pen.style &= ~VT_UNDERLINE;
		else if (a == 27) t->pen.style &= ~VT_INVERSE;
		else if (a >= 30 && a <= 37) t->pen.fg = (uint8_t)(a - 30);
		else if (a >= 40 && a <= 47) t->pen.bg = (uint8_t)(a - 40);
		else if (a >= 90 && a <= 97) t->pen.fg = (uint8_t)(a - 90 + 8);
		else if (a >= 100 && a <= 107) t->pen.bg = (uint8_t)(a - 100 + 8);
		else if (a == 39) t->pen.fg = VT_DEFAULT;
		else if (a == 49) t->pen.bg = VT_DEFAULT;
	}
}

static void answer(struct vt *t, const char *s) { if (t->reply) t->reply(s); }

static void control(struct vt *t, char c)
{
	int a = t->args[0], n = a > 0 ? a : 1, right = t->cols;
	char s[32];
	if (t->question) {
		if (a == 25 && (c == 'h' || c == 'l')) t->cursor_on = c == 'h';
		if (a == 1049 && (c == 'h' || c == 'l')) t->full = c == 'h';
		return;
	}
	switch (c) {
	case 'A': go(t, t->x, t->y - n); break;
	case 'B': case 'e': go(t, t->x, t->y + n); break;
	case 'C': case 'a': go(t, t->x + n, t->y); break;
	case 'D': go(t, t->x - n, t->y); break;
	case 'E': go(t, 0, t->y + n); break;
	case 'F': go(t, 0, t->y - n); break;
	case 'G': case '`': go(t, n - 1, t->y); break;
	case 'd': go(t, t->x, n - 1); break;
	case 'H': case 'f':
		go(t, (t->n_args > 1 && t->args[1] > 0 ? t->args[1] : 1) - 1, n - 1);
		break;
	case 'J':
		if (a == 0) { clear(t, t->y, t->x, VT_COLS); clear_lines(t, t->y + 1, t->rows); }
		if (a == 1) { clear_lines(t, 0, t->y); clear(t, t->y, 0, t->x + 1); }
		if (a >= 2) clear_lines(t, 0, t->rows);
		t->wrap = false;
		break;
	case 'K':
		clear(t, t->y, a ? 0 : t->x, a == 1 ? t->x + 1 : VT_COLS);
		t->wrap = false;
		break;
	case 'L': if (t->y >= t->top && t->y <= t->bottom) down(t, t->y, n); break;
	case 'M': if (t->y >= t->top && t->y <= t->bottom) up(t, t->y, n, false); break;
	case 'S': up(t, t->top, n, false); break;
	case 'T': down(t, t->top, n); break;
	case '@':
		n = limit(n, 0, right - t->x);
		memmove(&t->line[t->y][t->x + n], &t->line[t->y][t->x],
		        (size_t)(right - t->x - n) * sizeof(struct cell));
		clear(t, t->y, t->x, t->x + n);
		break;
	case 'P':
		n = limit(n, 0, right - t->x);
		memmove(&t->line[t->y][t->x], &t->line[t->y][t->x + n],
		        (size_t)(right - t->x - n) * sizeof(struct cell));
		clear(t, t->y, right - n, right);
		break;
	case 'X': clear(t, t->y, t->x, limit(t->x + n, 0, right)); break;
	case 'm': set_pen(t); break;
	case 'r': {
		int from = n - 1, to = t->n_args > 1 && t->args[1] > 0 ? t->args[1] - 1 : t->rows - 1;
		to = limit(to, 0, t->rows - 1);
		if (from >= to) break;
		t->top = from;
		t->bottom = to;
		go(t, 0, 0);
		break;
	}
	case 's': t->saved_x = t->x; t->saved_y = t->y; break;
	case 'u': go(t, t->saved_x, t->saved_y); break;
	case 'n':
		if (a == 5) answer(t, "\033[0n");
		if (a != 6) break;
		snprintf(s, sizeof s, "\033[%d;%dR", t->y + 1, t->x + 1);
		answer(t, s);
		break;
	case 'c': if (a == 0) answer(t, "\033[?6c"); break;
	}
}

static void reset(struct vt *t)
{
	reset_pen(t);
	t->saved_pen = t->pen;
	t->saved_x = t->saved_y = 0;
	t->top = 0;
	t->bottom = t->rows - 1;
	t->cursor_on = true;
	t->full = false;
	t->state = TEXT;
	t->utf8_left = 0;
	clear_lines(t, 0, VT_ROWS);
	go(t, 0, 0);
}

static void escape(struct vt *t, uint8_t c)
{
	t->state = TEXT;
	switch (c) {
	case '[':
		t->state = CSI;
		t->n_args = 1;
		memset(t->args, 0, sizeof t->args);
		t->question = false;
		break;
	case ']': case 'P': case '^': case '_': t->state = STRING; break;
	case '(': case ')': case '*': case '+': case '#': case '%': case ' ':
		t->state = IGNORE_ONE;
		break;
	case '7': t->saved_x = t->x; t->saved_y = t->y; t->saved_pen = t->pen; break;
	case '8': go(t, t->saved_x, t->saved_y); t->pen = t->saved_pen; break;
	case 'D': line_feed(t); break;
	case 'E': t->x = 0; line_feed(t); break;
	case 'M':
		if (t->y == t->top) down(t, t->top, 1);
		else go(t, t->x, t->y - 1);
		break;
	case 'c': reset(t); break;
	}
}

static void text(struct vt *t, uint8_t c)
{
	if (t->utf8_left && (c & 0xc0) == 0x80) {
		t->utf8 = t->utf8 << 6 | (c & 63);
		if (!--t->utf8_left) put(t, t->utf8);
		return;
	}
	if (t->utf8_left) { t->utf8_left = 0; put(t, 0xfffd); }
	if (c < 0x80) { put(t, c); return; }
	t->utf8_left = c >= 0xf0 && c < 0xf8 ? 3 : c >= 0xe0 && c < 0xf0 ? 2 : c >= 0xc2 && c < 0xe0;
	if (t->utf8_left) t->utf8 = c & (0x3fu >> t->utf8_left);
	else put(t, 0xfffd);
}

void vt_write(struct vt *t, const uint8_t *s, size_t n)
{
	for (; n; n--, s++) {
		uint8_t c = *s;
		if (t->state == STRING || t->state == STRING_ESCAPE) {
			/* A title or so: until BEL or ESC \ */
			bool end = c == 7 || (t->state == STRING_ESCAPE && c == '\\');
			t->state = end ? TEXT : c == 27 ? STRING_ESCAPE : STRING;
			continue;
		}
		if (c < 32) {			/* also in the middle of a sequence */
			if (c == 27) { t->state = ESCAPE; t->utf8_left = 0; }
			else if (c == 24 || c == 26) t->state = TEXT;
			else if (c == '\r') { t->x = 0; t->wrap = false; }
			else if (c >= 10 && c <= 12) line_feed(t);
			else if (c == '\b') go(t, t->x - 1, t->y);
			else if (c == '\t') go(t, (t->x | 7) + 1, t->y);
			continue;
		}
		switch (t->state) {
		case TEXT: if (c != 127) text(t, c); break;
		case ESCAPE: escape(t, c); break;
		case IGNORE_ONE: t->state = TEXT; break;
		case CSI:
			if (c >= '0' && c <= '9') {
				int *a = &t->args[t->n_args - 1];
				if (*a < 10000) *a = *a * 10 + c - '0';
			} else if (c == ';') {
				if (t->n_args < 8) t->args[t->n_args++] = 0;
			} else if (c >= '<' && c <= '?') {
				t->question = true;
			} else if (c >= '@') {
				t->state = TEXT;
				control(t, (char)c);
			}
			break;
		}
	}
}

static bool blank(struct cell c)
{
	return c.ch <= ' ' && c.bg == VT_DEFAULT && !(c.style & VT_INVERSE);
}

/* Lay out all lines for another width.  Each is made of all its rows again, and divided anew. */
static bool lay_out(struct vt *t, int cols, int rows)
{
	int last = t->rows - 1, x = last;
	for (; last > t->y; last--) {
		for (x = 0; x < t->cols && blank(t->line[last][x]); x++) { }
		if (x < t->cols) break;
	}
	const int n = t->history + last + 1, top = t->history;
	const int mark = top + limit(t->mark, -top, last), cursor = top + t->y;
	struct cell (*was)[VT_COLS] = malloc((size_t)n * sizeof *was);
	if (!was) return false;
	for (int i = 0; i < n; i++) memcpy(was[i], vt_line(t, i - top), sizeof *was);

	int all = 0, new_top = 0, new_mark = 0, new_cursor = 0;
	bool wrap = false;
	t->history = t->oldest = 0;
	for (int i = 0, end; i < n; i = end) {
		for (end = i + 1; end < n && was[end - 1][t->cols - 1].goes_on; end++) { }
		#define AT(k) was[i + (k) / t->cols][(k) % t->cols]
		int len = (end - i) * t->cols, make = 1;
		while (len && blank(AT(len - 1))) len--;
		/* What stands before the cursor stays, blanks too: the space after the shell's
		 * prompt, and one that was typed last.  vt_prompt looks for that space. */
		const bool here = cursor >= i && cursor < end;
		const int at = here ? (cursor - i) * t->cols + t->x + t->wrap : 0;
		if (len < at) len = at;
		if (len > cols) {
			/* A rule is only cut.  Its end would look odd alone in a row. */
			int k = 0;
			while (k < len && AT(k).ch == 0x2500) k++;
			if (k == len) len = cols;
			make = (len + cols - 1) / cols;
		}
		if (here) {
			wrap = t->wrap && at % cols == 0;
			x = wrap ? cols - 1 : at % cols;
			new_cursor = all + at / cols - wrap;
			if (make <= new_cursor - all) make = new_cursor - all + 1;
		}
		#define NEW(j) all + limit(((j) - i) * t->cols / cols, 0, make - 1)
		if (top >= i && top < end) new_top = NEW(top);
		if (mark >= i && mark < end) new_mark = NEW(mark);
		for (int r = 0; r < make; r++) {
			struct cell row[VT_COLS];
			for (int c = 0; c < VT_COLS; c++) {
				const int k = r * cols + c;
				row[c] = c < cols && k < len ? AT(k) : (struct cell){ .fg = VT_DEFAULT, .bg = VT_DEFAULT };
				row[c].goes_on = c == cols - 1 && r < make - 1;
			}
			keep(t, row);
		}
		all += make;
		#undef AT
		#undef NEW
	}
	free(was);

	/* The top row stays the top row, unless the cursor's would fall out at the end. */
	const int gone = all - t->history;
	int first = new_cursor - rows + 1;
	if (first < new_top) first = new_top;
	if (first < gone) first = gone;
	clear_lines(t, 0, VT_ROWS);
	for (int y = 0; y < rows && first + y < all; y++)
		memcpy(t->line[y], vt_line(t, first + y - all), sizeof t->line[y]);
	t->history = first - gone;
	t->mark    = limit(new_mark - first, -t->history, 0);
	t->cols    = cols;
	t->rows    = rows;
	go(t, x, new_cursor - first);
	t->wrap = wrap;
	return true;
}

void vt_resize(struct vt *t, int cols, int rows)
{
	cols = limit(cols, 2, VT_COLS);
	rows = limit(rows, 2, VT_ROWS);
	if (cols == t->cols && rows == t->rows) return;
	const struct cell pen = t->pen;		/* new places are empty, whatever comes next */
	reset_pen(t);
	const bool done = cols != t->cols && !t->full && lay_out(t, cols, rows);
	t->pen    = pen;
	t->top    = 0;
	t->bottom = rows - 1;
	if (done) return;
	int off = t->y - (rows - 1);		/* the cursor's line has to stay */
	if (off > 0) {
		t->bottom = t->rows - 1;
		up(t, 0, off, true);
		t->bottom = rows - 1;
		t->y -= off;
		t->mark = limit(t->mark - off, -t->history, 0);
	}
	/* What was below the new end may not come back. */
	for (int y = rows; y < t->rows; y++) clear_lines(t, y, y + 1);
	t->cols = cols;
	t->rows = rows;
	go(t, t->x, t->y);
}

const struct cell *vt_line(const struct vt *t, int n)
{
	if (n >= 0) return t->line[n];
	return t->old[(t->oldest + t->history + n) % VT_HISTORY];
}

static size_t put_utf8(char *s, uint32_t c)
{
	if (c < 0x80) { s[0] = (char)c; return 1; }
	int more = c < 0x800 ? 1 : c < 0x10000 ? 2 : 3;
	static const uint8_t first[] = { 0, 0xc0, 0xe0, 0xf0 };
	s[0] = (char)(first[more] | c >> 6 * more);
	for (int i = 1; i <= more; i++) s[i] = (char)(0x80 | (c >> 6 * (more - i) & 63));
	return (size_t)more + 1;
}

char *vt_text(const struct vt *t, int line, int x, int last_line, int last_x)
{
	line      = limit(line, -t->history, t->rows - 1);
	last_line = limit(last_line, line, t->rows - 1);
	char *s = malloc((size_t)(last_line - line + 1) * ((size_t)t->cols * 4 + 1) + 1);
	size_t n = 0;
	if (!s) return NULL;
	for (int y = line; y <= last_line; y++) {
		const struct cell *c = vt_line(t, y);
		int from = y == line ? limit(x, 0, t->cols - 1) : 0;
		int to   = y == last_line ? limit(last_x, 0, t->cols - 1) : t->cols - 1;
		int used = to;
		while (used >= from && (c[used].ch == 0 || c[used].ch == ' ')) used--;
		bool goes_on = c[t->cols - 1].goes_on;
		for (int i = from; i <= used; i++) n += put_utf8(s + n, c[i].ch ? c[i].ch : ' ');
		if (y < last_line && !goes_on) s[n++] = '\n';
	}
	s[n] = 0;
	return s;
}

int vt_prompt(const struct vt *t)
{
	static const char name[] = "kappara:/";
	int y = t->y, n = 0;
	bool empty = t->x == 0;
	for (int i = t->y; i < t->rows; i++)
		for (int x = 0; x < t->cols; x++) if (t->line[i][x].ch > ' ') empty = false;
	if (empty) return -1;
	/* A long line goes on in the next one. */
	while (y > 0 && t->line[y - 1][t->cols - 1].goes_on) y--;
	#define AT(i) t->line[y + (i) / t->cols][(i) % t->cols].ch
	const int end = (t->y - y) * t->cols + t->x + t->wrap;
	for (; name[n]; n++) if (n >= end || AT(n) != (uint32_t)name[n]) return -2;
	while (n + 1 < end && !(AT(n) == '#' && AT(n + 1) == ' ')) n++;
	#undef AT
	return n + 1 < end ? end - n - 2 : -2;
}

struct vt *vt_new(int cols, int rows)
{
	struct vt *t = calloc(1, sizeof *t);
	if (!t) abort();
	t->cols = limit(cols, 2, VT_COLS);
	t->rows = limit(rows, 2, VT_ROWS);
	reset(t);
	return t;
}
