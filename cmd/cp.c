/*
 * cmd/cp.c -- `cp <src> <dst>`.
 *
 * No `-r` for directories yet -- copying a tree wants
 * a real opendir / stat surface we don't have.
 */

#include "copy.h"

int main(int argc, char **argv)
{
	if (argc != 3) {
		puts("usage: cp <src> <dst>");
		return 1;
	}
	long total = copy_file("cp", argv[1], argv[2]);
	if (total < 0) return 1;
	printf("cp: %ld bytes\n", total);
	return 0;
}
