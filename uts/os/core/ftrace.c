/*
 * uts/os/core/ftrace.c -- ftrace: which functions of the kernel run, and what happens there
 *
 * As in Linux (ADR-0065, ADR-0067, ADR-0074).  docs/FTRACE.md says how to use it and how it works.
 *
 * The compiler leaves three empty instructions at each function and makes a list of the places
 * (Makefile).  hook() writes a call into them while the kernel runs, and takes it out again.  The
 * call comes to uts/aarch64/ftrace.S and from there to ftrace_enter.
 *
 * That code calls nothing that could be traced itself: this file, string.c, kallsyms.c, printk.c and
 * uart.c are compiled without such places.  Interrupts may come at any moment of it, and what they
 * call is written down too.
 */

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#include "kappara/arch/intr.h"
#include "kappara/arch/trap.h"
#include "kappara/core/ftrace.h"
#include "kappara/core/kallsyms.h"
#include "kappara/core/kmem.h"
#include "kappara/core/pmm.h"
#include "kappara/core/printk.h"
#include "kappara/core/string.h"
#include "kappara/fs/bdevsw.h"
#include "kappara/fs/blkdev.h"
#include "kappara/fs/buf.h"
#include "kappara/fs/vfs.h"
#include "kappara/io/streams.h"
#include "kappara/proc/sched.h"

/* uts/aarch64/ftrace.S */
extern void ftrace_caller(void), ftrace_begin(void), return_to_handler(void);
uint64_t ftrace_enter(uint64_t fn, uint64_t from, uint64_t sp, int begins);
uint64_t ftrace_leave(uint64_t sp);

/* ---- what is written down ------------------------------------------- */

enum { ENTER = FTRACE_ENTER, LEAVE, EVENT };

/* One buffer for all CPUs, so the order is exact.  The oldest steps go when it is full, or the newest are left out
 * (trace_options).  The first NSTEPS have a place that is always there, also before there is a page allocator.  For more
 * there are pages (buffer_size_kb). */
#define NSTEPS	2048
enum { IN_PAGE = PAGE_SIZE / sizeof(struct ftrace_step), POINTERS = PAGE_SIZE / sizeof(void *), TABLES = 64 };
static struct ftrace_step   ring[NSTEPS];
static struct ftrace_step **table[TABLES];	/* each is a page, with the addresses of POINTERS pages */
static unsigned     asked;	/* so many pages it shall have, */
static unsigned     pages;	/* and so many it has */
static uint64_t     room = NSTEPS;
static uint64_t     written;	/* all steps since it was emptied, */
static uint64_t     dropped;	/* but for these: it was full, and */
static int          overwrite = 1;	/* this was 0. */
static uint64_t     cut;	/* `written` at the last of these */
static unsigned     overrun;	/* calls left out, because FTRACE_DEPTH were under way */
static volatile int on;
static int          wanted;	/* `on`, but for the time in which somebody reads, */
static unsigned     readers;	/* and so many do */
static uint32_t     emptied;	/* so often: who reads what is no more stops */
static int          missed;	/* who runs and who waits has to be said anew */
static uint64_t     on_at, off_at;

/* A step that came too late for the buffer goes here. */
static struct ftrace_step lost[KSCHED_NCPU];
/* So many steps a CPU is writing just now: an interrupt may come in the middle of one. */
static volatile uint8_t writes[KSCHED_NCPU];

static struct ftrace_step *at(uint64_t i)
{
	i %= room;
	if (i < NSTEPS) return &ring[i];
	i -= NSTEPS;
	return &table[i / IN_PAGE / POINTERS][i / IN_PAGE % POINTERS][i % IN_PAGE];
}

static enum { NOTHING, FUNCTION, GRAPH } tracer;
static char     function[48];	/* only this one, and what it calls; "": every one */
static char     program[32];	/* only this one; "": every one */
static char     wrong[80];	/* what was wrong with the last command, or "" */
static uint32_t turn;		/* counts the commands, for struct ftrace_ret */
static int      lists;		/* function_graph is on: each thread needs its list */

#define NNAMES	FTRACE_NAMES
static struct ftrace_raw raw;
#define names	raw.name

#define barrier()	__asm__ volatile ("" ::: "memory")

/* (*p)++, and no other CPU gets the same number.  When it is `end` already, it stays so. */
static uint64_t next(uint64_t *p, uint64_t end)
{
	uint64_t was, now;
	uint32_t no;

	__asm__ volatile (
		"1:	ldxr	%0, [%3]\n"
		"	cmp	%0, %4\n"
		"	cinc	%1, %0, lo\n"
		"	stxr	%w2, %1, [%3]\n"
		"	cbnz	%w2, 1b\n"
		: "=&r"(was), "=&r"(now), "=&r"(no)
		: "r"(p), "r"(end)
		: "cc", "memory");
	return was;
}

/* The thread that runs here, and its CPU.  In the first lines of kmain there are no threads yet. */
static struct kthread *who(uint8_t *cpu)
{
	const struct cpu *c = curcpu();

	*cpu = 0;
	if ((uintptr_t)c - (uintptr_t)cpus >= sizeof cpus) return NULL;
	*cpu = (uint8_t)c->cpu_id;
	return c->cpu_thread;
}

/* The number of a thread for the buffer, which keeps its name too.  A CPU at rest is <idle>-0, each of them,
 * as in Linux. */
static uint32_t number(const struct kthread *t)
{
	const int rests = t && t->t_pri == KSCHED_PRI_IDLE;
	const uint32_t tid = t && !rests ? t->tid : 0;
	const char *name = !t ? "main" : rests ? "<idle>" : t->name;

	if (names[tid % NNAMES].tid != tid + 1) {
		char *to = names[tid % NNAMES].name;
		for (size_t i = 0; i + 1 < sizeof names[0].name && *name; i++) *to++ = *name++;
		*to = '\0';
		names[tid % NNAMES].tid = tid + 1;
	}
	return tid;
}

/* The next step.  Who gets it fills in the rest and then calls done(). */
static struct ftrace_step *step(const struct kthread *t, uint8_t cpu, uint64_t fn, unsigned depth)
{
	struct ftrace_step *e = &lost[cpu];

