/*
 * cmd/paper.h -- print texts so that they are easy to read on a small screen
 *
 * On a terminal, lines end between words and before the window does.  An answer stands
 * between two lines, its main part is bold, and where it comes from is grey.  Into a pipe or
 * a file goes the bare text, in one line per paragraph.
 *
 * A word is held back until it is complete, because only then is it known whether it fits.
 */
#ifndef CMD_PAPER_H
#define CMD_PAPER_H

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <termios.h>

#define PAPER_WIDTH	58	/* when nobody has told kappara how wide the window is */
#define PAPER_WIDEST	80	/* longer lines are hard to read */

enum paper_pen { PEN_PLAIN, PEN_BOLD, PEN_GREY, PEN_LINE };

static struct {
	int on;			/* is it a terminal? */
	int as_is;		/* a table: leave its lines alone */
	int framed;		/* 1: a line is due before the next letter, 2: it is there */
	int width, indent;	/* indent: where a line goes on */
	int x, spaces;		/* letters in this line, and spaces not printed yet */
	int len;
	char word[128];
	enum paper_pen pen, now;	/* wanted, and what the terminal has */
} paper;

static void paper_start(void)
{
	struct termios t;
	struct winsize w;
	paper.on    = tcgetattr(1, &t) >= 0;
	paper.width = PAPER_WIDTH;
	if (paper.on && tcgetwinsize(1, &w) >= 0 && w.ws_col > 20)
		paper.width = w.ws_col > PAPER_WIDEST ? PAPER_WIDEST : w.ws_col - 1;
}

static void paper_set(enum paper_pen pen)
{
	static const char *const code[] = { "\033[0m", "\033[0;1m", "\033[0;90m", "\033[0;36m" };
	if (paper.on && pen != paper.now) fputs(code[pen], stdout);
	paper.now = pen;
}

static void paper_line(void)
{
	paper_set(PEN_LINE);
	for (int i = 0; i < paper.width; i++) fputs("\xe2\x94\x80", stdout);
	paper_set(PEN_PLAIN);
	fputc('\n', stdout);
}

/* Print the word that was held back. */
static void paper_word(void)
{
	int letters = 0;
	if (!paper.len) return;
	for (int i = 0; i < paper.len; i++) letters += (paper.word[i] & 0xc0) != 0x80;
	if (paper.framed == 1) {
		paper.framed = 2;
		paper_line();
	}
	if (paper.x && !paper.as_is && paper.x + paper.spaces + letters > paper.width) {
		fputc('\n', stdout);
		paper.x = 0;
		paper.spaces = paper.indent;
	}
	paper.x += paper.spaces + letters;
	for (; paper.spaces; paper.spaces--) fputc(' ', stdout);
	paper_set(paper.pen);
	fwrite(paper.word, 1, (size_t)paper.len, stdout);
	paper.len = 0;
}

/* Print the first n characters of s. */
static void put(const char *s, int n)
{
	if (!paper.on) {
		fwrite(s, 1, (size_t)n, stdout);
		return;
	}
	for (; n > 0; n--, s++) {
		if (*s != ' ' && *s != '\n') {
			if (paper.len == (int)sizeof(paper.word)) paper_word();
			paper.word[paper.len++] = *s;
			continue;
		}
		paper_word();
		if (*s == ' ') {
			paper.spaces++;
			continue;
		}
		paper_set(PEN_PLAIN);
		fputc('\n', stdout);
		paper.x = paper.spaces = 0;
	}
}

static void put_char(char c) { put(&c, 1); }

static void __attribute__((format(printf, 1, 2))) print(const char *fmt, ...)
{
	static char text[1024];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(text, sizeof(text), fmt, ap);
	va_end(ap);
	put(text, (int)strlen(text));
}

/* Show what there is.  After it the terminal is plain, so that Ctrl-C leaves no bold shell. */
static void paper_flush(void)
{
	paper_word();
	for (; paper.spaces; paper.spaces--, paper.x++) fputc(' ', stdout);
	paper_set(PEN_PLAIN);
	fflush(stdout);
}

/* An answer begins; its line comes with the first letter, after the thinking. */
static void paper_open(void)
{
	paper.framed = paper.on;
}

static void paper_close(void)
{
	if (paper.framed == 2) paper_line();
	paper.framed = 0;
	paper.pen = PEN_PLAIN;
}

#endif
