/*
 * ios/emu/emu.h -- an ARM computer that is just big enough for kappara
 * ====================================================================
 *
 * iOS lets an app neither use the processor's privileged modes nor make
 * machine code (ADR-0007), so this is an interpreter in plain C.  To kappara it
 * looks like QEMU's `virt` machine with one to four Cortex-A72 without the
 * parts that kappara does not use.  An instruction that it does not know is an
 * undefined instruction, and is also reported on stderr.
 *
 *   cpu.c      decodes and runs instructions
 *   simd.c     what the vector instructions compute
 *   mmu.c      page tables, TLB, exceptions
 *   devices.c  what is at which address
 *   dev/       the devices: each is the other half of a driver of kappara, with the same name
 *   net.c      the network behind the card: a router that uses the host's sockets
 *   model.c    the language model, computed by the host
 *   boot.c     putting the machine together
 *   main.c     the program for a PC
 *
 * How it is fast without making machine code.  An instruction is decoded once,
 * into a struct op: a function and its operands.  Every such function ends with
 * a jump to the function of the next op, so there is no loop around them, and the
 * host's branch predictor sees a different jump for each.  A page of code is
 * an array of ops, so a branch inside a page is an addition.
 *
 * Each CPU is a thread of the host.
 */
#ifndef KAPPARA_EMU_H
#define KAPPARA_EMU_H

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Where the memory, the devices and the model are, kappara says (ADR-0042). */
#include "../../include/kappara/io/modeldev.h"
#include "../../uts/aarch64/platform/virt.h"

#define likely(x)	__builtin_expect(!!(x), 1)
#define unlikely(x)	__builtin_expect(!!(x), 0)

#define RAM_BASE	PLAT_RAM_BASE
#define CLOCK_CHIP	0x09010000UL	/* kappara learns that from the device tree, see boot.c */
#define PAGE		4096UL
#define MAX_CPUS	4

struct cpu;
struct op;
typedef void op_fn(struct cpu *s, const struct op *o);

struct op {
	op_fn  *fn;
	uint8_t a, b, c, d;	/* mostly registers: destination, then sources */
	int32_t imm;
};

/* One page of code.  The op after the last goes on to the next page. */
struct page {
	struct op       ops[PAGE / 4 + 1];
	const uint32_t *code;
	uint64_t        pa;
};

/* A TLB entry matches if r or w is the address of the page.  Then the address
 * of the byte in the host is the virtual address + add. */
struct tlbe  { uint64_t r, w; uintptr_t add, unused; };
struct itlbe { uint64_t tag; struct page *page; };
#define NO_PAGE		1UL		/* a tag that matches nothing */
#define TLB_SIZE	512
#define ITLB_SIZE	128

union vreg {
	uint64_t d[2];
	uint32_t s[4];
	uint16_t h[8];
	uint8_t  b[16];
	int64_t  sd[2];
	int32_t  ss[4];
	int16_t  sh[8];
	int8_t   sb[16];
	float    f[4];
	double   g[2];
};

/* Places in x[] beyond x0..x30.  The decoder picks the right one for register
 * number 31, so that the functions need not ask. */
#define REG_ZERO	31		/* always read, never written */
#define REG_SP		32
#define REG_TRASH	33		/* only written */

struct cpu {
	uint64_t      x[34];
	uint64_t      nf, zf, cf, vf;	/* N and V: bit 63.  Z: zf == 0.  C: 0 or 1 */
	struct tlbe  *tlb;		/* those of the current exception level */
	struct itlbe *itlb;
	struct page  *page;		/* where the running op is ... */
	uint64_t      page_va;		/* ... and its virtual address */
	int           attention;	/* atomic; leave the ops, see cpu_run */
	int           fp_ok;		/* FP and SIMD do not trap */
	uint64_t      pc;		/* valid only outside the ops */
	union vreg    v[32];

