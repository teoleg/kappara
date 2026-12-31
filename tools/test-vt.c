/*
 * tools/test-vt.c -- the terminal of the iPhone app, on a PC (make check-vt)
 *
 * That is kappara's own, uts/os/io/vt.c, with ios/app/history.c.  The kernel tests the first of them
 * by itself too, at every start (uts/os/io/vt_test.c).
 *
 *     test-vt                      test it
 *     test-vt COLS ROWS < bytes    show what the screen looks like after these bytes
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../ios/app/dots.h"
#include "../ios/app/history.h"

static struct history *h;
static struct vt *t;			/* the screen in it */
static char answer[64];
static void hear(struct vt *v, const char *s) { (void)v; snprintf(answer, sizeof answer, "%s", s); }

static void new_one(int cols, int rows)
{
	free(h);
	h = history_new(cols, rows);
	t = &h->vt;
}

static const char *line(int n)
{
	static char s[VT_COLS_MAX * 4 + 1];
	int len = 0, end = 0;
	const struct vt_cell *c = history_line(h, n);
	for (int x = 0; x < t->cols; x++) {
		len += vt_utf8(c[x].ch, s + len);
		if (c[x].ch != ' ') end = len;
	}
	s[end] = 0;
	return s;
}

static void more(const char *in) { vt_feed_bytes(t, (const uint8_t *)in, strlen(in)); }

static void see(const char *what, const char *in, int row, const char *want, int x, int y)
{
	new_one(10, 4);
	t->answer = hear;
	more(in);
	if (!strcmp(line(row), want) && t->col == x && t->row == y) return;
	printf("test-vt: %s: line %d is '%s' and not '%s', the cursor is at %d,%d and not %d,%d\n",
	       what, row, line(row), want, t->col, t->row, x, y);
	exit(1);
}

static void check(const char *what, int ok)
{
	if (ok) return;
	printf("test-vt: %s\n", what);
	exit(1);
}

static void sign(uint32_t c, const char *what, int ok)
{
	char s[80];
	snprintf(s, sizeof s, "the sign %04x %s", (unsigned)c, what);
	check(s, ok);
}

/* The signs of the green look.  All that a keyboard has are made of dots, inside the cell, and no two look
 * the same.  The signs of a frame go on in the next cell at the same rows and columns. */
static void dots(void)
{
	struct dots p[DOTS_MAX], q[DOTS_MAX];
	for (uint32_t c = '!'; c <= '~'; c++) {
		for (int bold = 1; bold >= 0; bold--) {
			const int n = dots_of(c, bold, p);
			sign(c, "has no dots", n > 0 && n <= DOTS_MAX);
			for (int i = 0; i < n; i++)
				sign(c, "leaves its cell", p[i].x > 0 && p[i].y > 0 && p[i].w > 0 && p[i].h > 0
				     && p[i].x + p[i].w < 1 && p[i].y + p[i].h < 1);
		}
		const int n = dots_of(c, false, p);
		for (uint32_t d = '!'; d < c; d++)
			sign(c, "looks like another", dots_of(d, false, q) != n || memcmp(p, q, (size_t)n * sizeof *p));
	}

	/* The rows that reach the left and the right edge, and the columns at the top and at the bottom. */
	static const struct { uint32_t sign; unsigned left, right, top, bottom; } frame[] = {
		{ 0x2500, 0x10, 0x10, 0, 0 },		/* the line of man and tellme */
		{ 0x2502, 0, 0, 0x04, 0x04 },		/* and thin frames */
		{ 0x250c, 0, 0x10, 0, 0x04 },
		{ 0x2510, 0x10, 0, 0, 0x04 },
		{ 0x2514, 0, 0x10, 0x04, 0 },
		{ 0x2518, 0x10, 0, 0x04, 0 },
		{ 0x251c, 0, 0x10, 0x04, 0x04 },
		{ 0x2524, 0x10, 0, 0x04, 0x04 },
		{ 0x252c, 0x10, 0x10, 0, 0x04 },
		{ 0x2534, 0x10, 0x10, 0x04, 0 },
		{ 0x253c, 0x10, 0x10, 0x04, 0x04 },
		{ 0x2550, 0x48, 0x48, 0, 0 },		/* the double lines of kc */
		{ 0x2551, 0, 0, 0x12, 0x12 },
		{ 0x2554, 0, 0x48, 0, 0x12 },		/* its corners */
		{ 0x2557, 0x48, 0, 0, 0x12 },
		{ 0x255a, 0, 0x48, 0x12, 0 },
		{ 0x255d, 0x48, 0, 0x12, 0 },
		{ 0x2566, 0x48, 0x48, 0, 0x12 },	/* where three lines meet */
		{ 0x2569, 0x48, 0x48, 0x12, 0 },
	};
	for (size_t f = 0; f < sizeof frame / sizeof frame[0]; f++) {
		unsigned left = 0, right = 0, top = 0, bottom = 0;
		const int n = dots_of(frame[f].sign, false, p);
		for (int i = 0; i < n; i++) {
			const int row = (int)(p[i].y * 10), from = (int)(p[i].x * 6 + 0.5f), wide = (int)(p[i].w * 6 + 0.5f);
			if (from == 0) left |= 1u << row;
			if (from + wide == 6) right |= 1u << row;
			if (row == 0) top |= ((1u << wide) - 1) << from;
			if (row == 9) bottom |= ((1u << wide) - 1) << from;
			sign(frame[f].sign, "leaves its cell", p[i].x >= 0 && p[i].x + p[i].w < 1.0001f
			     && p[i].y > 0 && p[i].y + p[i].h < 1);
		}
		sign(frame[f].sign, "does not meet the next", left == frame[f].left && right == frame[f].right
		     && top == frame[f].top && bottom == frame[f].bottom);
	}

	static const uint32_t none[] = { 0, '\n', 0x1f, ' ', 0x7f, 0x80, 0xe9, 0x2019, 0x2503, 0x10ffff };
	for (size_t i = 0; i < sizeof none / sizeof none[0]; i++)
		sign(none[i], "has dots", !dots_of(none[i], false, p));
}

