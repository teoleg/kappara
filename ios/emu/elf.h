/*
 * ios/emu/elf.h -- what is needed of ELF files; a Mac and an iPhone have no <elf.h>
 */
#ifndef EMU_ELF_H
#define EMU_ELF_H

#include <stdint.h>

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

#endif
