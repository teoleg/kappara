/*
 * tools/test-text.c -- the text that vi and ked work on, cmd/text.h, on a PC (make check-text)
 *
 * The biggest text that is allowed and one that is bigger by a letter, files that are no text,
 * and many changes at any place, compared with a plain copy.
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* As in kappara: creat() has one argument and leaves a file that is there alone. */
static int its_creat(const char *path) { return open(path, O_CREAT | O_EXCL | O_WRONLY, 0644); }
static int its_open(const char *path, int empty) { return open(path, empty ? O_WRONLY | O_TRUNC : O_RDONLY); }
#undef  O_TRUNC
#define creat its_creat
#define open  its_open
#include "../cmd/text.h"

static const char *path;
static char *copy;		/* what the text should be */
static long  len;

static void check(const char *what, int ok)
{
	if (ok) return;
	printf("test-text: %s\n", what);
	exit(1);
}

static const char *load(const char *s, long n)
{
	unlink(path);
	if (s) {
		int fd = creat(path);
		check("the disk is full", fd >= 0 && write(fd, s, (size_t)n) == n);
		close(fd);
	}
	free(text.block);
	memset(&text, 0, sizeof(text));
	return text_load(path);
}

/* The file has the copy after saving. */
static int saved(void)
{
	static char back[TEXT_MOST + 1];
	if (text_save(path) != len) return 0;
	int  fd = open(path, 0);
	long n = 0, r;
	while ((r = read(fd, back + n, sizeof(back) - (size_t)n)) > 0) n += r;
	close(fd);
	return n == len && !memcmp(back, copy, (size_t)n) && !text.changed;
}

int main(int argc, char **argv)
{
	if (argc != 2) return 2;
	path = argv[1];
	copy = malloc(TEXT_MOST + 2);

	check("a file that is not there", !load(NULL, 0) && text_len() == 0 && text.lines == 0);
	check("an empty one", !load("", 0) && text_len() == 0);
	check("a last line without its end", !load("a\nb", 3) && text_len() == 4 && text.lines == 2 && !text.changed);
	check("what is no text", load("a\0b\n", 4) && load(NULL, 0) == NULL);

	memset(copy, 'x', TEXT_MOST + 2);
	for (long i = 99; i < TEXT_MOST; i += 100) copy[i] = '\n';
	copy[TEXT_MOST - 1] = '\n';
	len = TEXT_MOST;
	check("the biggest text", !load(copy, len) && text_len() == len && saved());
	check("no letter more", !text_put(5, "y", 1) && text_len() == len && !text.changed && saved());
	text_cut(5, 1);
	check("one less, one more", text_put(5, "x", 1) && text.changed && saved());
	check("one byte too many", load(copy, len + 1) && strstr(load(copy, len + 1), TEXT_MOST_SAID));
	copy[TEXT_MOST - 1] = 'x';
	check("no room for the last end of a line", load(copy, len) != NULL);

	srand(1);
	check("a small one", !load("one\ntwo\n", len = 8));
	memcpy(copy, "one\ntwo\n", 8);
	for (int i = 0; i < 20000; i++) {
		static const char some[] = "ab\ncd\n\n\tefgh ij\nk";
		long p = rand() % (len + 1), n = rand() % 17;
		if (rand() % 2) {
			check("put", text_put(p, some + n, 17 - n));
			memmove(copy + p + 17 - n, copy + p, (size_t)(len - p));
			memcpy(copy + p, some + n, (size_t)(17 - n));
			len += 17 - n;
		} else {
			if (n > len - p) n = len - p;
			text_cut(p, n);
			memmove(copy + p, copy + p + n, (size_t)(len - p - n));
			len -= n;
		}
		long lines = 0;
		check("the length", text_len() == len);
		for (long k = i % 7; k < len; k += 7) check("a letter", text_at(k) == copy[k]);
		if (i % 100) continue;
		for (long k = 0; k < len; k++) lines += copy[k] == '\n';
		check("the lines", text.lines == lines && saved());
	}
	puts("==> check-text PASS");
	return 0;
}