	writes[cpu]++;
	__asm__ volatile ("dmb ish" ::: "memory");	/* before the look at `on`: see go */
	if (on) {
		const uint64_t end = overwrite ? UINT64_MAX : room, i = next(&written, end);
		if (i < end) e = at(i);
		else cut = i, next(&dropped, UINT64_MAX);
	}
	e->kind  = 0;
	barrier();
	e->fn    = (uint32_t)fn;
	e->tid   = number(t);
	e->cpu   = cpu;
	e->depth = (uint8_t)depth;
	e->irq   = 0;
	return e;
}

static void done(struct ftrace_step *e, uint8_t cpu, uint8_t kind)
{
	barrier();
	e->kind = kind;
	__asm__ volatile ("dmb ish" ::: "memory");
	writes[cpu]--;
}

/* A function begins.  It was called at `from`, and sp is its stack pointer.  begins: the command was for
 * this function.  Gives back where it shall return to. */
uint64_t ftrace_enter(uint64_t fn, uint64_t from, uint64_t sp, int begins)
{
	struct ftrace_step *e;
	struct ftrace_ret *r;
	struct kthread *t;
	uint64_t id;
	unsigned d;
	uint8_t cpu;

	if (!on) return from;
	t = who(&cpu);
	if (!t) {	/* the first lines of kmain, but not those of another CPU: its caches are off */
		__asm__ volatile ("mrs %0, mpidr_el1" : "=r"(id));
		if (id & 0xffffff) return from;
	}
	if (program[0] && (!t || kstrcmp(t->name, program))) return from;

	if (tracer == FUNCTION) {
		e = step(t, cpu, fn, 0);
		e->from = (uint32_t)ftrace_real(from, sp - 1);
		e->ts   = cntpct();
		done(e, cpu, ENTER);
		return from;
	}

	if (!t || !(r = t->t_ret)) return from;
	/* An exception comes out of the program.  What was under way on this stack never returns: it was
	 * the way into the program (enter_userspace). */
	if (fn == (uint64_t)(uintptr_t)trap_dispatch && !(((struct trap_frame *)(uintptr_t)sp)->spsr & 0xf))
		r->depth = 0;
	if (r->turn != turn) {
		r->turn = turn;
		r->base = r->depth;
	}
	if (r->base > r->depth) r->base = r->depth;
	if (function[0] && !begins && r->depth == r->base) return from;	/* not inside that function */
	if (r->depth == FTRACE_DEPTH) {
		overrun++;
		return from;
	}

	/* First the place, then what stands there: an interrupt here takes the next one and gives it back. */
	d = r->depth;
	r->depth = (uint16_t)(d + 1);
	barrier();
	r->f[d].to = from;
	r->f[d].fn = (uint32_t)fn;
	r->f[d].sp = (uint32_t)sp;
	e = step(t, cpu, fn, d - r->base);
	e->ts = r->f[d].since = cntpct();
	done(e, cpu, ENTER);
	return (uint64_t)(uintptr_t)return_to_handler;
}

/* A function returns, which function_graph follows or has followed.  Gives back where it was called. */
uint64_t ftrace_leave(uint64_t sp)
{
	const uint64_t now = cntpct();
	uint8_t cpu;
	struct kthread *t = who(&cpu);
	struct ftrace_ret *r = t ? t->t_ret : NULL;
	unsigned d = r ? r->depth : 0;
	uint64_t to;

	while (d && r->f[d - 1].sp != (uint32_t)sp) d--;
	if (!d--) kpanic("ftrace: a function returns, and its list does not have it");
	to = r->f[d].to;
	if (on && r->turn == turn && d >= r->base) {
		struct ftrace_step *e = step(t, cpu, r->f[d].fn, d - r->base);
		e->ts   = now;
		e->took = now - r->f[d].since;
		done(e, cpu, LEAVE);
	}
	barrier();
	r->depth = (uint16_t)d;
	return to;
}

uint64_t ftrace_real(uint64_t lr, uint64_t sp)
{
	uint8_t cpu;
	const struct kthread *t;
	const struct ftrace_ret *r;
	unsigned d;

	if (lr != (uint64_t)(uintptr_t)return_to_handler) return lr;
	t = who(&cpu);
	r = t ? t->t_ret : NULL;
	d = r ? r->depth : 0;
	if (sp) while (d && r->f[d - 1].sp <= (uint32_t)sp) d--;
	else    while (d && r->f[--d].fn != (uint32_t)(uintptr_t)trap_dispatch) ;
	/* One that ends with a call of another function gives it its own way back.  So look further down. */
	while (d && lr == (uint64_t)(uintptr_t)return_to_handler) lr = r->f[--d].to;
	return lr;
}

/* ---- events (ADR-0067, ADR-0074) ------------------------------------ */

static const struct { const char *group, *name; } event_is[FTRACE_EVENTS] = {
	[IRQ_HANDLER_ENTRY] = { "irq",      "irq_handler_entry" },
	[IRQ_HANDLER_EXIT]  = { "irq",      "irq_handler_exit"  },
	[SCHED_WAKEUP]      = { "sched",    "sched_wakeup"      },
	[SCHED_WAKEUP_NEW]  = { "sched",    "sched_wakeup_new"  },
	[SCHED_SWITCH]      = { "sched",    "sched_switch"      },
	[SCHED_CHANGE_PRI]  = { "sched",    "sched_change_pri"  },
	[SCHED_STATE]       = { "sched",    "sched_state"       },
	[IPI_SEND_CPU]      = { "ipi",      "ipi_send_cpu"      },
	[SYS_ENTER]         = { "syscalls", "sys_enter"         },
	[SYS_EXIT]          = { "syscalls", "sys_exit"          },
	[BLOCK_RQ_ISSUE]    = { "block",    "block_rq_issue"    },
	[BLOCK_RQ_COMPLETE] = { "block",    "block_rq_complete" },
};

