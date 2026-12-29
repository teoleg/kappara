/*
 * cmd/dispadmin.c -- show or change the scheduling class of the programs (ADR-0034)
 *
 *     dispadmin -d          shows it
 *     dispadmin -d EEVDF    every thread gets the same time of the CPUs
 *     dispadmin -d TS       time sharing, the class of System V, with which kappara starts
 *
 * The command and its option are Solaris's.  There the class is the one for the next start.  In
 * kappara all programs go over to it at once, and go on.  After a start it is TS again.
 */

#include <stdio.h>
#include <string.h>
#include "../user/syscall.h"

static const struct { const char *name, *says; } classes[] = {
	{ "TS",    "time sharing: who slept goes before who computes" },
	{ "EEVDF", "equal shares: every thread gets the same time" },
};
#define NCLASS	(int)(sizeof(classes) / sizeof(classes[0]))

int main(int argc, char **argv)
{
	char name[PC_CLNMSZ];
	if (argc < 2 || argc > 3 || strcmp(argv[1], "-d")) {
		puts("usage: dispadmin -d [class]");
		for (int i = 0; i < NCLASS; i++) printf("  %-6s %s\n", classes[i].name, classes[i].says);
		return 2;
	}
	if (argc == 3) {
		if (!sys_priocntl(0, 0, PC_SETDFLCL, argv[2])) return 0;
		printf("dispadmin: there is no class %s for programs\n", argv[2]);
		return 1;
	}
	if (sys_priocntl(0, 0, PC_GETDFLCL, name)) return 1;
	const char *says = "";
	for (int i = 0; i < NCLASS; i++)
		if (!strcmp(classes[i].name, name)) says = classes[i].says;
	printf("%s\t(%s)\n", name, says);
	return 0;
}
