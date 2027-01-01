/*
 * uts/os/core/ftrace.c -- ftrace: which functions of the kernel run
 *
 * As in Linux (ADR-0065).  docs/FTRACE.md says how to use it and how it works.
 *
 * The compiler leaves three empty instructions at each function and makes a list of the places
 * (Makefile).  hook() writes a call into them while the kernel runs, and takes it out again.  The
 * call comes to uts/aarch64/ftrace.S and from there to ftrace_enter.
 *
 * That code calls nothing that could be traced itself: this file, string.c, kallsyms.c, printk.c and
 * uart.c are compiled without such places.  Interrupts may come at any moment of it, and what they
 * call is written down too.
 */

#include <stddef.h>
#include <stdint.h>

#include "kappara/arch/trap.h"
#include "kappara/core/ftrace.h"
#include "kappara/core/kallsyms.h"
#include "kappara/core/kmem.h"
#include "kappara/core/printk.h"
#include "kappara/core/string.h"
#include "kappara/io/streams.h"
#include "kappara/proc/sched.h"

/* uts/aarch64/ftrace.S */
extern void ftrace_caller(void), ftrace_begin(void), return_to_handler(void);
uint64_t ftrace_enter(uint64_t fn, uint64_t from, uint64_t sp, int begins);
uint64_t ftrace_leave(uint64_t sp);

/* ---- what is written down ------------------------------------------- */

#define NSTEPS	2048	/* a power of two */

/* One step: a function begins, or it returns. */
struct ftrace_event {
	uint64_t ts;		/* cntpct_el0 */
	uint64_t took;		/* LEAVE: how long it was under way, in the same ticks */
	uint32_t fn;
	uint32_t from;		/* ENTER: where it was called */
	uint32_t tid;
	uint8_t  kind;		/* 0: not written yet */
	uint8_t  cpu;
	uint8_t  depth;		/* how many functions are around it */
};
enum { ENTER = 1, LEAVE };

/* One buffer for all CPUs, so the order is exact.  The oldest steps go when it is full. */
static struct ftrace_event ring[NSTEPS];
static uint64_t     written;	/* all steps since the last reset */
static unsigned     overrun;	/* calls left out, because FTRACE_DEPTH were under way */
static volatile int on;

static enum { NOTHING, FUNCTION, GRAPH } tracer;
static char     function[48];	/* only this one, and what it calls; "": every one */
static char     program[32];	/* only this one; "": every one */
static char     wrong[80];	/* what was wrong with the last command, or "" */
static uint32_t turn;		/* counts the commands, for struct ftrace_ret */
static int      lists;		/* function_graph is on: each thread needs its list */

/* The names of the threads in the buffer, each at its number modulo NNAMES, as in the kernel's own table.
 * They stay when the thread has ended.  Linux has the same, and calls it saved_cmdlines. */
#define NNAMES	256
static struct {
	uint32_t tid;		/* and 1 more: 0 is free */
	char     name[32];
} names[NNAMES];

#define barrier()	__asm__ volatile ("" ::: "memory")

/* (*p)++, and no other CPU gets the same number. */
static uint64_t next(uint64_t *p)
{
	uint64_t was, now;
	uint32_t no;

	__asm__ volatile (
		"1:	ldxr	%0, [%3]\n"
		"	add	%1, %0, #1\n"
		"	stxr	%w2, %1, [%3]\n"
		"	cbnz	%w2, 1b\n"
		: "=&r"(was), "=&r"(now), "=&r"(no)
		: "r"(p)
		: "memory");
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

static struct ftrace_event *step(const struct kthread *t, uint8_t cpu, uint64_t fn, unsigned depth)
{
	struct ftrace_event *e = &ring[next(&written) % NSTEPS];
	const uint32_t tid = t ? t->tid : 0;
	const char *name = t ? t->name : "main";

	if (names[tid % NNAMES].tid != tid + 1) {
		char *to = names[tid % NNAMES].name;
		for (size_t i = 0; i + 1 < sizeof names[0].name && *name; i++) *to++ = *name++;
		*to = '\0';
		names[tid % NNAMES].tid = tid + 1;
	}
	e->kind  = 0;
	barrier();
	e->fn    = (uint32_t)fn;
	e->tid   = tid;
	e->cpu   = cpu;
	e->depth = (uint8_t)depth;
	return e;
}

/* A function begins.  It was called at `from`, and sp is its stack pointer.  begins: the command was for
 * this function.  Gives back where it shall return to. */
uint64_t ftrace_enter(uint64_t fn, uint64_t from, uint64_t sp, int begins)
{
	struct ftrace_event *e;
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
		barrier();
		e->kind = ENTER;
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
	barrier();
	e->kind = ENTER;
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
		struct ftrace_event *e = step(t, cpu, r->f[d].fn, d - r->base);
		e->ts   = now;
		e->took = now - r->f[d].since;
		barrier();
		e->kind = LEAVE;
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

/* ---- the calls in the functions ------------------------------------- */

/* Where the three instructions of each function begin (linker.ld).  The function itself is the third. */
extern uint64_t ftrace_places[], ftrace_places_end[];

#define I_NOP	0xd503201fu		/* nop */
#define I_MOV	0xaa1e03e9u		/* mov x9, x30 */
#define I_BACK	0x17fffffeu		/* b .-8 */

static uint32_t i_bl(const uint32_t *at, void (*to)(void))
{
	return 0x94000000u | (uint32_t)(((uintptr_t)to - (uintptr_t)at) >> 2 & 0x3ffffff);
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
				write_insn(at + 1, i_bl(at + 1, is ? ftrace_begin : ftrace_caller));
			}
		}
		now_valid();
	}
}