static uint32_t chosen;			/* bit n: enum ftrace_what n is written down */
static char     events_of[32];		/* only those of this program; "": of every one */

/* The interrupt that a CPU is at work with.  When only one program is asked for, its lines wait here until it does
 * something to that program: it wakes it, or the CPU goes to it or leaves it.  Without that they are dropped. */
static struct irq_waits {
	uint64_t came, over;	/* when; 0: that line does not wait */
	uint8_t  kind;		/* enum intr_kind */
	uint8_t  depth;
	uint8_t  ours;		/* it has done something to the program */
} irq_waits[KSCHED_NCPU];

/* What this CPU does now comes of its last interrupt: until it goes on where that came, or to another thread. */
static uint8_t comes_of_irq[KSCHED_NCPU];

/* One event is written down, if it was asked for.  other: the thread that it is about, when that is not t. */
static void note(const struct kthread *t, const struct kthread *other, uint8_t cpu, struct ftrace_step say)
{
	struct ftrace_step *e;

	if (!(chosen >> (say.kind - EVENT) & 1)) return;
	e = step(t, cpu, say.fn, say.depth);
	e->ts   = say.ts;
	e->from = other ? number(other) : say.from;
	e->irq  = say.irq;
	e->cpu  = say.cpu;
	for (int i = 0; i < 3; i++) e->a[i] = say.a[i];
	done(e, cpu, say.kind);
}

static int is_ours(const struct kthread *t)
{
	return t && !kstrcmp(t->name, events_of);
}

/* The letter of Linux: R can go on, S sleeps, T is stopped, X has ended. */
static char state_of(const struct kthread *t)
{
	return t->state == KT_DEAD ? 'X' : t->state != KT_BLOCKED ? 'R' : t->t_stopsig ? 'T' : 'S';
}

void ftrace_event(enum ftrace_what what, ...)
{
	struct ftrace_step say = { .kind = (uint8_t)(EVENT + what) };
	const struct kthread *t, *other = NULL;		/* who runs here, and whom it is about */
	const struct ftrace_ret *r;
	const struct buf *bp;
	struct irq_waits *irq;
	unsigned long daif;
	uint8_t cpu;
	va_list ap;
	int in_irq;

	if (!on) {
		missed |= what >= SCHED_WAKEUP && what <= SCHED_STATE;
		return;
	}
	__asm__ volatile ("mrs %0, daif; msr daifset, #2" : "=r"(daif) :: "memory");
	say.ts = cntpct();
	t = who(&cpu);
	say.cpu = cpu;

	va_start(ap, what);
	switch (what) {
	case IRQ_HANDLER_ENTRY:
	case IRQ_HANDLER_EXIT:
		say.a[0] = va_arg(ap, unsigned);
		break;
	case SCHED_WAKEUP:
	case SCHED_WAKEUP_NEW:
		other = va_arg(ap, const struct kthread *);
		sched_says(other, &say, &say.of);
		break;
	case SCHED_SWITCH:
		t     = va_arg(ap, const struct kthread *);
		other = va_arg(ap, const struct kthread *);
		sched_says(t, &say, &say.of);
		sched_says(other, &say, &say.next);
		say.state = state_of(t);
		say.front = t->t_front;
		break;
	case SCHED_CHANGE_PRI:
		other = va_arg(ap, const struct kthread *);
		sched_says(other, &say, &say.of);
		say.next.prio = (int8_t)va_arg(ap, int);
		break;
	case SCHED_STATE:
		other     = va_arg(ap, const struct kthread *);
		say.state = (char)va_arg(ap, int);
		say.front = other->t_front;
		sched_says(other, &say, &say.of);
		if (say.state != 'O') break;
		t       = other;
		say.cpu = (uint8_t)va_arg(ap, unsigned);
		break;
	case IPI_SEND_CPU:
		say.fn   = (uint32_t)(uintptr_t)__builtin_return_address(0) - 4;
		say.a[0] = va_arg(ap, unsigned);
		say.a[1] = INTR_CORES;		/* what comes of it there */
		break;
	case SYS_ENTER:
	case SYS_EXIT:
		say.fn = (uint32_t)va_arg(ap, uintptr_t);
		for (int i = 0; i < (what == SYS_ENTER ? 3 : 1); i++) say.a[i] = va_arg(ap, unsigned long);
		break;
	case BLOCK_RQ_ISSUE:
	case BLOCK_RQ_COMPLETE:
		say.from = va_arg(ap, dev_t);
		bp       = va_arg(ap, const struct buf *);
		say.a[0] = !bp ? 'F' : bp->b_flags & B_READ ? 'R' : 'W';
		say.a[1] = bp ? bp->b_blkno : 0;
		say.a[2] = bp ? bp->b_bcount / BUF_BLOCK_SIZE : 0;
		if (what == BLOCK_RQ_COMPLETE) say.a[2] |= (uint64_t)va_arg(ap, int) << 32;
		break;
	case IRQ_RETURNS:
		break;
	}
	va_end(ap);

	r = t && what != SCHED_STATE ? t->t_ret : NULL;
	if (tracer == GRAPH && r && r->turn == turn && r->depth > r->base) say.depth = (uint8_t)(r->depth - r->base);
	if (what != SCHED_STATE) {
		say.irq = what == IRQ_HANDLER_ENTRY || comes_of_irq[cpu];
		comes_of_irq[cpu] = say.irq && what != IRQ_RETURNS && what != SCHED_SWITCH;
	}

	irq    = &irq_waits[cpu];
	in_irq = curcpu()->cpu_intr_since != 0;
	if (what == IRQ_RETURNS)
		irq->came = 0;
	else if (what == SCHED_STATE) {
		if (!events_of[0] || is_ours(other)) note(t, other, cpu, say);
	}
	else if (!events_of[0])
		note(t, other, cpu, say);
	else if (what == IRQ_HANDLER_ENTRY)
		*irq = (struct irq_waits){ .came = say.ts, .kind = (uint8_t)say.a[0], .depth = say.depth };
	else if (what == IRQ_HANDLER_EXIT && !irq->ours)
		irq->over = say.ts;		/* and what the CPU does next may still be because of it */
	else if (what == IRQ_HANDLER_EXIT
	      || (in_irq ? !other && irq->ours : is_ours(t)) || is_ours(other)) {
		if (irq->came && !irq->ours) {
			struct ftrace_step late = { .a = { irq->kind }, .cpu = cpu, .depth = irq->depth, .irq = 1 };
			late.ts   = irq->came;
			late.kind = EVENT + IRQ_HANDLER_ENTRY;
			note(t, NULL, cpu, late);
			late.ts   = irq->over;
			late.kind = EVENT + IRQ_HANDLER_EXIT;
			if (irq->over) note(t, NULL, cpu, late);
			irq->ours = 1;
		}
		note(t, other, cpu, say);
	}
	if (what == SCHED_SWITCH || (what == IRQ_HANDLER_EXIT && irq->ours))
		*irq = (struct irq_waits){ 0 };
	__asm__ volatile ("msr daif, %0" :: "r"(daif) : "memory");
}

