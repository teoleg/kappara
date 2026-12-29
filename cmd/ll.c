/*
 * cmd/ll.c -- "ls -l", standalone.  SYS_ll fills the supplied
 * buffer with one row per entry:  "<type> <size> <name>\n".  For
 * character devices the size column carries "major,minor".
 * Pass-through to stdout.
 */

#include "list.h"

int main(int argc, char **argv) { return show_list("ll", ll, argc, argv); }