int main(int argc, char **argv)
{
	if (argc == 3) {
		uint8_t b[4096];
		size_t n;
		new_one(atoi(argv[1]), atoi(argv[2]));
		while ((n = fread(b, 1, sizeof b, stdin))) vt_feed_bytes(t, b, n);
		for (int y = 0; y < t->rows; y++) printf("%2d|%s\n", y, line(y));
		printf("cursor %d,%d, %d lines above\n", t->col, t->row, h->lines);
		return 0;
	}
	see("text", "hello\r\nyou", 1, "you", 3, 1);
	see("line feed alone", "ab\nc", 1, "  c", 3, 1);
	see("a full line does not wrap yet", "0123456789", 0, "0123456789", 9, 0);
	see("but with one more", "0123456789a", 1, "a", 1, 1);
	see("a full line and a new line", "0123456789\r\nb", 1, "b", 1, 1);
	see("scrolling", "a\r\nb\r\nc\r\nd\r\ne", 0, "b", 1, 3);
	see("what scrolled off", "a\r\nb\r\nc\r\nd\r\ne", -1, "a", 1, 3);
	see("tellme's thinking", "Counting..\r\033[KTo", 0, "To", 2, 0);
	see("moving", "\033[2;3Hx\033[Ay", 0, "   y", 4, 0);
	see("moving too far", "\033[99;99H\033[5Bx\033[99Dy", 3, "y        x", 1, 3);
	see("clear to the end", "abcdef\033[4G\033[K", 0, "abc", 3, 0);
	see("clear all", "abc\033[2J\033[H", 0, "", 0, 0);
	see("backspace", "ab\b \b", 0, "a", 1, 0);
	see("tab", "a\tb", 0, "a       b", 9, 0);
	see("insert and delete", "abcdef\033[2G\033[2@\033[5G\033[P", 0, "a  bdef", 4, 0);
	see("delete a line", "a\r\nb\r\nc\033[2;1H\033[M", 1, "c", 0, 1);
	see("insert a line", "a\r\nb\033[1;1H\033[L", 1, "a", 0, 0);
	see("a region that scrolls", "\033[2;3r\033[1;1Ha\r\nb\r\nc\r\nd", 1, "c", 1, 2);
	see("the line above it stays", "\033[2;3r\033[1;1Ha\r\nb\r\nc\r\nd", 0, "a", 1, 2);
	see("letters that are not ASCII", "\xe2\x94\x80\xc3\xa4z", 0, "\xe2\x94\x80\xc3\xa4z", 3, 0);
	see("one of four bytes", "\xf0\x9f\x98\x80z", 0, "\xf0\x9f\x98\x80z", 2, 0);
	see("half a letter", "\xe2\x94z", 0, "\xef\xbf\xbdz", 2, 0);
	see("a title", "\033]0;kappara\007x\033]2;y\033\\z", 0, "xz", 2, 0);
	see("an unknown sequence", "\033[?2004h\033[>4;1mx\033(By", 0, "xy", 2, 0);
	see("save and restore", "ab\0337cd\0338x", 0, "abxd", 3, 0);
	see("a reset", "abc\033[7m\033cd", 0, "d", 1, 0);

	see("colours", "\033[1;97;44ma\033[0;7mb\033[mc", 0, "abc", 3, 0);
	const struct vt_cell *c = history_line(h, 0);
	check("bold white on blue", c[0].fg == 15 && c[0].bg == 4 && c[0].flags == VT_FLAG_BOLD);
	check("inverse", c[1].fg == VT_COLOR_DEFAULT && c[1].flags == VT_FLAG_REVERSE);
	check("normal", c[2].fg == VT_COLOR_DEFAULT && c[2].bg == VT_COLOR_DEFAULT && !c[2].flags);
	see("no cursor", "\033[?25l", 0, "", 0, 0);
	check("the cursor is off", !t->cursor_visible);
	see("a question", "\033[3;4H\033[6n", 0, "", 3, 2);
	check("where is the cursor", !strcmp(answer, "\033[3;4R"));

	see("copy", "one\r\n0123456789ab \xe2\x94\x80\r\n", 2, "ab \xe2\x94\x80", 0, 3);
	char *text = history_text(h, 0, 1, 3, 9);
	check("copied text", !strcmp(text, "ne\n0123456789ab \xe2\x94\x80\n"));
	free(text);
	text = history_text(h, 1, 2, 1, 4);
	check("part of a line", !strcmp(text, "234"));
	free(text);
	text = history_text(h, -99, -5, 99, 999);
	check("more than there is", !strncmp(text, "one\n0", 5));
	free(text);

	struct { const char *what, *text; int typed; } prompt[] = {
		{ "a prompt", "kappara:/# ", 0 },
		{ "a prompt elsewhere, with letters", "x\r\nkappara:/proc# ls", 2 },
		{ "a long line", "kappara:/# 0123456789012345", 16 },
		{ "a full line", "kappara:/# 012345678", 9 },
		{ "an empty last line", "kappara:/log: one\r\ntwo\r\n", -1 },
		{ "a program that asks", "kappara:/# tellme\r\n? ", -2 },
		{ "vi, with its line at the end", "\033[5;1Hvi: a 1:1\033[2;1H", -2 },
		{ "a message in the prompt", "kappara:sys_log: a", -2 },
	};
	for (size_t i = 0; i < sizeof prompt / sizeof prompt[0]; i++) {
		new_one(20, 6);
		more(prompt[i].text);
		check(prompt[i].what, history_prompt(h) == prompt[i].typed);
	}

	/* Bigger letters make the window narrower.  The keys of the app that type a command look for
	 * the prompt after that too: the space at its end must not get lost. */
	const char *alone = "x\r\nkappara:/proc# ", *word = "x\r\nkappara:/# tellme ";
	new_one(30, 6);
	more(alone);
	history_resize(h, 24, 5);
	check("a prompt alone is one in a narrower window", t->col == 15 && t->row == 1 && history_prompt(h) == 0);
	history_resize(h, 40, 6);
	check("and in a wider one", t->col == 15 && t->row == 1 && history_prompt(h) == 0);
	history_resize(h, 10, 6);
	check("and over two rows", t->col == 5 && t->row == 2 && history_prompt(h) == 0);
	new_one(30, 6);
	more(word);
	history_resize(h, 24, 6);
	check("a typed word and the space after it stay", t->col == 18 && t->row == 1 && history_prompt(h) == 7);
	history_resize(h, 12, 6);
	check("over two rows as well", t->col == 6 && t->row == 2 && history_prompt(h) == 7);

	see("turn the phone", "0123456789\r\nb\r\nc\r\nd", 0, "0123456789", 1, 3);
	h->mark = 1;
	history_resize(h, 5, 2);
	check("the cursor's line stays", !strcmp(line(1), "d") && t->col == 1 && t->row == 1 && h->lines == 3);
	check("the rest is above, all of it", !strcmp(line(-3), "01234") && !strcmp(line(-2), "56789"));
	check("the line somebody looked at", !strcmp(line(h->mark), "b"));
	text = history_text(h, -3, 0, 1, 4);
	check("still one line", !strcmp(text, "0123456789\nb\nc\nd"));
	free(text);
	history_resize(h, 10, 4);
	check("and wide again", !strcmp(line(-2), "0123456789") && !strcmp(line(1), "d") && !strcmp(line(2), ""));
	see("a long command", "kappara:/# 012345678", 1, " 012345678", 9, 1);
	check("the row is full", t->wrap_pending);
	history_resize(h, 7, 6);
	check("in narrow rows", !strcmp(line(1), ":/# 012") && !strcmp(line(2), "345678") && t->col == 6 && t->row == 2 && !t->wrap_pending);
	history_resize(h, 4, 6);
	check("which are full", !strcmp(line(4), "5678") && t->col == 0 && t->row == 5 && !t->wrap_pending);
	history_resize(h, 30, 6);
	check("in one", !strcmp(line(0), "kappara:/# 012345678") && t->col == 20 && !t->row && history_prompt(h) == 9);
	see("a rule", "\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\r\nab", 1, "ab", 2, 1);
	history_resize(h, 3, 4);
	check("is only cut", !strcmp(line(0), "\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80") && !strcmp(line(1), "ab"));
	see("a field to fill in", "\033[4mab ", 0, "ab", 3, 0);
	history_resize(h, 6, 4);
	check("stays underlined up to the cursor", history_line(h, 0)[2].flags == VT_FLAG_UNDERLINE);
	see("a lower screen", "a\r\nb\r\nc\r\nd", 1, "b", 1, 3);
	h->mark = 1;
	history_resize(h, 10, 2);
	check("the line somebody looked at goes up with the others", h->lines == 2 && !strcmp(line(h->mark), "b"));
	see("a long line, and its end is taken away", "0123456789ab\r\033[K\r\nx", 2, "x", 1, 2);
	history_resize(h, 5, 4);
	text = history_text(h, 0, 0, 2, 4);
	check("the next line is one of its own", !strcmp(text, "0123456789\nx"));
	free(text);
	see("a long line in vi", "\033[?1049h\033[2J\033[H0123456789", 0, "0123456789", 9, 0);
	history_resize(h, 5, 4);
	check("is not divided", !strcmp(line(0), "01234") && !strcmp(line(1), ""));
	see("vi", "a\r\n\033[?1049h\033[2J\033[H0123456789\r\n~\r\n~\r\nbar\n", 2, "bar", 3, 3);
	check("leaves nothing above", !h->lines);
	history_resize(h, 5, 4);
	check("and draws again itself", !strcmp(line(0), "~") && !h->lines);
	more("\033[?1049l\033[Ha\r\nb\r\nc\r\nd\r\ne");
	check("and then lines are kept again", h->lines == 1);

	see("before many lines", "x", 0, "x", 1, 0);
	more("\033[H");
	for (int i = 0; i < 3000; i++) {
		char s[16];
		snprintf(s, sizeof s, "%d\r\n", i);
		more(s);
	}
	check("the history has an end", h->lines == HISTORY_MAX && !strcmp(line(-1), "2996")
	      && !strcmp(line(-HISTORY_MAX), "1997"));

	/* Anything at all: with -fsanitize=address,undefined this finds writes outside. */
	uint32_t r = 1;
	for (int i = 0; i < 2000000; i++) {
		static const char some[] = "\033\033\033[[[;;?0123456789ABCDEFGHJKLMPSTXrmhlsu@\r\n\t\bxyz78c\xe2\x94";
		r ^= r << 13; r ^= r >> 17; r ^= r << 5;
		vt_feed_bytes(t, (const uint8_t *)&some[r % (sizeof some - 1)], 1);
		if (r % 5003 == 0) history_resize(h, (int)(r >> 8 & 255), (int)(r >> 16 & 127));
		if (r % 4001 == 0) free(history_text(h, (int)(r >> 8 & 2047) - 1500, (int)(r >> 20 & 255) - 50,
		                                 (int)(r >> 5 & 255) - 60, (int)(r >> 12 & 255)));
		if (t->col < 0 || t->col >= t->cols || t->row < 0 || t->row >= t->rows) check("the cursor left", 0);
	}
	dots();
	printf("==> check-vt PASS\n");
	return 0;
}