/* ---- the calls in the functions ------------------------------------- */

/* Where the three instructions of each function begin (linker.ld).  The function itself is the third. */
extern uint64_t ftrace_places[], ftrace_places_end[];

#define I_NOP	0xd503201fu		/* nop */
#define I_MOV	0xaa1e03e9u		/* mov x9, x30 */
#define I_BACK	0x17fffffeu		/* b .-8 */
#define I_B	0x14000000u		/* b, and bl, both with the way from here to there */
#define I_BL	0x94000000u

static uint32_t i_to(uint32_t i, const uint32_t *at, uintptr_t to)
{
	return i | (uint32_t)((to - (uintptr_t)at) >> 2 & 0x3ffffff);
}

static void write_insn(uint32_t *at, uint32_t i)
{
	*(volatile uint32_t *)at = i;
	__asm__ volatile ("dc cvau, %0" :: "r"(at) : "memory");
}

/* From here on every CPU takes the new instructions. */
static void now_valid(void)
{
	__asm__ volatile ("dsb ish; ic ialluis; dsb ish; isb" ::: "memory");
}

/* Is that the name of the function at fn?  The compiler puts .constprop.0 and the like behind some. */
static int is_called(const uint32_t *fn, const char *name)
{
	uint64_t off;
	const char *s = ksym_lookup((uint64_t)(uintptr_t)fn, &off);

	if (!s) return 0;
	while (*name && *s == *name) s++, name++;
	return !*name && (!*s || *s == '.');
}

/* Write the call into the functions that the tracer has to see, and take it out of the others.  Another
 * CPU may be in any of them at that moment.  For nop, b and bl Arm allows that, and the other
 * instruction, mov, is written while nobody comes there: first the two in front, then the b that
 * leads to them.  They stay when the b goes: somebody may be on the way. */
static void hook(int want)
{
	for (int second = 0; second < 2; second++) {
		for (uint64_t *p = ftrace_places; p < ftrace_places_end; p++) {
			uint32_t *at = (uint32_t *)(uintptr_t)*p;
			const int is = want && function[0] && is_called(at + 2, function);
			const int in = want && (is || !function[0] || tracer == GRAPH);

			if (second)
				write_insn(at + 2, in ? I_BACK : I_NOP);
			else if (in) {
				write_insn(at, I_MOV);
				write_insn(at + 1, i_to(I_BL, at + 1, (uintptr_t)(is ? ftrace_begin : ftrace_caller)));
			}
		}
		now_valid();
	}
}

/* The places of the events, two numbers for each: where its empty instruction is, and where the jump goes (ftrace.h,
 * linker.ld). */
extern uint64_t event_places[], event_places_end[];

/* From now on each of them goes to ftrace_event, or goes on.  Another CPU may be there: see hook. */
static void hook_events(int want)
{
	for (uint64_t *p = event_places; p < event_places_end; p += 2) {
		uint32_t *at = (uint32_t *)(uintptr_t)p[0];
		write_insn(at, want ? i_to(I_B, at, (uintptr_t)p[1]) : I_NOP);
	}
	now_valid();
}

/* ---- commands ------------------------------------------------------- */

/* From now on everything is written down that was asked for, or nothing.  When it gives back after a 0, no CPU is in the
 * middle of a step: one that is has begun it before, and does not leave it. */
static void go(int yes)
{
	barrier();
	on = yes;
	__asm__ volatile ("dmb ish" ::: "memory");
	for (unsigned i = 0; !yes && i < KSCHED_NCPU; i++)
		while (writes[i]) ;
}

/* It goes on, unless somebody reads.  When something was missed, or it is the beginning, the first lines say who has a
 * CPU, who waits and who sleeps.  The scheduler holds still meanwhile, so the lines behind them go on from there. */
static void go_on(void)
{
	if (!wanted || readers || on) return;
	kmemset(irq_waits, 0, sizeof irq_waits);		/* their ends may have been missed */
	kmemset(comes_of_irq, 0, sizeof comes_of_irq);
	if (missed && (chosen >> SCHED_STATE & 1)) sched_states(go);
	else go(1);
	missed = 0;
}

/* The pages that the buffer shall have, or as many as there are. */
static void take_pages(void)
{
	while (pages < asked) {
		struct ftrace_step ***t = &table[pages / POINTERS];
		if (!*t && !(*t = pmm_alloc())) break;
		if (!((*t)[pages % POINTERS] = pmm_alloc())) break;
		pages++;
	}
	room = NSTEPS + (uint64_t)pages * IN_PAGE;
}

/* Those that nothing was written into go back. */
static void give_pages(void)
{
	while (pages && written <= room - IN_PAGE) {
		struct ftrace_step ***t = &table[--pages / POINTERS];
		pmm_free((*t)[pages % POINTERS]);
		(*t)[pages % POINTERS] = NULL;
		if (!(pages % POINTERS)) {
			pmm_free(*t);
			*t = NULL;
		}
		room -= IN_PAGE;
	}
}

/* The buffer is empty.  Somebody who still reads it finds its end. */
static void forget(void)
{
	go(0);
	kmemset(names, 0, sizeof names);
	written = dropped = overrun = 0;
	readers = 0;
	emptied++;
	missed  = 1;
}

