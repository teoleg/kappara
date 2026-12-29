/*
 * cmd/ls.c -- minimal `ls` replacement, the standalone version.
 *
 * Reads a directory listing through the SYS_ls syscall (which returns
 * names separated by '\n', NUL-terminated) and prints them one per
 * line.  The kernel resolves a relative path against the cwd of the
 * process (vm_map->cwd).
 *
 * See docs/SHELL.md for the migration to standalone.
 */

#include "list.h"

int main(int argc, char **argv) { return show_list("ls", ls, argc, argv); }
