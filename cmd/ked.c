/*
 * cmd/ked.c -- edit a file line by line: ked <file>
 *
 * A small ed(1), the editor of the first Unix, for terminals on which vi does not work.  It asks
 * with a star for a command of one letter, with the lines before it that are meant:
 *
 *   p  Np  N,Mp  ,p	print the current line, line N, the lines N to M, all of them
 *   a  Na		write lines after it, until a line that is only a period
 *   i  Ni		the same, before it
 *   d  Nd  N,Md	delete
 *   N			go to line N and print it; Enter alone goes to the next one
 *   w			save
 *   q  q!		leave; q! also when something is not saved
 *
 * The first line is 1, a period is the current line and $ the last one.  0a writes at the very
 * beginning.  The text itself is in cmd/text.h.
 */

#include <signal.h>

#include "text.h"

static const char *path;
static long now;		/* the current line, 0 when there is none */

/* The place where a line begins; for the one after the last, the end of the text. */
static long place(long line)
{
	long p = 0;
	while (--line > 0) p = text_end(p) + 1;
	return p;
}

static void print(long from, long to)
{
	long p = place(from);
	for (now = from; now <= to; now++) {
		long end = text_end(p) + 1;
		printf("%ld: ", now);
		text_move_gap(end);	/* the line lies in one piece */
		while (p < end) {	/* the terminal takes 2 KB at once */
			long n = end - p < 1024 ? end - p : 1024;
			write(1, text.block + p, (size_t)n);
			p += n;
		}
	}
	now = to;
}

/* Lines from the terminal, until a period alone, after this one. */
static void insert(long line)
{
	static char  *typed;
	static size_t room;
	long n;
	while ((n = getline(&typed, &room, stdin)) > 0 && strcmp(typed, ".\n")) {
		if (typed[n - 1] != '\n') typed[n++] = '\n';	/* where the NUL was */
		if (!text_put(place(line + 1), typed, n)) {
			puts("ked: no room, a text has " TEXT_MOST_SAID " at most");
			break;
		}
		now = ++line;
	}
}

/* A number, a period or a dollar sign: the line that is meant, or -1 when there is none. */
static long address(const char **s)
{
	long n = -1;
	if (**s == '.') { (*s)++; return now; }
	if (**s == '$') { (*s)++; return text.lines; }
	for (; **s >= '0' && **s <= '9'; (*s)++)
		if (n <= TEXT_MOST) n = (n < 0 ? 0 : n * 10) + (**s - '0');
	return n;
}

/* 1 if ked is to end. */
static int command(const char *s)
{
	long from = address(&s), to = from;
	if (*s == ',') {
		s++;
		to = address(&s);
		if (from < 0) from = 1;
		if (to < 0)   to = text.lines;
	}
	char what  = *s ? *s++ : '\n';
	int  force = *s == '!';

	/* Without a line the current one is meant, and with Enter alone the next one. */
	if (from < 0) from = to = what == '\n' ? now + 1 : now;
	int there = from >= 1 && from <= to && to <= text.lines;

	switch (what) {
	case '\n':
		from = to;
		/* fall through */
	case 'p':
		if (!there) break;
		print(from, to);
		return 0;
	case 'i':
	case 'a':
		if (to > text.lines) break;
		insert(what == 'i' && to > 0 ? to - 1 : to);
		return 0;
	case 'd':
		if (!there) break;
		text_cut(place(from), place(to + 1) - place(from));
		now = from <= text.lines ? from : text.lines;
		return 0;
	case 'w': {
		long n = text_save(path);
		if (n < 0) printf("ked: NOT saved: '%s' cannot be written, or the disk is full\n", path);
		else       printf("%ld bytes\n", n);
		return 0;
	}
	case 'q':
		if (!text.changed || force) return 1;
		puts("ked: unsaved changes (use q!)");
		return 0;
	}
	puts("?");
	return 0;
}

int main(int argc, char **argv)
{
	if (argc != 2) {
		puts("usage: ked <path>");
		return 1;
	}
	path = argv[1];
	const char *why = text_load(path);
	if (why) {
		printf("ked: cannot edit '%s': %s.\n", path, why);
		return 1;
	}
	/* Ctrl-C must not throw the text away. */
	const struct sigaction ignore = { .sa_handler = SIG_IGN };
	sigaction(SIGINT, &ignore, NULL);

	now = text.lines;		/* as in ed */
	printf("ked: %s (%ld lines)\n", path, now);
	char line[80];
	for (int gone = 0; ; ) {
		printf("* ");
		if (fgets(line, sizeof(line), stdin)) {
			gone = 0;
			if (command(line)) break;
		} else {		/* Ctrl-D is q.  Twice, and nobody may be there any more. */
			puts("");
			if (gone++ || command("q")) break;
		}
	}
	return 0;
}