static void begin(void)
{
	turn++;
	lists = tracer == GRAPH;
	if (lists) kthread_traced();
	if (tracer) hook(1);
	hook_events(chosen != 0);
	if (!wanted) missed = 1;
	if (pages < asked && written <= room) take_pages();
	on_at  = cntpct();
	wanted = 1;
	go_on();
}

void ftrace_start(void)
{
	if (on) return;
	tracer = FUNCTION;
	begin();
}

struct ftrace_ret *ftrace_ret_new(void)
{
	struct ftrace_ret *r = lists ? kmalloc(sizeof(*r)) : NULL;

	if (!r) return NULL;
	kmemset(r, 0, sizeof(*r));
	__asm__ volatile ("dmb ish" ::: "memory");	/* the thread may run on another CPU */
	return r;
}

/* The next word of a command, cut to what fits. */
static const char *word(const char *s, const char *end, char *to, size_t size)
{
	while (s < end && *s && *s <= ' ') s++;
	for (; s < end && *s > ' '; s++)
		if (size > 1) *to++ = *s, size--;
	*to = '\0';
	return s;
}

static void complain(const char *what, const char *name)
{
	char *to = wrong;

	while (*what) *to++ = *what++;
	while (*name && to < wrong + sizeof wrong - 1) *to++ = *name++;
	*to = '\0';
}

/* As in Linux, but for one buffer and not for each CPU: it shall have so many KB, and is empty then.  When there is not
 * enough memory, nothing changes.  LEAVE_FREE: programs want to go on too. */
#define LEAVE_FREE	1024	/* pages: 4 MB */
static void buffer_size(const char *kb)
{
	uint64_t n = 0;
	const char *s = kb;

	while (*s >= '0' && *s <= '9' && n < 1UL << 32) n = n * 10 + (uint64_t)(*s++ - '0');
	if (s == kb || *s) {
		complain("no number: ", kb);
		return;
	}
	n = n * 1024 > sizeof ring ? (n * 1024 - sizeof ring + IN_PAGE * sizeof ring[0] - 1) / (IN_PAGE * sizeof ring[0]) : 0;
	if (n > (uint64_t)TABLES * POINTERS || (n > pages && n - pages + n / POINTERS + 1 + LEAVE_FREE > pmm_free_count())) {
		complain("no memory for buffer_size_kb ", kb);
		return;
	}
	forget();
	asked = 0;
	give_pages();
	asked = (unsigned)n;
	take_pages();
	go_on();
}

/* As in Linux: what goes when the buffer is full.  overwrite: the oldest steps, as when nobody has said anything.
 * nooverwrite: the newest, so the first ones are all there.  What is in the buffer stays. */
static void option(const char *name)
{
	const int yes = !kstrcmp(name, "overwrite");

	if (!yes && kstrcmp(name, "nooverwrite")) {
		complain("no option with the name ", name);
		return;
	}
	if (yes == overwrite) return;
	go(0);
	overwrite = yes;
	if (dropped) missed = 1;	/* steps are not there, so the next lines say where everybody is */
	go_on();
}

/* The events that a list names, with commas between them: one event, or all of a group.  0: one is not there. */
static int events(const char *list, uint32_t *all)
{
	char name[24];

	for (*all = 0; *list; ) {
		uint32_t these = 0;
		size_t n = 0;

		for (; *list && *list != ','; list++)
			if (n + 1 < sizeof name) name[n++] = *list;
		name[n] = '\0';
		while (*list == ',') list++;
		for (int i = 0; i < FTRACE_EVENTS; i++)
			if (!kstrcmp(name, event_is[i].name) || !kstrcmp(name, event_is[i].group)) these |= 1u << i;
		if (!these) {
			complain("no event with the name ", name);
			return 0;
		}
		*all |= these;
	}
	return 1;
}

/* After `off`, a command begins with what it asks for and nothing else.  Without `off`, the functions go on when
 * somebody asks for events, and the events when somebody asks for functions. */
const char *ftrace_command(const char *s, size_t n)
{
	const char *end = s + n, *words;
	char verb[16], fn[sizeof function], prog[sizeof program], list[128];
	uint32_t these;
	int graph;

	s = words = word(s, end, verb, sizeof verb);
	s = word(s, end, fn, sizeof fn);
	word(s, end, prog, sizeof prog);
	if (!verb[0]) return wrong;
	wrong[0] = '\0';

	if (!kstrcmp(verb, "off")) {
		if (wanted) off_at = cntpct();
		wanted = 0;
		go(0);
		lists = 0;
		hook(0);
		hook_events(0);
		give_pages();
	} else if (!kstrcmp(verb, "reset")) {
		forget();
		if (!wanted) give_pages();
		go_on();
	} else if (!kstrcmp(verb, "on")) {
		if (!tracer && !chosen) tracer = FUNCTION;
		begin();
	} else if (!kstrcmp(verb, "buffer_size_kb")) {
		buffer_size(fn);
	} else if (!kstrcmp(verb, "trace_options")) {
		option(fn);
	} else if (!kstrcmp(verb, "set_event")) {
		word(words, end, list, sizeof list);
		if (!events(list, &these)) return wrong;
		if (these) {
			if (!wanted) tracer = NOTHING;
			forget();
			chosen = these;
			kmemcpy(events_of, prog, sizeof events_of);
			begin();
		} else {				/* what was written down stays */
			chosen = 0;
			hook_events(0);
			if (wanted && tracer == NOTHING) {
				wanted = 0;
				off_at = cntpct();
				go(0);
			}
		}
	} else if ((graph = !kstrcmp(verb, "function_graph")) || !kstrcmp(verb, "function")) {
		int there = !fn[0];
		for (uint64_t *p = ftrace_places; p < ftrace_places_end && !there; p++)
			there = is_called((uint32_t *)(uintptr_t)*p + 2, fn);
		if (!there) {
			complain("no function with the name ", fn);
			return wrong;
		}
		if (!wanted) chosen = 0;
		forget();
		tracer = graph ? GRAPH : FUNCTION;
		kmemcpy(function, fn, sizeof function);
		kmemcpy(program, prog, sizeof program);
		begin();
	} else
		complain("no command with the name ", verb);
	return wrong;
}