/* ---- commands ------------------------------------------------------- */

static void forget(void)
{
	const int was = on;

	on = 0;
	barrier();
	kmemset(ring, 0, sizeof ring);
	kmemset(names, 0, sizeof names);
	written = overrun = 0;
	barrier();
	on = was;
}

static void begin(void)
{
	turn++;
	lists = tracer == GRAPH;
	if (lists) kthread_traced();
	hook(1);
	on = 1;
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
	static const char with[] = " with the name ";
	char *to = wrong;

	*to++ = 'n'; *to++ = 'o'; *to++ = ' ';
	while (*what) *to++ = *what++;
	for (const char *s = with; *s; s++) *to++ = *s;
	while (*name && to < wrong + sizeof wrong - 1) *to++ = *name++;
	*to = '\0';
}

void ftrace_command(const char *s, size_t n)
{
	const char *end = s + n;
	char verb[16], fn[sizeof function], prog[sizeof program];
	int graph;

	s = word(s, end, verb, sizeof verb);
	s = word(s, end, fn, sizeof fn);
	word(s, end, prog, sizeof prog);
	if (!verb[0]) return;
	wrong[0] = '\0';

	if (!kstrcmp(verb, "off")) {
		on = lists = 0;
		hook(0);
	} else if (!kstrcmp(verb, "reset")) {
		forget();
	} else if (!kstrcmp(verb, "on")) {
		if (!tracer) tracer = FUNCTION;
		begin();
	} else if ((graph = !kstrcmp(verb, "function_graph")) || !kstrcmp(verb, "function")) {
		int there = !fn[0];
		for (uint64_t *p = ftrace_places; p < ftrace_places_end && !there; p++)
			there = is_called((uint32_t *)(uintptr_t)*p + 2, fn);
		if (!there) {
			complain("function", fn);
			return;
		}
		on = 0;
		forget();
		tracer = graph ? GRAPH : FUNCTION;
		kmemcpy(function, fn, sizeof function);
		kmemcpy(program, prog, sizeof program);
		begin();
	} else
		complain("command", verb);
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

/* The name of the function that has this address, without what the compiler puts behind it. */
static void ftb_fn(struct ftbuf *b, uint64_t addr)
{
	uint64_t off;
	const char *s = ksym_lookup(addr, &off);

	if (!s) s = "?";
	while (*s && *s != '.') ftb_putc(b, *s++);
}

/* cat-39 */
static void ftb_who(struct ftbuf *b, uint32_t tid)
{
	ftb_str(b, names[tid % NNAMES].tid == tid + 1 ? names[tid % NNAMES].name : "<...>");
	ftb_putc(b, '-');
	ftb_u(b, tid, 0, ' ');
}

/* cat-39 [000] 84.120934: bread <-regfile_read */
static void ftb_function(struct ftbuf *b, const struct ftrace_event *e, uint64_t hz)
{
	ftb_who(b, e->tid);
	ftb_str(b, " [");
	ftb_u(b, e->cpu, 3, '0');
	ftb_str(b, "] ");
	ftb_u(b, e->ts / hz, 0, ' ');
	ftb_putc(b, '.');
	ftb_u(b, e->ts % hz * 1000000 / hz, 6, '0');
	ftb_str(b, ": ");
	ftb_fn(b, e->fn);
	ftb_str(b, " <-");
	ftb_fn(b, e->from - 4);		/* the bl itself */
	ftb_putc(b, '\n');
}

/* "0) + 22.6 us |   ", and without `done` no time.  The signs are those of Linux. */
static void ftb_left(struct ftbuf *b, const struct ftrace_event *e, const struct ftrace_event *done, uint64_t hz)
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

/* One function that calls nobody is one line, and every other one is two, with what it calls between. */
static void ftb_graph(struct ftbuf *b, uint64_t from, uint64_t to, uint64_t hz)
{
	static uint64_t open[NNAMES];	/* of a thread: bit d, a { at depth d waits for its } */
	uint32_t last[KSCHED_NCPU] = { 0 };	/* whose the last line of this CPU was, and 1 more */
	int over[KSCHED_NCPU] = { 0 };	/* its next step is in that line already */

	kmemset(open, 0, sizeof open);
	for (uint64_t i = from; i < to; i++) {
		const struct ftrace_event *e = &ring[i % NSTEPS], *n = NULL;
		const unsigned cpu = e->cpu % KSCHED_NCPU;
		uint64_t *has = &open[e->tid % NNAMES];

		if (!e->kind) continue;
		if (over[cpu]) {
			over[cpu] = 0;
			continue;
		}
		if (last[cpu] && last[cpu] != e->tid + 1) {	/* the CPU goes to another thread */
			ftb_u(b, e->cpu, 0, ' ');
			ftb_str(b, ") ------ ");
			ftb_who(b, last[cpu] - 1);
			ftb_str(b, " => ");
			ftb_who(b, e->tid);
			ftb_putc(b, '\n');
		}
		last[cpu] = e->tid + 1;

		if (e->kind == LEAVE) {
			ftb_left(b, e, e, hz);
			ftb_putc(b, '}');
			if (!(*has >> e->depth & 1)) {	/* where it began is not in the buffer any more */
				ftb_str(b, " /* ");
				ftb_fn(b, e->fn);
				ftb_str(b, " */");
			}
			*has &= ~(1UL << e->depth);
			ftb_putc(b, '\n');
			continue;
		}
		for (uint64_t k = i + 1; k < to && !n; k++)
			if (ring[k % NSTEPS].kind && ring[k % NSTEPS].cpu == e->cpu) n = &ring[k % NSTEPS];
		if (n && (n->kind != LEAVE || n->tid != e->tid || n->depth != e->depth || n->fn != e->fn)) n = NULL;
		over[cpu] = n != NULL;
		ftb_left(b, e, n, hz);
		ftb_fn(b, e->fn);
		ftb_str(b, n ? "();\n" : "() {\n");
		if (!n) *has |= 1UL << e->depth;
	}
}

void ftrace_dump_to_q(queue_t *q)
{
	static const char *const tracers[] = { "nop", "function", "function_graph" };
	struct ftbuf b = { .q = q };
	const int was = on;
	uint64_t hz, all;
	mblk_t *hup;

	/* Nothing is written down meanwhile, or the buffer would be full of this. */
	on = 0;
	__asm__ volatile ("dmb ish; mrs %0, cntfrq_el0" : "=r"(hz) :: "memory");
	all = written;

	if (wrong[0]) {
		ftb_str(&b, "# ftrace: ");
		ftb_str(&b, wrong);
		ftb_putc(&b, '\n');
	}
	ftb_str(&b, "# tracer: ");
	ftb_str(&b, tracers[tracer]);
	ftb_putc(&b, '\n');
	if (all > NSTEPS) {
		ftb_str(&b, "# entries-in-buffer/entries-written: ");
		ftb_u(&b, NSTEPS, 0, ' ');
		ftb_putc(&b, '/');
		ftb_u(&b, all, 0, ' ');
		ftb_putc(&b, '\n');
	}
	if (overrun) {
		ftb_str(&b, "# overrun: ");
		ftb_u(&b, overrun, 0, ' ');
		ftb_str(&b, " calls lay too deep\n");
	}
	if (tracer == FUNCTION) {
		ftb_str(&b, "# TASK-PID CPU TIMESTAMP: FUNCTION\n");
		for (uint64_t i = all > NSTEPS ? all - NSTEPS : 0; i < all; i++)
			if (ring[i % NSTEPS].kind) ftb_function(&b, &ring[i % NSTEPS], hz);
	} else if (tracer == GRAPH) {
		ftb_str(&b, "# CPU DURATION  FUNCTION CALLS\n");
		ftb_graph(&b, all > NSTEPS ? all - NSTEPS : 0, all, hz);
	}
	ftb_flush(&b);

	/* The end, as in every other file of /proc. */
	hup = allocb(1, 0);
	if (hup) {
		hup->b_datap->db_type = M_HANGUP;
		putnext(q, hup);
	}
	barrier();
	on = was;
}
