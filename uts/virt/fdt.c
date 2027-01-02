/*
 * uts/virt/fdt.c -- how much memory does this virtual machine have, and where
 * is its clock chip?
 *
 * QEMU describes the machine in a device tree: nodes with properties, packed
 * into one block of big-endian words.  Of all that we want the `reg` property
 * (address and size) of two nodes, "memory" and "pl031".
 *
 * Where the tree is depends on the kernel file.  With kernel.img, x0 has its
 * address at the first instruction.  An ELF file, as the phone bundle has
 * (ADR-0005), gets nothing in x0, and the tree is at the start of memory if
 * there is 1 MB of room before the kernel.  That is why it starts at 0x40200000.
 * UEFI does not leave us one, and then the answers are PLAT_RAM_END and "no chip".
 */

#include <stddef.h>
#include <stdint.h>

#include "kappara/arch/fdt.h"
#include "kappara/core/string.h"
#include "platform.h"

uint64_t boot_x0;		/* set by boot.S; 0 with UEFI */

struct fdt_header {
	uint32_t magic, totalsize, off_struct, off_strings, off_reserved;
	uint32_t version, last_compatible, boot_cpu, size_strings, size_struct;
};

#define FDT_MAGIC	0xd00dfeedU
enum { FDT_BEGIN_NODE = 1, FDT_END_NODE = 2, FDT_PROP = 3, FDT_NOP = 4 };

static int starts_with(const char *s, const char *with)
{
	while (*with && *s == *with) { s++; with++; }
	return !*with;
}

static uint32_t be32(const uint32_t *p) { return __builtin_bswap32(*p); }

static const struct fdt_header *fdt_find(void)
{
	extern uint64_t efi_memmap_size;
	const uintptr_t places[] = { (uintptr_t)boot_x0, PLAT_RAM_BASE };
	if (efi_memmap_size) return NULL;
	for (int i = 0; i < 2; i++) {
		const struct fdt_header *h = (const void *)places[i];
		if (places[i] >= PLAT_RAM_BASE && !(places[i] & 7)
		 && be32(&h->magic) == FDT_MAGIC)
			return h;
	}
	return NULL;
}

/* `reg` of the first node whose name begins with `node`. */
static int find_reg(const char *node, uint64_t *at, uint64_t *size)
{
	const struct fdt_header *h = fdt_find();
	if (!h) return 0;
	const char *names = (const char *)h + be32(&h->off_strings);
	const uint32_t *p = (const void *)((const char *)h + be32(&h->off_struct));
	const uint32_t *end = p + be32(&h->size_struct) / 4;
	int inside = 0;
	while (p + 3 <= end) {
		uint32_t what = be32(p++);
		if (what == FDT_BEGIN_NODE) {
			const char *name = (const char *)p;
			inside = starts_with(name, node);
			p += kstrlen(name) / 4 + 1;
		} else if (what == FDT_END_NODE) {
			inside = 0;
		} else if (what == FDT_PROP) {
			uint32_t len = be32(p++);
			const char *name = names + be32(p++);
			if (inside && len >= 16 && !kstrcmp(name, "reg")) {
				*at   = (uint64_t)be32(p) << 32 | be32(p + 1);
				*size = (uint64_t)be32(p + 2) << 32 | be32(p + 3);
				return 1;
			}
			p += (len + 3) / 4;
		} else if (what != FDT_NOP) {
			break;
		}
	}
	return 0;
}

uintptr_t fdt_ram_end(void)
{
	uint64_t at, size;
	return find_reg("memory", &at, &size) && at == PLAT_RAM_BASE ? at + size : PLAT_RAM_END;
}

uintptr_t fdt_reg(const char *node)
{
	uint64_t at, size;
	return find_reg(node, &at, &size) ? at : 0;
}