/* ---- the text ------------------------------------------------------- */

struct ftbuf {
	char     data[1024];
	unsigned len;
	queue_t *q;
};

static void ftb_flush(struct ftbuf *b)
{
	mblk_t *mp = b->len ? allocb(b->len, 0) : NULL;

	if (mp) {
		kmemcpy(mp->b_wptr, b->data, b->len);
		mp->b_wptr += b->len;
		putnext(b->q, mp);
	}
	b->len = 0;
}

static void ftb_putc(struct ftbuf *b, char c)
{
	if (b->len >= sizeof(b->data))
		ftb_flush(b);
	b->data[b->len++] = c;
}

static void ftb_str(struct ftbuf *b, const char *s)
{
	while (*s) ftb_putc(b, *s++);
}

/* At least `wide` signs, with `fill` in front. */
static void ftb_u(struct ftbuf *b, uint64_t v, int wide, char fill)
{
	char tmp[24];
	int  i = 0;

	do tmp[i++] = (char)('0' + v % 10);
	while (v /= 10);
	while (wide-- > i) ftb_putc(b, fill);
	while (i) ftb_putc(b, tmp[--i]);
}

static void ftb_x(struct ftbuf *b, uint64_t v)
{
	int at = 60;

	while (at && !(v >> at)) at -= 4;
	for (; at >= 0; at -= 4) ftb_putc(b, "0123456789abcdef"[v >> at & 15]);
}

/* The name of the function that has this address, without what the compiler puts behind it. */
static void ftb_fn(struct ftbuf *b, uint64_t addr)
{
	uint64_t off;
	const char *s = ksym_lookup(addr, &off);

	if (!s) s = "?";
	while (*s && *s != '.') ftb_putc(b, *s++);
}

/* The name of a disk, or of its driver when it is not mounted: as in the other files of /proc. */
static const char *disk_name(dev_t dev)
{
	const struct bdev_entry *e = bdev_lookup(MAJOR(dev));
	const char *name = e ? e->name : "-";

	for (const struct vfs *v = rootvfs; v; v = v->vfs_next)
		if (v->vfs_bdev->bd_dev == dev) name = v->vfs_bdev->bd_name;
	return name;
}

static const char *name_of(uint32_t tid)
{
	return names[tid % NNAMES].tid == tid + 1 ? names[tid % NNAMES].name : "<...>";
}

/* cat-39 */
static void ftb_who(struct ftbuf *b, uint32_t tid)
{
	ftb_str(b, name_of(tid));
	ftb_putc(b, '-');
	ftb_u(b, tid, 0, ' ');
}

/* " prev_prio=30", and with two digits behind the point " next_due=18.25". */
static void ftb_n(struct ftbuf *b, const char *which, const char *what, int64_t n, int digits)
{
	const uint64_t v = (uint64_t)(n < 0 ? -n : n);

	ftb_putc(b, ' ');
	ftb_str(b, which);
	ftb_str(b, what);
	if (n < 0) ftb_putc(b, '-');
	ftb_u(b, digits ? v / 100 : v, 0, ' ');
	if (!digits) return;
	ftb_putc(b, '.');
	ftb_u(b, v % 100, 2, '0');
}

/* " prev_comm=cat prev_pid=39", or the same with next_comm and next_pid. */
static void ftb_name(struct ftbuf *b, const char *which, uint32_t tid)
{
	ftb_putc(b, ' ');
	ftb_str(b, which);
	ftb_str(b, "comm=");
	ftb_str(b, name_of(tid));
	ftb_n(b, which, "pid=", tid, 0);
}

/* The same, and how the scheduler sees it: prev_prio and next_prio are words of Linux, prev_used and next_used those of
 * /proc/dispq, in ms, and with EEVDF there are two others.  A CPU at rest has the priority -1. */
static void ftb_thread(struct ftbuf *b, const char *which, uint32_t tid, const struct ftrace_of *of, int eevdf)
{
	ftb_name(b, which, tid);
	ftb_n(b, which, "prio=", of->prio, 0);
	if (of->mode == FTRACE_KERNEL) return;
	if (eevdf) {
		ftb_n(b, which, "owed=", of->owed, 2);
		ftb_n(b, which, "due=", of->due, 2);
	} else
		ftb_n(b, which, "used=", of->used, 0);
}

/* The number of an interrupt.  A driver gives each kind one handler. */
static unsigned irq_of(uint64_t kind)
{
	unsigned irq = 0;

	while (irq < INTR_IRQS && !(intr_handler(irq) && intr_kind_of(irq) == kind)) irq++;
	return irq;
}

