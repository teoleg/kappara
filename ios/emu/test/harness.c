/*
 * ios/emu/test/harness.c -- run single instructions and print what they do
 *
 * tools/test-emulator.py makes a list of random instructions and links it to this
 * program, which needs no operating system.  Each instruction runs with several
 * sets of registers.  Then a number is printed that depends on all registers, the
 * flags, and the memory around the address.  QEMU and ios/emu must print the same.
 *
 * With one instruction in the list, everything is printed (DUMP).
 */

#include <stddef.h>
#include <stdint.h>

struct state {
	uint64_t x[31], sp, nzcv, esr;		/* esr: out only; 0: no exception */
	uint64_t v[64];
};

struct test { uint32_t word, seed; uint16_t kind; uint8_t rn, rm; };	/* kind 1: memory */
extern const struct test tests[];
extern const unsigned ntests;
extern const struct state inputs[];
extern const unsigned ninputs;

struct state in __attribute__((aligned(16))), out __attribute__((aligned(16)));
uint8_t memory[8192] __attribute__((aligned(4096)));
const uint64_t map[512] __attribute__((aligned(4096))) = { 0x00000405, 0x40000701 };
extern uint32_t slot[];
void run(void);

#define ALL30	"0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29"
#define ALL32	ALL30 ",30,31"

__asm__ (
"	.section .text.start, \"ax\"\n"
"	.global _start\n"
"_start:\n"
"	ldr	x0, =stack_top\n"
"	mov	sp, x0\n"
"	mov	x0, #(3 << 20)\n"
"	msr	cpacr_el1, x0\n"
"	ldr	x0, =vectors\n"
"	msr	vbar_el1, x0\n"
	/* Map memory to itself as normal memory: without that, an access that is not
	 * aligned is an exception.  Blocks of 1 GB; the first one has the devices. */
"	ldr	x0, =0xff\n"			/* attributes 0: normal, 1: device */
"	msr	mair_el1, x0\n"
"	ldr	x0, =0x803519\n"		/* 39 bits, 4 KB pages, cached, no TTBR1 */
"	msr	tcr_el1, x0\n"
"	ldr	x0, =map\n"
"	msr	ttbr0_el1, x0\n"
"	dsb	sy\n"
"	isb\n"
"	mrs	x0, sctlr_el1\n"
"	mov	x1, #0x1005\n"			/* I, C, M */
"	orr	x0, x0, x1\n"
"	msr	sctlr_el1, x0\n"
"	isb\n"
"	bl	main\n"
"	ldr	x0, =0x84000008\n"		/* PSCI: switch off */
"	hvc	#0\n"
"1:	b	1b\n"

"	.text\n"
"	.global run\n"
"run:\n"
"	stp	x29, x30, [sp, #-96]!\n"
"	stp	x19, x20, [sp, #16]\n"
"	stp	x21, x22, [sp, #32]\n"
"	stp	x23, x24, [sp, #48]\n"
"	stp	x25, x26, [sp, #64]\n"
"	stp	x27, x28, [sp, #80]\n"
"	ldr	x0, =saved_sp\n"
"	mov	x1, sp\n"
"	str	x1, [x0]\n"
"	ldr	x30, =in\n"
"	add	x0, x30, #272\n"
"	.irp	n, " ALL32 "\n"
"	ldr	q\\n, [x0], #16\n"
"	.endr\n"
"	ldp	x0, x1, [x30, #248]\n"
"	mov	sp, x0\n"
"	msr	nzcv, x1\n"
"	.irp	n, " ALL30 "\n"
"	ldr	x\\n, [x30, #8 * \\n]\n"
"	.endr\n"
"	ldr	x30, [x30, #240]\n"
"	.global slot\n"
"slot:	nop\n"
"	b	after\n"
"	b	taken\n"
"	.quad	0x8877665544332211, 0xffeeddccbbaa9988, 0x0123456789abcdef\n"
"taken:	add	x0, x0, #1\n"
"after:	msr	tpidr_el1, x30\n"
"	ldr	x30, =out\n"
"	str	xzr, [x30, #264]\n"
"store:\n"
"	.irp	n, " ALL30 "\n"
"	str	x\\n, [x30, #8 * \\n]\n"
"	.endr\n"
"	mrs	x0, tpidr_el1\n"
"	mov	x1, sp\n"
"	mrs	x2, nzcv\n"
"	stp	x0, x1, [x30, #240]\n"
"	str	x2, [x30, #256]\n"
"	add	x0, x30, #272\n"
"	.irp	n, " ALL32 "\n"
"	str	q\\n, [x0], #16\n"
"	.endr\n"
"	ldr	x0, =saved_sp\n"
"	ldr	x0, [x0]\n"
"	mov	sp, x0\n"
"	ldp	x19, x20, [sp, #16]\n"
"	ldp	x21, x22, [sp, #32]\n"
"	ldp	x23, x24, [sp, #48]\n"
"	ldp	x25, x26, [sp, #64]\n"
"	ldp	x27, x28, [sp, #80]\n"
"	ldp	x29, x30, [sp], #96\n"
"	ret\n"
/* The instruction caused an exception.  The flags are in SPSR. */
"trapped:\n"
"	msr	tpidr_el1, x30\n"
"	mrs	x30, spsr_el1\n"
"	msr	nzcv, x30\n"
"	ldr	x30, =out\n"
"	str	x0, [x30, #264]\n"
"	msr	tpidr_el0, x0\n"
"	mrs	x0, esr_el1\n"
"	str	x0, [x30, #264]\n"
"	mrs	x0, tpidr_el0\n"
"	b	store\n"
"	.balign	2048\n"
"vectors:\n"
"	.rept	16\n"
"	.balign	128\n"
"	b	trapped\n"
"	.endr\n"
"	.bss\n"
"	.balign	16\n"
"saved_sp: .space 16\n"
"	.space	16384\n"
"stack_top:\n"
"	.text\n"
);

