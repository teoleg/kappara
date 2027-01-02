/*
 * cmd/mv.c -- `mv <src> <dst>`: another name for a file or a directory
 *
 * On one disk the kernel changes only the name (rename, ADR-0035).  For another disk the file is
 * copied, and it has a name of its own there until all of it has arrived.  So when something goes
 * wrong, both files are as they were.
 */

#include "copy.h"

#include <errno.h>

static int to_another_disk(const char *from, const char *to)
{
	char part[PATH_CAP];
	const char *name = strrchr(to, '/');
	const int dir = name ? (int)(name + 1 - to) : 0;
	if (snprintf(part, sizeof(part), "%.*smv%d.part", dir, to, (int)getpid()) >= (int)sizeof(part)) {
		puts("mv: the name is too long");
		return 1;
	}
	if (copy_file("mv", from, part) >= 0) {
		if (rename(part, to) == 0) {
			if (unlink(from) == 0) return 0;
			printf("mv: '%s' is there now, but '%s' cannot be removed\n", to, from);
			return 1;
		}
		printf("mv: cannot make '%s'\n", to);
	}
	(void)unlink(part);
	return 1;
}

int main(int argc, char **argv)
{
	if (argc != 3) {
		puts("usage: mv <src> <dst>");
		return 1;
	}
	const char *from = argv[1], *to = argv[2];
	char inside[8];
	if (!two_files("mv", from, to)) return 1;
	if (ls(to, inside, sizeof(inside)) >= 0) {
		printf("mv: '%s' is a directory; the new name must be whole, as %s/name\n", to, to);
		return 1;
	}
	if (rename(from, to) == 0) return 0;
	if (errno == EXDEV) return to_another_disk(from, to);
	printf("mv: cannot move '%s' to '%s'\n", from, to);
	return 1;
}