/* sched_wakeup: comm=cat pid=39 prio=30, and sys_read(3, 404000, 400).  The words are those of Linux. */
static void ftb_event(struct ftbuf *b, const struct ftrace_step *e)
{
	static const char *const mode[] = { "user", "call", "kernel" };
	const int what = e->kind - EVENT;

	if (what == SYS_ENTER) {
		ftb_fn(b, e->fn);
		for (int i = 0; i < 3; i++) {
			ftb_str(b, i ? ", " : "(");
			ftb_x(b, e->a[i]);
		}
		ftb_putc(b, ')');
		return;
	}
	if (what == SYS_EXIT) {
		ftb_fn(b, e->fn);
		ftb_str(b, " -> 0x");
		ftb_x(b, e->a[0]);
		return;
	}

	ftb_str(b, event_is[what].name);
	ftb_putc(b, ':');
	switch (what) {
	case IRQ_HANDLER_ENTRY:
	case IRQ_HANDLER_EXIT:
		ftb_str(b, " irq=");
		ftb_u(b, irq_of(e->a[0]), 0, ' ');
		if (what == IRQ_HANDLER_EXIT) {
			ftb_str(b, " ret=handled");
			break;
		}
		ftb_str(b, " name=");
		ftb_fn(b, (uintptr_t)intr_handler(irq_of(e->a[0])));
		break;
	case SCHED_WAKEUP:
	case SCHED_WAKEUP_NEW:
		ftb_thread(b, "", e->from, &e->of, e->eevdf);
		break;
	case SCHED_SWITCH:
		ftb_thread(b, "prev_", e->tid, &e->of, e->eevdf);
		ftb_str(b, " prev_state=");
		ftb_putc(b, e->state);
		if (e->front) ftb_putc(b, '+');
		ftb_str(b, " ==>");
		ftb_thread(b, "next_", e->from, &e->next, e->eevdf);
		break;
	case SCHED_CHANGE_PRI:
		ftb_name(b, "", e->from);
		ftb_n(b, "", "oldprio=", e->next.prio, 0);
		ftb_n(b, "", "newprio=", e->of.prio, 0);
		break;
	case SCHED_STATE:
		ftb_thread(b, "", e->from, &e->of, e->eevdf);
		ftb_str(b, " state=");
		ftb_putc(b, e->state);
		if (e->front) ftb_putc(b, '+');
		ftb_str(b, " mode=");
		ftb_str(b, mode[e->of.mode]);
		break;
	case IPI_SEND_CPU:
		ftb_str(b, " cpu=");
		ftb_u(b, e->a[0], 0, ' ');
		ftb_str(b, " callsite=");
		ftb_fn(b, e->fn);
		ftb_str(b, " callback=");
		ftb_fn(b, (uintptr_t)intr_handler(irq_of(INTR_CORES)));
		break;
	case BLOCK_RQ_ISSUE:
	case BLOCK_RQ_COMPLETE:
		ftb_putc(b, ' ');
		ftb_str(b, disk_name(e->from));
		ftb_putc(b, ' ');
		ftb_putc(b, (char)e->a[0]);
		ftb_putc(b, ' ');
		ftb_u(b, e->a[1], 0, ' ');
		ftb_str(b, " + ");
		ftb_u(b, (uint32_t)e->a[2], 0, ' ');
		if (what == BLOCK_RQ_COMPLETE) ftb_str(b, e->a[2] >> 32 ? " [-1]" : " [0]");
		break;
	}
	if (what >= SCHED_WAKEUP && what <= SCHED_STATE && e->eevdf) ftb_n(b, "", "share=", e->share, 2);
}

/* cat-39 [000] 84.120934: bread <-regfile_read, or an event */
static void ftb_line(struct ftbuf *b, const struct ftrace_step *e, uint64_t hz)
{
	ftb_who(b, e->tid);
	ftb_str(b, " [");
	ftb_u(b, e->cpu, 3, '0');
	ftb_str(b, "] ");
	ftb_u(b, e->ts / hz, 0, ' ');
	ftb_putc(b, '.');
	ftb_u(b, e->ts % hz * 1000000 / hz, 6, '0');
	ftb_str(b, ": ");
	if (e->kind >= EVENT)
		ftb_event(b, e);
	else {
		ftb_fn(b, e->fn);
		ftb_str(b, " <-");
		ftb_fn(b, e->from - 4);		/* the bl itself */
	}
	ftb_putc(b, '\n');
}

/* "0) + 22.6 us |   ", and without `done` no time.  The signs are those of Linux. */
static void ftb_left(struct ftbuf *b, const struct ftrace_step *e, const struct ftrace_step *done, uint64_t hz)
{
	static const struct { uint32_t us; char sign; } more[] = {
		{ 1000000, '$' }, { 100000, '@' }, { 10000, '*' }, { 1000, '#' }, { 100, '!' }, { 10, '+' },
	};

	ftb_u(b, e->cpu, 0, ' ');
	ftb_str(b, ") ");
	if (done) {
		const uint64_t tenth = done->took / hz * 10000000 + done->took % hz * 10000000 / hz;
		unsigned i = 0;
		while (i < sizeof more / sizeof more[0] && tenth <= more[i].us * 10UL) i++;
		ftb_putc(b, i < sizeof more / sizeof more[0] ? more[i].sign : ' ');
		ftb_putc(b, ' ');
		if (tenth < 1000) {
			ftb_u(b, tenth / 10, 2, ' ');
			ftb_putc(b, '.');
			ftb_u(b, tenth % 10, 0, ' ');
		} else
			ftb_u(b, tenth / 10, 4, ' ');
		ftb_str(b, " us |");
	} else
		ftb_str(b, "          |");
	for (unsigned i = 0; i < e->depth; i++) ftb_str(b, "  ");
	ftb_putc(b, ' ');
}

/* Somebody who reads.  The text is made piece by piece, as there is room for it: a million lines are 100 MB. */
struct reader {
	uint64_t at, to;		/* the next step, and the end */
	uint64_t hz;
	uint32_t since;			/* `emptied` was so much when it began */
	uint8_t  began, ended;
	uint8_t  over[KSCHED_NCPU];	/* function_graph: the next step of this CPU is in a line already, */
	uint32_t last[KSCHED_NCPU];	/* whose the last line of this CPU was, and 1 more, */
	uint64_t open[NNAMES];		/* and of a thread: bit d, a { at depth d waits for its } */
	struct ftbuf b;
};
_Static_assert(sizeof(struct reader) <= PAGE_SIZE, "a reader has one page");

/* One function that calls nobody is one line, and every other one is two, with what it calls between.  Events stand
 * there too, as comments. */
