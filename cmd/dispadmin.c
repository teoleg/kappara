/*
 * cmd/dispadmin.c -- show, change and keep the scheduler of the programs (ADR-0034, ADR-0036)
 *
 *     dispadmin -d          shows which one runs
 *     dispadmin -d EEVDF    every thread gets the same time of the CPUs
 *     dispadmin -d TS       time sharing, the class of System V, with which a new kappara starts
 *     dispadmin -u          takes the one that /etc/scheduler.conf names
 *
 * The command, its options and the line in the file are Solaris's.  There the class of -d is the one
 * for the next start.  In kappara all programs also go over to it at once, and go on.
 */

#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "../user/syscall.h"

#define CONF	"/etc/scheduler.conf"
#define PART	CONF ".new"
#define KEY	"DEFAULT_SCHEDULER="

static const struct { const char *name, *says; } classes[] = {
	{ "TS",    "time sharing: who slept goes before who computes" },
	{ "EEVDF", "equal shares: every thread gets the same time" },
};
#define NCLASS	(int)(sizeof(classes) / sizeof(classes[0]))

/* The new file is whole before it gets the name of the old one. */
static int save(const char *name)
{
	char text[200];
	const int n = snprintf(text, sizeof(text),
		"# The scheduler that kappara starts with: TS or EEVDF.\n"
		"# dispadmin -d writes this file, and you can too (man dispadmin).\n" KEY "%s\n", name);
	(void)unlink(PART);
	int fd = creat(PART) < 0 ? -1 : open(PART, 0);
	int ok = fd >= 0 && write(fd, text, (size_t)n) == n;
	if (fd >= 0) close(fd);
	if (ok && rename(PART, CONF) == 0) return 0;
	(void)unlink(PART);
	return -1;
}

/* What the file says.  The first start makes it, if there is room. */
static int start(void)
{
	char line[80], name[PC_CLNMSZ];
	FILE *f = fopen(CONF, "r");
	if (!f) return sys_priocntl(0, 0, PC_GETDFLCL, name) || save(name);
	int bad = 1;
	while (bad && fgets(line, sizeof(line), f)) {
		if (strncmp(line, KEY, sizeof(KEY) - 1)) continue;
		char *end = strchr(line, '\n');
		if (end) *end = 0;
		bad = sys_priocntl(0, 0, PC_SETDFLCL, line + sizeof(KEY) - 1) != 0;
	}
	fclose(f);
	if (bad) puts("dispadmin: " CONF " has no line " KEY "TS or " KEY "EEVDF");
	return bad;
}

int main(int argc, char **argv)
{
	char name[PC_CLNMSZ];
	if (argc == 2 && !strcmp(argv[1], "-u")) return start();
	if (argc < 2 || argc > 3 || strcmp(argv[1], "-d")) {
		puts("usage: dispadmin -d [class] | -u");
		for (int i = 0; i < NCLASS; i++) printf("  %-6s %s\n", classes[i].name, classes[i].says);
		return 2;
	}
	if (argc == 3) {
		if (sys_priocntl(0, 0, PC_SETDFLCL, argv[2])) {
			printf("dispadmin: there is no class %s for programs\n", argv[2]);
			return 1;
		}
		if (save(argv[2]) == 0) return 0;
		printf("dispadmin: %s runs now, but not after a restart: cannot write " CONF "\n", argv[2]);
		return 1;
	}
	if (sys_priocntl(0, 0, PC_GETDFLCL, name)) return 1;
	const char *says = "";
	for (int i = 0; i < NCLASS; i++)
		if (!strcmp(classes[i].name, name)) says = classes[i].says;
	printf("%s\t(%s)\n", name, says);
	return 0;
}
