/*
 * ios/emu/mmu.c -- page tables, TLB and exceptions
 */

#include <stdio.h>
#include <string.h>

#include "emu.h"

/* ---- exceptions ---------------------------------------------------- */

uint64_t get_nzcv(const struct cpu *s)
{
	return (s->nf >> 63) << 31 | (uint64_t)!s->zf << 30 | s->cf << 29
	     | (s->vf >> 63) << 28;
}

void set_nzcv(struct cpu *s, uint64_t v)
{
	s->nf = v << 32;
	s->zf = !(v >> 30 & 1);
	s->cf = v >> 29 & 1;
	s->vf = v << 35;
}

void set_cpacr(struct cpu *s, uint64_t v)
{
	unsigned fpen = v >> 20 & 3;
	s->cpacr = v;
	s->fp_ok = fpen == 3 || (fpen == 1 && s->el == 1);
}

/* Go to another exception level or another stack pointer. */
void set_mode(struct cpu *s, unsigned el, unsigned spsel)
{
	s->sp[s->el && s->spsel] = s->x[REG_SP];
	s->el    = el;
	s->spsel = spsel;
	s->x[REG_SP] = s->sp[el && spsel];
	s->tlb   = s->tlbs[el];
	s->itlb  = s->itlbs[el];
	set_cpacr(s, s->cpacr);
}

static void enter(struct cpu *s, unsigned vector, uint64_t elr)
{
	s->spsr = get_nzcv(s) | s->daif | s->el << 2 | (s->el && s->spsel);
	s->elr  = elr;
	vector += s->el == 0 ? 0x400 : s->spsel ? 0x200 : 0;
	set_mode(s, 1, 1);
	s->daif = 0x3c0;
	s->pc   = s->vbar + vector;
}

void raise_sync(struct cpu *s, uint32_t esr, uint64_t far, uint64_t elr)
{
	unsigned ec = esr >> 26;
	/* Instruction and data aborts have a code for each side. */
	if ((ec == 0x20 || ec == 0x24) && s->el == 1) esr += 1u << 26;
	s->esr = esr;
	if (ec == 0x20 || ec == 0x22 || ec == 0x24) s->far = far;
	enter(s, 0, elr);
}

void raise_irq(struct cpu *s)
{
	enter(s, 0x80, s->pc);
}

/* ---- translation --------------------------------------------------- */

#define FAULT_TRANSLATION	0x04	/* + level */
#define FAULT_ACCESS_FLAG	0x08
#define FAULT_PERMISSION	0x0c
#define FAULT_EXTERNAL		0x10

struct mapping { uint64_t pa; bool read, write, exec; };

/* Walk the tables.  Returns 0 or the fault status code. */
static unsigned translate(struct cpu *s, uint64_t va, struct mapping *m)
{
	*m = (struct mapping){ va, true, true, true };
	if (!(s->sctlr & 1)) return 0;

	unsigned bits = 64 - (s->tcr & 0x3f);
	/* The upper half, TTBR1, is switched off in kappara (EPD1). */
	if (bits < 64 && va >> bits) return FAULT_TRANSLATION;
	int level = bits > 39 ? 0 : bits > 30 ? 1 : 2;
	uint64_t table = s->ttbr0 & 0xfffffffff000UL;
	bool no_el0 = false, read_only = false, uxn = false, pxn = false;
	uint64_t e;
	unsigned shift;
	for (;; level++) {
		shift = 39 - 9 * level;
		const uint64_t *t = ram_at(table);
		if (!t) return FAULT_EXTERNAL;
		e = __atomic_load_n(&t[va >> shift & 511], __ATOMIC_ACQUIRE);
		if (!(e & 1)) return FAULT_TRANSLATION + level;
		if (level == 3) {
			if (!(e & 2)) return FAULT_TRANSLATION + level;
			break;
		}
		if (!(e & 2)) {
			if (level == 0) return FAULT_TRANSLATION + level;
			break;
		}
		no_el0    |= e >> 61 & 1;
		read_only |= e >> 62 & 1;
		uxn       |= e >> 60 & 1;
		pxn       |= e >> 59 & 1;
		table = e & 0xfffffffff000UL;
	}
	if (!(e >> 10 & 1)) return FAULT_ACCESS_FLAG + level;
	uint64_t in_block = (1UL << shift) - 1;
	m->pa      = (e & 0xfffffffff000UL & ~in_block) | (va & in_block);
	no_el0    |= !(e >> 6 & 1);
	read_only |= e >> 7 & 1;
	uxn       |= e >> 54 & 1;
	pxn       |= e >> 53 & 1;
	if (s->el == 0) {
		m->read  = !no_el0;
		m->write = !no_el0 && !read_only;
		m->exec  = !no_el0 && !uxn;
	} else {
		m->write = !read_only;
		/* What programs can write, the kernel cannot run. */
		m->exec  = !pxn && (no_el0 || read_only);
	}
	return 0;
}

