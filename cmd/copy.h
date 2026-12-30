/*
 * cmd/copy.h -- put the contents of one file into another, for cp and for mv to another disk
 *
 * Without a word nothing may get lost (ADR-0011): the old file is emptied first, so
 * that nothing of it stays behind the new text, and a file is never copied onto itself,
 * because that would empty the only one there is.
 */

#ifndef COPY_H
#define COPY_H

#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define O_TRUNC	0x01		/* include/kappara/fs/vfs.h */
#define PATH_CAP 256

/* The path from the root, without ".", ".." and double slashes.  There are no links,
 * so two files are the same when these are equal.  -1 if it is too long. */
static int whole_path(const char *path, char out[PATH_CAP])
{
	char all[PATH_CAP] = "";
	if (path[0] != '/' && !getcwd(all, sizeof(all))) return -1;
	size_t n = strlen(all);
	if (n + 1 + strlen(path) >= sizeof(all)) return -1;
	all[n] = '/';
	strcpy(all + n + 1, path);

	size_t o = 0;
	for (const char *p = all; *p; ) {
		while (*p == '/') p++;
		size_t l = 0;
		while (p[l] && p[l] != '/') l++;
		if (l == 2 && p[0] == '.' && p[1] == '.') {
			while (o > 0 && out[--o] != '/') ;
		} else if (l > 0 && !(l == 1 && p[0] == '.')) {
			out[o++] = '/';
			memcpy(out + o, p, l);
			o += l;
		}
		p += l;
	}
	out[o] = '\0';
	return 0;
}

/* 1, or 0 after saying why not. */
static int two_files(const char *me, const char *from, const char *to)
{
	static char a[PATH_CAP], b[PATH_CAP];
	if (whole_path(from, a) < 0 || whole_path(to, b) < 0) {
		printf("%s: the name is too long\n", me);
		return 0;
	}
	if (strcmp(a, b) == 0) {
		printf("%s: '%s' and '%s' are the same file\n", me, from, to);
		return 0;
	}
	return 1;
}

/* The number of bytes copied, or -1 after saying why not.  The disk is waited for at each piece. */
static long copy_file(const char *me, const char *from, const char *to)
{
	static char buf[16 * 1024];
	if (!two_files(me, from, to)) return -1;
	int src = open(from, 0);
	if (src < 0) {
		printf("%s: cannot open '%s'\n", me, from);
		return -1;
	}
	long n = read(src, buf, sizeof(buf));
	if (n < 0) {
		printf("%s: cannot read '%s'\n", me, from);
		close(src);
		return -1;
	}
	(void)creat(to);			/* fails when it is there */
	int dst = open(to, O_TRUNC);
	if (dst < 0) {
		printf("%s: cannot make '%s': a directory, or the disk is full\n", me, to);
		close(src);
		return -1;
	}
	long total = 0;
	while (n > 0 && write(dst, buf, (size_t)n) == n) {
		total += n;
		n = read(src, buf, sizeof(buf));
	}
	close(src);
	close(dst);
	if (n != 0) {
		printf("%s: '%s' has only the first %ld bytes: it is too big, or the disk is full\n",
		       me, to, total);
		return -1;
	}
	return total;
}

#endif
