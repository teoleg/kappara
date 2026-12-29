/*
 * cmd/text.h -- the text that an editor works on, for vi and ked
 *
 * The file is in one block of memory as it is, with a gap in it where the last change was.
 * What is typed goes into the gap, and nothing else has to move.  So a line may have any
 * length, and there may be any number of them: only the whole text has a limit.
 *
 * A place in the text is a number of bytes from its beginning, as if there were no gap.
 * Every line ends with a newline.  A last line without one gets it, as in ed and vi.
 */

#ifndef TEXT_H
#define TEXT_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define O_TRUNC		0x01		/* include/kappara/fs/vfs.h */

#define TEXT_MOST	(2L << 20)	/* bytes, and as words: */
#define TEXT_MOST_SAID	"2 MB"
#define TEXT_BLOCK	(TEXT_MOST + 1)
#define TEXT_PIECE	(64L << 10)	/* read or written at once */

static struct {
	char *block;		/* TEXT_BLOCK bytes */
	long  gap, after;	/* the gap goes from block[gap] to block[after] */
	long  lines;
	int   changed;		/* since it was read or saved */
} text;

static inline long text_len(void)
{
	return TEXT_BLOCK - (text.after - text.gap);
}

static inline char text_at(long p)
{
	return text.block[p < text.gap ? p : p + (text.after - text.gap)];
}

/* The beginning of the line that has the place p. */
static inline long text_begin(long p)
{
	while (p > 0 && text_at(p - 1) != '\n') p--;
	return p;
}

/* The newline at the end of the line that has the place p. */
static inline long text_end(long p)
{
	while (text_at(p) != '\n') p++;
	return p;
}

static inline void text_move_gap(long p)
{
	char *b = text.block;
	long  n = p - text.gap;
	if (n < 0) memmove(b + text.after + n, b + p, (size_t)-n);
	else       memmove(b + text.gap, b + text.after, (size_t)n);
	text.gap   += n;
	text.after += n;
}

/* Put n bytes in at p.  0 if there is no room for them, and then nothing has changed. */
static inline int text_put(long p, const char *s, long n)
{
	if (text_len() + n > TEXT_MOST) return 0;
	text_move_gap(p);
	for (long i = 0; i < n; i++) {
		if (s[i] == '\n') text.lines++;
		text.block[text.gap++] = s[i];
	}
	text.changed = 1;
	return 1;
}

/* Take n bytes out at p. */
static inline void text_cut(long p, long n)
{
	text_move_gap(p);
	for (; n > 0; n--)
		if (text.block[text.after++] == '\n') text.lines--;
	text.changed = 1;
}

/* Read the file.  One that is not there has no lines.  NULL, or the reason why it cannot be
 * edited: a part of it is not enough, because saving would throw the rest away (ADR-0011). */
static inline const char *text_load(const char *path)
{
	const char *why = NULL;
	long n = 0;
	text.block = malloc(TEXT_BLOCK);
	if (!text.block) return "there is not enough memory";

	int fd = open(path, 0);
	while (fd >= 0 && !why) {
		if (n > TEXT_MOST) { why = "it has more than " TEXT_MOST_SAID; break; }
		long room = TEXT_BLOCK - n;
		long got  = read(fd, text.block + n, (size_t)(room < TEXT_PIECE ? room : TEXT_PIECE));
		if (got < 0) why = "it cannot be read";
		if (got <= 0) break;
		for (long i = n; i < n + got; i++) {
			if (text.block[i] == '\n') text.lines++;
			if (text.block[i] == '\0') why = "it is not a text file";
		}
		n += got;
	}
	if (fd >= 0) close(fd);
	text.gap   = n;
	text.after = TEXT_BLOCK;
	if (!why && n > 0 && text_at(n - 1) != '\n' && !text_put(n, "\n", 1))
		why = "it has more than " TEXT_MOST_SAID;
	text.changed = 0;
	return why;
}

/* Write the file.  The number of bytes, or -1. */
static inline long text_save(const char *path)
{
	(void)creat(path);		/* fails when it is there */
	int fd = open(path, O_TRUNC);
	if (fd < 0) return -1;
	long all = text_len(), n = 0;
	text_move_gap(all);		/* now it lies in one piece */
	while (n < all) {
		long piece = all - n < TEXT_PIECE ? all - n : TEXT_PIECE;
		long done  = write(fd, text.block + n, (size_t)piece);
		if (done <= 0) break;
		n += done;
	}
	close(fd);
	if (n < all) return -1;
	text.changed = 0;
	return all;
}

#endif
