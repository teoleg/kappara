/*
 * ios/emu/main.c -- the emulator as a program for a PC
 *
 *   emu [-smp N] [-m MB] [-disk FILE] [-model FILE] [-v] KERNEL
 *                         Ctrl-A x ends it
 *   emu -check FILE...    lists instructions in ELF files that it does not know
 */

#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

#include "emu.h"

/* What is needed of ELF files; a Mac has no <elf.h>. */
struct elf {
	uint8_t  ident[16];
	uint16_t type, machine;
	uint32_t version;
	uint64_t entry, phoff, shoff;
	uint32_t flags;
	uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};
struct segment {
	uint32_t type, flags;		/* 1: load it */
	uint64_t offset, vaddr, paddr, filesz, memsz, align;
};
struct section {
	uint32_t name, type;		/* 1: bytes from the file */
	uint64_t flags, addr, offset, size;	/* flag 4: code */
	uint32_t link, info;
	uint64_t addralign, entsize;
};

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

static void *map_file(const char *path, size_t *size)
{
	struct stat st;
	int fd = open(path, O_RDONLY);
	if (fd < 0 || fstat(fd, &st) < 0) { perror(path); exit(1); }
	void *p = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
	if (p == MAP_FAILED) { perror(path); exit(1); }
	close(fd);
	*size = (size_t)st.st_size;
	return p;
}

/* A device tree that says one thing: how much memory there is (uts/virt/fdt.c). */
static void device_tree(uint32_t *t)
{
	static const uint32_t words[] = {
		0xd00dfeed, 0, 0, 0, 0x28, 17, 16, 0, 0, 0,	/* header, filled in below */
		0, 0, 0, 0,					/* nothing reserved */
		1, 0,						/* the root, "" */
		1, 0x6d656d6f, 0x72790000,			/* "memory" */
		3, 16, 0, 0, RAM_BASE, 0, 0,			/* reg = address, size */
		2, 2, 9,
		0x72656700,					/* the names: "reg" */
	};
	const unsigned n = sizeof words / 4;
	uint32_t w[n];
	memcpy(w, words, sizeof w);
	w[1] = n * 4;			/* all */
	w[2] = 14 * 4;			/* where the nodes are */
	w[3] = (n - 1) * 4;		/* and the names */
	w[8] = 4;
	w[9] = (n - 15) * 4;
	w[24] = (uint32_t)(machine.ram_size >> 32);
	w[25] = (uint32_t)machine.ram_size;
	for (unsigned i = 0; i < n; i++) t[i] = __builtin_bswap32(w[i]);
}

/* An ELF file or an Image.  Returns where to start. */
static uint64_t load_kernel(const char *path)
{
	size_t size;
	const uint8_t *f = map_file(path, &size);
	const struct elf *e = (const void *)f;
	uint64_t entry = 0;
	if (size > sizeof *e && !memcmp(e->ident, "\177ELF", 4)) {
		const struct segment *p = (const void *)(f + e->phoff);
		for (int i = 0; i < e->phnum; i++, p++) {
			if (p->type != 1) continue;
			uint8_t *to = ram_at(p->paddr);
			if (!to || p->memsz > machine.ram_size - (p->paddr - RAM_BASE)) {
				fprintf(stderr, "%s does not fit in memory\n", path);
				exit(1);
			}
			memcpy(to, f + p->offset, p->filesz);
		}
		entry = e->entry;
	} else if (size > 64 && !memcmp(f + 0x38, "ARM\x64", 4)) {
		uint64_t offset;
		memcpy(&offset, f + 8, 8);
		if (offset + size > machine.ram_size) {
			fprintf(stderr, "%s does not fit in memory\n", path);
			exit(1);
		}
		memcpy(machine.ram + offset, f, size);
		entry = RAM_BASE + offset;
	} else {
		fprintf(stderr, "%s is not a kernel\n", path);
		exit(1);
	}
	munmap((void *)f, size);
	return entry;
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
		checked = map_file(*files, &size);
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
	if (!kernel || !cpus || cpus > MAX_CPUS || mb < 64 || mb > 3072) {
		fprintf(stderr, "usage: emu [-smp 1..4] [-m MB] [-disk FILE] [-model FILE] [-v] KERNEL\n"
		                "       emu -check ELF-FILE...\n");
		return 1;
	}
	machine.ram_size = (uint64_t)mb << 20;
	machine.ram = mmap(NULL, machine.ram_size, PROT_READ | PROT_WRITE,
	                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (machine.ram == MAP_FAILED) { perror("memory"); return 1; }
	device_tree((uint32_t *)machine.ram);
	if (file && disk_open(file) < 0) { perror(file); return 1; }
	if (model && mb > (MODEL_BASE - RAM_BASE) >> 20) {
		fprintf(stderr, "with a model, -m can be at most %lu\n", (MODEL_BASE - RAM_BASE) >> 20);
		return 1;
	}
	if (model && model_open(model) < 0) { perror(model); return 1; }

	machine.ncpus = cpus;
	for (unsigned i = 0; i < cpus; i++) machine.cpus[i] = cpu_new(i);
	struct cpu *first = machine.cpus[0];
	first->pc = load_kernel(kernel);
	first->x[0] = RAM_BASE;
	first->on = 1;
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
	devices_init();
	cpu_run(first);
	return 0;
}