static unsigned last_level(struct cpu *s, uint64_t va)
{
	/* Only for the code of a permission fault, so it may be slow. */
	uint64_t table = s->ttbr0 & 0xfffffffff000UL;
	for (int level = 64 - (s->tcr & 0x3f) > 39 ? 0 : 1; level < 3; level++) {
		const uint64_t *t = ram_at(table);
		uint64_t e = t ? t[va >> (39 - 9 * level) & 511] : 0;
		if (!(e & 2)) return level;
		table = e & 0xfffffffff000UL;
	}
	return 3;
}

/* Physical address for an access.  False if it raised an exception. */
static bool where(struct cpu *s, uint64_t va, enum access how, uint64_t *pa)
{
	struct mapping m;
	unsigned fault = translate(s, va, &m);
	if (!fault && !(how == READ ? m.read : how == WRITE ? m.write : m.exec))
		fault = FAULT_PERMISSION + last_level(s, va);
	if (fault) {
		raise_sync(s, ESR(how == EXEC ? 0x20 : 0x24,
		                  fault | (how == WRITE ? 1u << 6 : 0)), va, s->pc);
		return false;
	}
	*pa = m.pa;
	const uint8_t *host = ram_at(m.pa & ~(PAGE - 1));
	if (!host && (host = rom_at(m.pa & ~(PAGE - 1)))) m.write = false;
	if (host && how != EXEC) {
		struct tlbe *e = &s->tlb[va / PAGE % TLB_SIZE];
		uint64_t page = va & ~(PAGE - 1);
		*e = (struct tlbe){ m.read ? page : NO_PAGE, m.write ? page : NO_PAGE,
		                    (uintptr_t)host - page, 0 };
	}
	return true;
}

void tlb_clear(struct cpu *s)
{
	for (int el = 0; el < 2; el++) {
		for (int i = 0; i < TLB_SIZE; i++)
			s->tlbs[el][i].r = s->tlbs[el][i].w = NO_PAGE;
		for (int i = 0; i < ITLB_SIZE; i++)
			s->itlbs[el][i].tag = NO_PAGE;
	}
}

/* ---- accesses that the TLB does not answer ------------------------- */

bool mem_read(struct cpu *s, uint64_t va, unsigned size, void *to)
{
	while (size) {
		uint64_t pa;
		unsigned n = PAGE - va % PAGE;
		if (n > size) n = size;
		if (!where(s, va, READ, &pa)) return false;
		const void *host = ram_at(pa);
		if (!host) host = rom_at(pa);
		if (host) {
			memcpy(to, host, n);
		} else {
			if (n > 8) n = 8;
			uint64_t v = device_read(s, pa, n);
			memcpy(to, &v, n);
		}
		va += n;
		size -= n;
		to = (char *)to + n;
	}
	return true;
}

bool mem_write(struct cpu *s, uint64_t va, unsigned size, const void *from)
{
	uint64_t pa;
	/* Nothing may change if the second of two pages is missing. */
	if (va / PAGE != (va + size - 1) / PAGE && !where(s, va + size - 1, WRITE, &pa))
		return false;
	while (size) {
		unsigned n = PAGE - va % PAGE;
		if (n > size) n = size;
		if (!where(s, va, WRITE, &pa)) return false;
		void *host = ram_at(pa);
		if (host) {
			memcpy(host, from, n);
		} else {
			uint64_t v = 0;
			if (n > 8) n = 8;
			memcpy(&v, from, n);
			device_write(s, pa, n, v);
		}
		va += n;
		size -= n;
		from = (const char *)from + n;
	}
	return true;
}

/* Where the bytes are in the host, for atomic accesses and for code. */
void *mem_host(struct cpu *s, uint64_t va, unsigned size, enum access how)
{
	uint64_t pa;
	if (va % size && how != EXEC) {
		raise_sync(s, ESR(0x24, 0x21 | (how == WRITE ? 1u << 6 : 0)), va, s->pc);
		return NULL;
	}
	if (!where(s, va, how, &pa)) return NULL;
	void *host = ram_at(pa);
	if (!host)
		raise_sync(s, ESR(how == EXEC ? 0x20 : 0x24, FAULT_EXTERNAL), va, s->pc);
	return host;
}