static void putch(char c) { *(volatile uint32_t *)0x09000000 = (uint32_t)c; }
static void puthex(uint64_t v, int digits)
{
	while (digits--) putch("0123456789abcdef"[v >> 4 * digits & 15]);
}

static uint64_t hash(uint64_t h, const void *p, size_t bytes)
{
	const uint64_t *w = p;
	for (size_t i = 0; i < bytes / 8; i++) {
		h ^= w[i];
		h *= 0x9e3779b97f4a7c15UL;
		h ^= h >> 29;
	}
	return h;
}

static void copy(void *to, const void *from, size_t bytes)
{
	uint64_t *t = to;
	const uint64_t *f = from;
	for (size_t i = 0; i < bytes / 8; i++) t[i] = f[i];
}

static void dump(const struct state *s)
{
	const uint64_t *all = (const uint64_t *)s;
	for (int i = 0; i < 34; i++) { puthex(all[i], 16); putch(i % 4 == 3 ? '\n' : ' '); }
	putch('\n');
	for (int i = 0; i < 32; i++) {
		puthex(s->v[2 * i + 1], 16);
		puthex(s->v[2 * i], 16);
		putch(i % 2 ? '\n' : ' ');
	}
}

int main(void)
{
	for (unsigned i = 0; i < ntests; i++) {
		const struct test *t = &tests[i];
		uint64_t h = 0;
		slot[0] = t->word;
		__asm__ volatile ("dc cvau, %0; dsb ish; ic ivau, %0; dsb ish; isb" :: "r"(slot));
		for (unsigned k = 0; k < NSETS; k++) {
			copy(&in, &inputs[(t->seed * 7 + k * 13) % ninputs], sizeof in);
			if (t->kind == 1) {
				for (unsigned m = 0; m < 512; m++)
					((uint64_t *)memory)[256 + m] = (t->seed + k + m) * 0x9e3779b97f4a7c15UL;
				in.x[t->rm] = (in.x[t->rm] & 31) * 8;	/* a register offset */
				in.x[t->rn] = (uint64_t)(memory + 4096);
			}
			run();
			h = hash(h, &out, sizeof out);
			if (t->kind == 1) h = hash(h, memory + 2048, 4096);
			if (DUMP) {
				dump(&in);
				putch('>'); putch('\n');
				dump(&out);
			}
		}
		puthex(t->word, 8);
		putch(' ');
		puthex(h, 16);
		if (out.esr) { putch(' '); putch('E'); puthex(out.esr >> 26, 2); }
		putch('\n');
	}
	return 0;
}
