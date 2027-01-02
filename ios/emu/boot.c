/*
 * ios/emu/boot.c -- put a machine together and start it: for the PC and for the iPhone app
 */

#include <fcntl.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../../include/kappara/abi/elf.h"
#include "emu.h"
#include "net.h"

/* A file, only to read; NULL if that does not work. */
int start_thread(pthread_t *t, void *(*does)(void *), void *with)
{
	pthread_attr_t a;
	pthread_attr_init(&a);
#ifdef __APPLE__
	pthread_attr_set_qos_class_np(&a, QOS_CLASS_USER_INITIATED, 0);
#endif
	const int error = pthread_create(t, &a, does, with);
	pthread_attr_destroy(&a);
	return error;
}

void *emu_map_file(const char *path, size_t *size)
{
	struct stat st;
	int fd = open(path, O_RDONLY);
	if (fd < 0 || fstat(fd, &st) < 0) { if (fd >= 0) close(fd); return NULL; }
	void *p = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
	close(fd);
	if (p == MAP_FAILED) return NULL;
	*size = (size_t)st.st_size;
	return p;
}

/* A device tree that says two things: how much memory there is, and where the clock chip is
 * (uts/virt/fdt.c). */
static void device_tree(uint32_t *t)
{
	static const uint32_t words[] = {
		0xd00dfeed, 0, 0, 0, 0x28, 17, 16, 0, 0, 0,	/* header, filled in below */
		0, 0, 0, 0,					/* nothing reserved */
		1, 0,						/* the root, "" */
		1, 0x6d656d6f, 0x72790000,			/* "memory" */
		3, 16, 0, 0, RAM_BASE, 0, 0,			/* reg = address, size */
		2,
		1, 0x706c3033, 0x31000000,			/* "pl031" */
		3, 16, 0, 0, CLOCK_CHIP, 0, PAGE,
		2, 2, 9,
		0x72656700,					/* the names: "reg" */
	};
	enum { n = sizeof words / 4 };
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

/* An ELF file or an Image.  Returns where to start, or 0. */
static uint64_t load_kernel(const char *path)
{
	size_t size;
	const uint8_t *f = emu_map_file(path, &size);
	if (!f) return 0;
	const Elf64_Ehdr *e = (const void *)f;
	uint64_t entry = 0;
	if (size > sizeof *e && !memcmp(e->e_ident, "\177ELF", 4)) {
		const Elf64_Phdr *p = (const void *)(f + e->e_phoff);
		for (int i = 0; i < e->e_phnum; i++, p++) {
			if (p->p_type != PT_LOAD) continue;
			uint8_t *to = ram_at(p->p_paddr);
			if (!to || p->p_memsz > machine.ram_size - (p->p_paddr - RAM_BASE)) return 0;
			memcpy(to, f + p->p_offset, p->p_filesz);
		}
		entry = e->e_entry;
	} else if (size > 64 && !memcmp(f + 0x38, "ARM\x64", 4)) {
		uint64_t offset;
		memcpy(&offset, f + 8, 8);
		if (offset + size > machine.ram_size) return 0;
		memcpy(machine.ram + offset, f, size);
		entry = RAM_BASE + offset;
	} else {
		return 0;
	}
	munmap((void *)f, size);
	return entry;
}

/* Returns NULL, or what is wrong. */
const char *machine_new(const struct machine_parts *p)
{
	const uint64_t most = p->model ? MODEL_BASE - RAM_BASE : 3072UL << 20;
	machine.ram_size = (uint64_t)p->megabytes << 20;
	if (!p->cpus || p->cpus > MAX_CPUS) return "too many CPUs";
	if (machine.ram_size < 64 << 20 || machine.ram_size > most)
		return p->model ? "with a model, 64 to 512 MB" : "64 to 3072 MB";
	machine.ram = mmap(NULL, machine.ram_size, PROT_READ | PROT_WRITE,
	                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (machine.ram == MAP_FAILED) return "there is too little memory";
	device_tree((uint32_t *)machine.ram);
	if (p->disk && disk_open(p->disk) < 0) return "cannot use the disk";
	machine.rom = NULL;
	machine.rom_size = 0;
	if (p->model && model_open(p->model) < 0) return "cannot use the model";

	for (unsigned i = 0; i < p->cpus; i++) machine.cpus[i] = cpu_new(i);
	struct cpu *first = machine.cpus[0];
	first->pc = load_kernel(p->kernel);
	if (!first->pc) return "cannot use the kernel";
	first->x[0] = RAM_BASE;
	first->on = 1;
	machine.net  = p->net && net_start() == 0;
	machine.stop = machine.again = 0;
	machine.ncpus = p->cpus;
	devices_init();
	return NULL;
}

void machine_run(void)
{
	cpu_run(machine.cpus[0]);
	for (unsigned i = 1; i < machine.ncpus; i++)
		if (machine.cpus[i]->on) pthread_join(machine.cpus[i]->thread, NULL);
}

void machine_free(void)
{
	devices_free();
	munmap(machine.ram, machine.ram_size);
	machine.ram = NULL;
}