static void ftb_graph(struct reader *r, const struct ftrace_step *e)
{
	struct ftbuf *b = &r->b;
	const struct ftrace_step *n = NULL;
	const unsigned cpu = e->cpu % KSCHED_NCPU;
	uint64_t *has = &r->open[e->tid % NNAMES];

	if (r->over[cpu]) {
		r->over[cpu] = 0;
		return;
	}
	if (r->last[cpu] && r->last[cpu] != e->tid + 1) {	/* the CPU goes to another thread */
		ftb_u(b, e->cpu, 0, ' ');
		ftb_str(b, ") ------ ");
		ftb_who(b, r->last[cpu] - 1);
		ftb_str(b, " => ");
		ftb_who(b, e->tid);
		ftb_putc(b, '\n');
	}
	r->last[cpu] = e->tid + 1;

	if (e->kind >= EVENT) {
		ftb_left(b, e, NULL, r->hz);
		ftb_str(b, "/* ");
		ftb_event(b, e);
		ftb_str(b, " */\n");
		return;
	}
	if (e->kind == LEAVE) {
		ftb_left(b, e, e, r->hz);
		ftb_putc(b, '}');
		if (!(*has >> e->depth & 1)) {	/* where it began is not in the buffer any more */
			ftb_str(b, " /* ");
			ftb_fn(b, e->fn);
			ftb_str(b, " */");
		}
		*has &= ~(1UL << e->depth);
		ftb_putc(b, '\n');
		return;
	}
	for (uint64_t k = r->at + 1; k < r->to && !n; k++)
		if (at(k)->kind && at(k)->cpu == e->cpu) n = at(k);
	if (n && (n->kind != LEAVE || n->tid != e->tid || n->depth != e->depth || n->fn != e->fn)) n = NULL;
	r->over[cpu] = n != NULL;
	ftb_left(b, e, n, r->hz);
	ftb_fn(b, e->fn);
	ftb_str(b, n ? "();\n" : "() {\n");
	if (!n) *has |= 1UL << e->depth;
}

/* The line of an interrupt that has waited is written late.  It goes to where it belongs. */
static void in_order(uint64_t from, uint64_t to)
{
	for (uint64_t i = from; i < to; i++) {
		const struct ftrace_step e = *at(i);
		uint64_t k = i;

		if (e.kind != EVENT + IRQ_HANDLER_ENTRY && e.kind != EVENT + IRQ_HANDLER_EXIT) continue;
		for (; k > from && at(k - 1)->ts > e.ts; k--)
			*at(k) = *at(k - 1);
		*at(k) = e;
	}
}

/* While somebody reads, nothing is written down, or the buffer would be full of this.  Gives back the first step that
 * is still there. */
static uint64_t read_begins(void)
{
	uint64_t from;

	readers++;
	go(0);
	from = written > room ? written - room : 0;
	if (events_of[0]) in_order(from, written);
	return from;
}

static void read_ends(uint32_t since)
{
	if (since == emptied && readers) readers--;
	go_on();
}

static uint64_t ticks_a_second(void)
{
	uint64_t hz;

	__asm__ volatile ("mrs %0, cntfrq_el0" : "=r"(hz));
	return hz;
}

/* The lines with a # before the first step. */
static void ftb_head(struct ftbuf *b, uint64_t all)
{
	static const char *const tracers[] = { "nop", "function", "function_graph" };

	if (wrong[0]) {
		ftb_str(b, "# ftrace: ");
		ftb_str(b, wrong);
		ftb_putc(b, '\n');
	}
	ftb_str(b, "# tracer: ");
	ftb_str(b, tracers[tracer]);
	ftb_putc(b, '\n');
	if (all + dropped > room) {
		ftb_str(b, "# entries-in-buffer/entries-written: ");
		ftb_u(b, room, 0, ' ');
		ftb_putc(b, '/');
		ftb_u(b, all + dropped, 0, ' ');
		ftb_putc(b, '\n');
	}
	if (overrun) {
		ftb_str(b, "# overrun: ");
		ftb_u(b, overrun, 0, ' ');
		ftb_str(b, " calls lay too deep\n");
	}
	if (tracer == GRAPH)
		ftb_str(b, "# CPU DURATION  FUNCTION CALLS\n");
	else if (tracer || chosen || all)
		ftb_str(b, "# TASK-PID CPU TIMESTAMP: FUNCTION\n");
}

int ftrace_open(queue_t *q)
{
	struct reader *r = pmm_alloc();

	if (!r) return -1;
	r->at    = read_begins();
	r->to    = written;
	r->since = emptied;
	r->hz    = ticks_a_second();
	r->b.q   = q;
	q->q_ptr = r;
	qenable(q);
	return 0;
}

/* The service routine: so much text as the stream takes now.  It is called again when somebody has read that. */
int ftrace_text(queue_t *q)
{
	struct reader *r = q->q_ptr;
	mblk_t *hup;

	if (!r || r->ended) return 0;
	if (!r->began) ftb_head(&r->b, r->to);
	r->began = 1;
	for (; r->at < r->to && r->since == emptied; r->at++) {
		const struct ftrace_step *e = at(r->at);

		if (!canputnext(q)) return 0;
		if (!e->kind) continue;
		if (tracer == GRAPH) ftb_graph(r, e);
		else ftb_line(&r->b, e, r->hz);
	}
	ftb_flush(&r->b);
	hup = allocb(1, 0);		/* the end, as in every other file of /proc */
	if (hup) {
		hup->b_datap->db_type = M_HANGUP;
		putnext(q, hup);
	}
	r->ended = 1;
	return 0;
}

int ftrace_close(queue_t *q)
{
	struct reader *r = q->q_ptr;

	q->q_ptr = NULL;
	if (!r) return 0;
	read_ends(r->since);
	pmm_free(r);
	return 0;
}

void ftrace_raw(void (*send)(const void *at, uint32_t size))
{
	const uint32_t since = emptied;
	uint64_t i = read_begins();
	const uint64_t to = written;

	raw.hz      = ticks_a_second();
	raw.from    = on_at;
	raw.to      = dropped && cut == to ? at(to - 1)->ts : wanted ? cntpct() : off_at;
	raw.written = to + dropped;
	raw.steps   = to - i;
	send(&raw, sizeof raw);
	while (i < to && since == emptied) {	/* else somebody has given another command meanwhile */
		const uint64_t k = i % room;
		uint64_t n = k < NSTEPS ? NSTEPS - k : IN_PAGE - (k - NSTEPS) % IN_PAGE;
		if (n > to - i) n = to - i;
		send(at(i), (uint32_t)(n * sizeof(struct ftrace_step)));
		i += n;
	}
	read_ends(since);
}