	/* Processor state other than the flags. */
	unsigned el, spsel, daif;	/* daif as in the register: bits 9..6 */
	uint64_t sp[2];			/* SP_EL0, SP_EL1; the current one is in x[] */
	uint64_t elr, spsr, esr, far, vbar, sctlr, tcr, ttbr0, ttbr1, mair, cpacr;
	uint64_t tpidr_el0, tpidrro_el0, tpidr_el1, cntkctl, contextidr, par, fpcr, fpsr;
	uint64_t mdscr;

	/* Exclusive loads: the address in the host and what was there. */
	void    *ex_at;
	unsigned ex_size;
	uint64_t ex_val[2];

	/* Timer and interrupts; everything here is under machine.lock. */
	uint64_t cntp_cval, cntp_ctl, cntv_cval, cntv_ctl;
	uint32_t private_pending, private_enabled;	/* interrupts 0..31 */
	int      irq_active, igrpen;
	uint64_t pmr;

	int      irq_later;		/* attention was asked for with IRQs masked */
	int      idle;			/* atomic; waits in WFI */
	int      flush;			/* atomic; FLUSH_*, asked for by any CPU */
	pthread_cond_t wake;		/* with machine.lock */

	unsigned  id;
	int       on;
	pthread_t thread;

	/* Decoded code.  Each CPU has its own, so there are no locks. */
	struct page **by_pfn;		/* for every page of RAM */
	struct page **pool;
	unsigned      pool_used, pool_size;

	struct tlbe  tlbs[2][TLB_SIZE];
	struct itlbe itlbs[2][ITLB_SIZE];
};

#define FLUSH_TLB	1
#define FLUSH_CODE	2

struct machine {
	uint8_t        *ram;
	uint64_t        ram_size;
	const uint8_t  *rom;		/* the model at MODEL_BASE, or NULL */
	uint64_t        rom_size;
	unsigned        ncpus;
	struct cpu     *cpus[MAX_CPUS];
	pthread_mutex_t lock;		/* devices, interrupts, WFI */
	pthread_cond_t  busy;		/* a CPU left WFI: the ticker has work */
	int             stop;		/* atomic; the machine is switched off, */
	int             again;		/* and wants to be switched on again */
	int             net;		/* it has a network card */
	int             verbose;
};
extern struct machine machine;

/* cpu.c */
void cpu_run(struct cpu *s);		/* returns when the machine stops */
struct cpu *cpu_new(unsigned id);
void cpu_free(struct cpu *s);
void cpu_kick(struct cpu *s);		/* look at interrupts and flushes soon */
void cpu_flush(struct cpu *s, int what, bool everywhere);
const char *cpu_says(void);		/* the processor that programs in the machine find */
unsigned decode_unknown(const uint32_t *code, size_t n, void (*tell)(size_t, uint32_t));

/* simd.c.  False: no such instruction. */
bool simd_compute(union vreg *v, uint64_t *x, uint32_t w);
bool fp_compute(struct cpu *s, uint32_t w);

/* mmu.c.  Those that return false or NULL have raised an exception, for the
 * instruction at s->pc. */
enum access { READ, WRITE, EXEC };
bool  mem_read(struct cpu *s, uint64_t va, unsigned size, void *to);
bool  mem_write(struct cpu *s, uint64_t va, unsigned size, const void *from);
void *mem_host(struct cpu *s, uint64_t va, unsigned size, enum access how);
void  tlb_clear(struct cpu *s);
void  raise_sync(struct cpu *s, uint32_t esr, uint64_t far, uint64_t elr);
void  raise_irq(struct cpu *s);
void  set_mode(struct cpu *s, unsigned el, unsigned spsel);
void  set_cpacr(struct cpu *s, uint64_t v);
uint64_t get_nzcv(const struct cpu *s);
void  set_nzcv(struct cpu *s, uint64_t v);

#define ESR(ec, iss)	((uint32_t)(ec) << 26 | 1u << 25 | (uint32_t)(iss))

/* RAM at physical address pa, or NULL. */
static inline void *ram_at(uint64_t pa)
{
	return pa - RAM_BASE < machine.ram_size ? machine.ram + (pa - RAM_BASE) : NULL;
}

