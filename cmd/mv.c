/*
 * cmd/mv.c -- `mv <src> <dst>`.  We don't have a rename(2)
 * equivalent yet, so this is "copy then unlink" -- correct for
 * regular files, would lose track of directories or active
 * hardlinks (we have neither).
 */

#include "copy.h"

int main(int argc, char **argv)
{
	if (argc != 3) {
		puts("usage: mv <src> <dst>");
		return 1;
	}
	if (copy_file("mv", argv[1], argv[2]) < 0)
		return 1;		/* the old file is still there */
	if (unlink(argv[1]) < 0) {
		printf("mv: copied but couldn't unlink src '%s'\n", argv[1]);
		return 1;
	}
	return 0;
}
