/*
 * cmd/list.h -- show the list of a directory, whole, for ls and ll
 *
 * The kernel leaves out the names that do not fit into the room that it gets, and does not
 * say so.  A list that takes less than half of the room was not cut: no name is that long.
 * Otherwise this asks again with twice the room.
 */
#ifndef CMD_LIST_H
#define CMD_LIST_H

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static int show_list(const char *me, long (*list)(const char *, char *, size_t),
		     int argc, char **argv)
{
	const char *path = argc >= 2 ? argv[1] : ".";
	char  *names = NULL;
	size_t room = 2048;
	long   n;
	do {
		free(names);
		room *= 2;
		names = malloc(room);
		if (!names) {
			printf("%s: not enough memory for '%s'\n", me, path);
			return 1;
		}
		n = list(path, names, room - 1);
	} while (n > (long)(room / 2));
	if (n < 0) {
		printf("%s: cannot access '%s'\n", me, path);
		return 1;
	}
	names[n] = 0;
	fputs(names, stdout);
	free(names);
	return 0;
}
#endif