/* The same in the model, which can only be read. */
static inline const void *rom_at(uint64_t pa)
{
	return pa - MODEL_BASE < machine.rom_size ? machine.rom + (pa - MODEL_BASE) : NULL;
}

/* boot.c */
struct machine_parts {
	unsigned    cpus, megabytes;
	const char *kernel, *disk, *model;	/* files; NULL: without the last two */
	int         net;		/* 1: with a network, see net.c */
};
const char *machine_new(const struct machine_parts *p);	/* NULL, or what is wrong */
void        machine_run(void);			/* until it is switched off */
void        machine_free(void);			/* then: ready for another machine_new */
void       *emu_map_file(const char *path, size_t *size);

/* model.c */
struct model_req;
struct model_ans;
int  model_open(const char *path);	/* maps it once; later calls only forget all texts */
enum { NOW_IDLE, NOW_READS, NOW_WRITES };
struct model_speed {
	double read, write;		/* tokens per second, lately; 0: not known yet */
	int    does, tokens;		/* what it does now, and how many tokens that were so far */
};
struct model_speed model_speed(void);
/* What the model did since it was opened: its tokens, the seconds it computed, and the same for
 * each of the last answers, the newest first.  A piece is what one program asked about one text:
 * tellme opens one for each question.  It is here from the first token on that the model wrote
 * for it (ADR-0058).  What the model only read counts in the totals alone. */
enum { MODEL_PIECES = 4 };
struct model_piece {
	int    read, wrote;		/* tokens */
	double read_s, write_s;		/* and the seconds that they took */
};
struct model_history {
	double read, wrote, seconds;
	int    pieces;			/* how many answers there were so far */
	struct model_piece last[MODEL_PIECES];
};
struct model_history model_history(void);
/* What computes the model here: the loops that cmd/bigmodel.h was built with, and on how many
 * threads, 0 before model_open. */
const char *model_loops(int *on_threads);
int model_answer(const struct model_req *r, struct model_ans *a);

/* boot.c: a thread whose work somebody waits for.  Only a phone makes a difference: it has fast
 * and slow cores, and an app can say no more than this. */
int start_thread(pthread_t *t, void *(*does)(void *), void *with);

/* devices.c and dev/ */
void     devices_init(void);
void     devices_free(void);
int      disk_open(const char *path);
uint64_t device_read(struct cpu *s, uint64_t pa, unsigned size);
void     device_write(struct cpu *s, uint64_t pa, unsigned size, uint64_t v);
bool     icc_read(struct cpu *s, unsigned reg, uint64_t *v);
bool     icc_write(struct cpu *s, unsigned reg, uint64_t v);
bool     timer_read(struct cpu *s, unsigned reg, uint64_t *v);
bool     timer_write(struct cpu *s, unsigned reg, uint64_t v);
uint64_t counter(void);
bool     irq_waiting(struct cpu *s);
void     cpu_wait(struct cpu *s);		/* WFI */
void     cpus_kick_locked(void);
uint64_t psci(struct cpu *s, uint64_t fn, uint64_t a, uint64_t b, uint64_t c);
void     machine_stop(void);
size_t   serial_input(const uint8_t *p, size_t n);	/* how many it took */
/* Ask kappara (uts/virt/virtio_console.c): its file /proc/WHAT, a command of ftrace, or "halt".  The
 * caller frees the text.  NULL: it is off, not that far yet, or does not answer.  "halt" always works. */
char    *monitor_ask(const char *what);
/* The same for an answer that is no text: *n gets how long it is.  Behind it stands a 0 byte more. */
void    *monitor_raw(const char *what, size_t *n);
/* The terminal has so many columns and rows now.  kappara may be off: it hears of it later. */
void     window_size(unsigned cols, unsigned rows);
extern void (*serial_output)(uint8_t c);

#define CNTFRQ		62500000UL	/* as in QEMU: 16 ns */

#define SYSREG(op0, op1, crn, crm, op2) \
	((op0) << 14 | (op1) << 11 | (crn) << 7 | (crm) << 3 | (op2))

#endif
