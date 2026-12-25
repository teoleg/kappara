/*
 * ios/emu/main.c -- the emulator as a program for a PC
 *
 *   emu [-smp N] [-m MB] [-disk FILE] [-model FILE] [-v] KERNEL
 *                         Ctrl-A x ends it
 *   emu -check FILE...    lists instructions in ELF files that it does not know
 */

#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#include "elf.h"
#include "emu.h"

static struct termios before;

static void restore(void) { tcsetattr(0, TCSANOW, &before); }

static void output(uint8_t c)
{
	while (write(1, &c, 1) < 0) { }
}

/* The terminal, until the machine stops. */
static void *keyboard(void *unused)
{
	(void)unused;
	uint8_t c;
	bool prefix = false;
	while (read(0, &c, 1) == 1) {
		if (prefix && (c == 'x' || c == 'X')) { machine_stop(); break; }
		prefix = !prefix && c == 1;
		if (!prefix) serial_input(&c, 1);
	}
	return NULL;
}

static const uint8_t *checked;
static uint64_t checked_va;
static void tell(size_t i, uint32_t w)
{
	/* Data between functions looks like instructions that do not exist: udf. */
	printf("%lx: %08x\n", (unsigned long)(checked_va + 4 * i), w);
}

static int check(int n, char **files)
{
	unsigned unknown = 0;
	for (; n; n--, files++) {
		size_t size;
		checked = emu_map_file(*files, &size);
		if (!checked) { perror(*files); return 1; }
		const struct elf *e = (const void *)checked;
		const struct section *s = (const void *)(checked + e->shoff);
		for (int i = 0; i < e->shnum; i++, s++) {
			if (s->type != 1 || !(s->flags & 4)) continue;
			checked_va = s->addr;
			unknown += decode_unknown((const void *)(checked + s->offset),
			                          s->size / 4, tell);
		}
	}
	printf("%u unknown\n", unknown);
	return unknown != 0;
}

int main(int argc, char **argv)
{
	unsigned cpus = 1, mb = 256;
	const char *kernel = NULL, *file = NULL, *model = NULL;
	if (argc > 2 && !strcmp(argv[1], "-check")) return check(argc - 2, argv + 2);
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-smp") && i + 1 < argc) cpus = (unsigned)atoi(argv[++i]);
		else if (!strcmp(argv[i], "-m") && i + 1 < argc) mb = (unsigned)atoi(argv[++i]);
		else if (!strcmp(argv[i], "-disk") && i + 1 < argc) file = argv[++i];
		else if (!strcmp(argv[i], "-model") && i + 1 < argc) model = argv[++i];
		else if (!strcmp(argv[i], "-v")) machine.verbose = 1;
		else kernel = argv[i];
	}
	if (!kernel) {
		fprintf(stderr, "usage: emu [-smp 1..4] [-m MB] [-disk FILE] [-model FILE] [-v] KERNEL\n"
		                "       emu -check ELF-FILE...\n");
		return 1;
	}
	const struct machine_parts parts = { cpus, mb, kernel, file, model };
	const char *wrong = machine_new(&parts);
	if (wrong) {
		fprintf(stderr, "emu: %s\n", wrong);
		return 1;
	}
	serial_output = output;
	if (isatty(0)) {
		struct termios raw;
		tcgetattr(0, &before);
		atexit(restore);
		raw = before;
		cfmakeraw(&raw);
		tcsetattr(0, TCSANOW, &raw);
	}
	pthread_t keys;
	pthread_create(&keys, NULL, keyboard, NULL);
	machine_run();
	return 0;
}
