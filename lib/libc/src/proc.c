/*
 * lib/libc/src/proc.c -- print a file to stdout, above all one of /proc
 *
 * The files in /proc are made for 80 columns.  A phone has 46.  In a window that small the
 * explanations, lines that begin with #, are filled again word by word, in grey.  Of a table
 * that is too wide, the columns that are empty in all its rows are cut out but for one.  What
 * is still too long goes on in the next row between two words, after four spaces.
 */

#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#define ROWS	100
#define WIDEST	200

/* Some rows of the same kind, held back until it is known how wide they are together. */
static struct {
	int   cols;		/* of the window */
	char  text[8192];
	int   used;
	short start[ROWS + 1];	/* where each row begins, and the end of the last one */
	int   rows, notes;	/* notes: they are explanations */
} block;

static struct { char text[256]; int n; } out;

static void out_flush(void)
{
	write(1, out.text, (size_t)out.n);
	out.n = 0;
}

static void out_put(const char *s, int n)
{
	for (; n > 0; n--) {
		if (out.n == (int)sizeof(out.text)) out_flush();
		out.text[out.n++] = *s++;
	}
}

/* The next word of s[i..n), with *end behind it.  Returns where it begins; n if there is none. */
static int word(const char *s, int i, int n, int *end)
{
	while (i < n && s[i] == ' ') i++;
	for (*end = i; *end < n && s[*end] != ' '; ) (*end)++;
	return i;
}

static void print_notes(void)
{
	int x = 0;
	out_put("\033[0;90m", 7);
	for (int r = 0; r < block.rows; r++) {
		const char *s = block.text + block.start[r];
		int n = block.start[r + 1] - block.start[r], end;
		/* "#   WORD = ..." is an entry of a list.  Its next lines have more spaces. */
		if (x && n > 4 && !memcmp(s, "#   ", 4) && s[4] != ' ') {
			out_put("\n", 1);
			x = 0;
		}
		for (int i = 1; (i = word(s, i, n, &end)) < n; i = end) {
			if (x && x + 1 + end - i > block.cols) {
				out_put("\n", 1);
				x = 0;
			}
			if (!x) out_put("#", x = 1);
			out_put(" ", 1);
			out_put(s + i, end - i);
			x += 1 + end - i;
		}
	}
	out_put("\033[0m\n", 5);
}

/* Whether the column c is empty in all rows. */
static int empty(int c)
{
	for (int r = 0; r < block.rows; r++)
		if (block.start[r] + c < block.start[r + 1] && block.text[block.start[r] + c] != ' ')
			return 0;
	return 1;
}

static void print_table(void)
{
	char cut[WIDEST] = { 0 };
	int wide = 0;
	for (int r = 0; r < block.rows; r++)
		if (block.start[r + 1] - block.start[r] > wide)
			wide = block.start[r + 1] - block.start[r];
	for (int c = 1; wide > block.cols && c < wide && c < WIDEST; c++)
		cut[c] = (char)(empty(c) && empty(c - 1));

	for (int r = 0; r < block.rows; r++) {
		char *s = block.text + block.start[r];
		int n = 0, x = 0, end;
		for (int c = 0; c < block.start[r + 1] - block.start[r]; c++)
			if (c >= WIDEST || !cut[c]) s[n++] = s[c];
		for (int i = 0, from; (from = word(s, i, n, &end)) < n; i = end) {
			if (x && x + end - i > block.cols) {
				out_put("\n    ", 5);
				x = 4;
				i = from;
			}
			out_put(s + i, end - i);
			x += end - i;
		}
		out_put("\n", 1);
	}
}

/* Print the rows that were held back. */
static void print_block(void)
{
	if (block.rows) {
		if (block.notes) print_notes();
		else             print_table();
	}
	block.rows = block.used = 0;
}

static void end_of_row(int strip)
{
	char *s = block.text + block.start[block.rows];
	int n = block.used - block.start[block.rows], note = n > 0 && *s == '#';
	if (block.rows && (n == 0 || note != block.notes || block.rows == ROWS)) {
		print_block();
		memmove(block.text, s, (size_t)n);
		block.used = n;
	}
	block.notes = note;
	if (n == 0) {
		out_put("\n", 1);
	} else if (note && strip) {
		block.used = block.start[block.rows];
	} else {
		block.start[++block.rows] = (short)block.used;
	}
	if (block.used > (int)sizeof(block.text) - WIDEST) print_block();
}

/* The size of the window, if `path` is in /proc and somebody knows it. */
static int fit_to(const char *path)
{
	char here[128];
	struct winsize w;
	if (path[0] != '/') path = getcwd(here, sizeof(here));
	if (!path || strncmp(path, "/proc", 5) || tcgetwinsize(1, &w) < 0) return 0;
	return w.ws_col > 20 ? w.ws_col : 0;
}

/* Dump a file to stdout.  When strip_preamble is set, lines beginning
 * with "# " are dropped -- that's the format the kernel /proc entries
 * use for their plain-language explanatory header, so `<cmd> -` gives
 * the bare data for scripts / experts.
 * Returns 0 on success, -1 if the file could not be opened. */
int proc_cat(const char *path, int strip_preamble)
{
	int fd = open(path, 0);
	if (fd < 0) return -1;
	char buf[1024];
	int  at_bol = 1;	/* at beginning of a line */
	int  skipping = 0;	/* currently inside a dropped "# ..." line */
	long n;
	block.cols = fit_to(path);
	while ((n = read(fd, buf, sizeof(buf))) > 0) {
		long start = 0;
		for (long i = 0; i < n; i++) {
			if (block.cols) {
				if (buf[i] == '\n' || block.used == (int)sizeof(block.text))
					end_of_row(strip_preamble);
				if (buf[i] != '\n') block.text[block.used++] = buf[i];
				continue;
			}
			if (at_bol) {
				/* Decide this line's fate from its first char.  A
				 * "# " line is dropped only when stripping. */
				skipping = strip_preamble && buf[i] == '#';
				at_bol = 0;
				if (skipping) start = i + 1; /* skip from here */
			}
			if (buf[i] == '\n') {
				if (!skipping)
					write(1, buf + start, (size_t)(i - start + 1));
				start = i + 1;
				at_bol = 1;
				skipping = 0;
			}
		}
		if (!block.cols && !skipping && start < n)
			write(1, buf + start, (size_t)(n - start));
	}
	if (block.used > block.start[block.rows]) end_of_row(strip_preamble);
	print_block();
	out_flush();
	close(fd);
	return 0;
}
