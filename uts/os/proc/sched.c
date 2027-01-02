/*
 * uts/os/proc/sched.c -- thread scheduler: priorities, one queue for all CPUs
 * =========================================================================
 *
 * What this file is
 * -----------------
 * The portable scheduler.  Knows about threads, the dispatch queues, and
 * cooperative + preemptive yields.  Knows nothing about timers,
 * interrupts, or CPU-specific register layouts -- that all lives in
 * the arch tree (timer driver + context_switch in uts/aarch64/).
 *
 * 64 priorities, one FIFO queue for each
 * --------------------------------------
 * The next thread is the first one in the highest priority that has any.
 * A bitmap of the priorities in use finds it in one step.  Threads of the
 * same priority take turns:
 *
 *     queue of one priority:  A -> B -> C      cur = M
 *
 *     M calls kthread_yield():
 *        M goes to the end of its queue:  A -> B -> C -> M
 *        A is taken from the front:       B -> C -> M,  cur = A
 *        context_switch(&M->sp, A->sp)
 *
 * Kernel threads keep a fixed priority (SCLASS_SYS).  User threads age
 * (SCLASS_TS): one that uses up its quantum of 5 ticks loses priority, and
 * one that wakes up after waiting gets it back, so programs that wait for
 * keys or packets are served before those that only compute.
 *
 * Or they get equal shares of the CPUs (SCLASS_EEVDF, eevdf.c).  Then all of
 * them wait in the queue of one priority, and that file says who is next.
 * sched_use changes from one to the other while they run (ADR-0034).
 *
 * Several CPUs
 * ------------
 * The first CPU (the master) runs the kernel.  The others run only programs,
 * in user mode.  That is how Unix first used a second processor: the kernel
 * needs no lock for each of its data structures, because two CPUs are never
 * in it at once.  Only this file, and the locks it uses, know of the others.
 *
 *   - All ready threads wait in the queue of the master.  A thread may run
 *     elsewhere only if the timer stopped it in user mode (t_in_user, set by
 *     trap_dispatch); dispq_pop_locked gives the others no other ones.
 *   - A system call or a fault on another CPU first moves the thread to the
 *     master: sched_enter_kernel.  From then on it is there until the timer
 *     stops it in user mode again.
 *   - An idle CPU sleeps, the others even without a timer, until one that
 *     queues a thread wakes it: dispq_notify.
 *
 * So programs that compute run in parallel, and what they ask of the kernel
 * is done one after the other.
 *
 * A thread in the kernel is not interrupted by another one either: it goes on
 * until it sleeps, yields or returns to user mode.  An interrupt that finds a
 * reason to switch only notes it in cpu_runrun (SVR4's runrun), and
 * sched_leave_kernel does it.  A kernel thread therefore must not loop for
 * long without kthread_yield or a sleep.
 *
 * Per-thread state
 * ----------------
 *   struct kthread {
 *       void *sp;          // saved kernel SP, the resume point
 *       void *stack_base;  // this thread's stack, KSTACK_SIZE bytes
 *       const char *name;  // for diagnostics
 *       unsigned tid;
 *       enum   state;      // READY / RUNNING / BLOCKED
 *       struct kthread *next;  // dispatch-queue link
 *   };
 *
 * Each thread gets a kernel stack of KSTACK_SIZE.  That's also where
 * the trap frame lands when an IRQ preempts the thread, and the IRQ's
 * work is done on it.  A marker at its end tells of an overflow.
 *
 * Cooperative + preemptive in the same call
 * -----------------------------------------
 * kthread_yield() works whether you call it directly from C or whether
 * it's invoked from the timer-IRQ handler (via sched_tick).  The trick
 * is that context_switch in switch.S only touches callee-saved
 * registers; whatever was on the stack above the switch frame -- a
 * normal C call stack, OR a trap frame from KERNEL_ENTRY -- is
 * preserved untouched on the outgoing thread's stack.  When that
 * thread is later picked again, it resumes back through whatever path
 * brought it in.
 *
 * Thread bootstrap
 * ----------------
 * The first time the scheduler picks a new thread, context_switch
 * pops a synthetic stack frame that kthread_create() laid down:
 *
 *     stack top  ---->  +-----------+
 *                       |  x29 = 0  |
 *                       |  x30 =    | <- thread_trampoline
 *                       +-----------+
 *                       |  x27, x28 | (zeros)
 *                       +-----------+
 *                       |  x25, x26 |
 *                       +-----------+
 *                       |  x23, x24 |
 *                       +-----------+
 *                       |  x21, x22 |
 *                       +-----------+
 *     saved SP -------> |  x19 = fn |
 *                       |  x20 = arg|
 *                       +-----------+
 *
 * After context_switch's ldp's, x19 holds fn, x20 holds arg, and the
 * `ret` jumps to thread_trampoline (uts/aarch64/switch.S) which
 * unmasks IRQs and tail-calls fn(arg).
 */

#include <stdint.h>

#include "kappara/arch/ipi.h"
#include "kappara/arch/timer.h"
#include "kappara/core/clock.h"
#include "kappara/core/ftrace.h"
#include "kappara/core/kmem.h"
#include "kappara/arch/mmu.h"
#include "kappara/core/pmm.h"
#include "kappara/core/printk.h"
#include "kappara/proc/process.h"
#include "kappara/proc/signal.h"
#include "kappara/io/streams.h"
#include "kappara/arch/fpsimd.h"
#include "kappara/proc/eevdf.h"
#include "kappara/proc/sched.h"
#include "kappara/core/string.h"
#include "kappara/fs/vfs.h"

extern void context_switch(void **save_sp, void *new_sp);

/*
 * One slot per CPU; cpu_id is the index.  Only the dispatch queue of the
 * first is used: see "Several CPUs" above.
 */
struct cpu cpus[KSCHED_NCPU];

#ifndef __aarch64__
struct cpu *_only_cpu = &cpus[0];
#endif

/*
 * Threads that called kthread_exit but haven't been reaped yet.
 * Stays global -- any CPU can reap any dying thread, the only rule
 * is "don't reap while standing on the dying thread's stack."
 * to_reap_lock guards the list.
 */
static struct kthread *to_reap;
static spinlock_t      to_reap_lock = SPINLOCK_INIT;

/*
 * Sentinel for `kthread.t_lockp` mid-transition (phase 1: declared,
 * not yet used).  See include/kappara/core/thread_lock.h for the role.
 * No code spin_locks this; it's just a uniquely-identifiable
 * non-NULL pointer.
 */
spinlock_t t_transition_lock = SPINLOCK_INIT;

/* ---- Scheduling classes (phase 4) ---------------------------------------
 *
 * Three classes, matching the SVR4 `sclass_ops` shape but trimmed to
 * the hooks our scheduler currently calls:
 *
 *   sys_class -- fixed priority, no quantum, never preempted by
 *                cl_tick.  Used by every kthread that isn't a user
 *                EL0 thread (uart_rx, klogd-style readers, /proc
 *                qopens, idle).
 *
 *   ts_class  -- inlined ts_dptbl-style aging.  cl_fork stamps the
 *                default priority and a fresh quantum.  cl_tick
 *                ticks the quantum down; on hit zero, demote one
 *                ts_dptbl row (priority dec by 5, floor 0) and
 *                reload the quantum.  cl_wakeup snaps priority back
 *                to `ts_slpret` (= KSCHED_PRI_TS_DEFAULT) so an
 *                I/O-bound thread always returns at default
 *                priority no matter how far it had drifted.
 *
 *   eevdf_class -- equal shares of the CPUs, in eevdf.c.
 *
 * The TS table is collapsed into the constants below.  The full
 * Solaris ts_dptbl has 60 rows of (quantum, tqexp, slpret, maxwait,
 * lwait); here every row is the same (TS_DEMOTE_STEP, slpret,
 * TS_MAXWAIT, TS_LWAIT).  ts_update, further down, uses the last two
 * and TS_BUSY.
 */
#define TS_QUANTUM_TICKS	5	/* of 10 ms */
#define TS_DEMOTE_STEP		5	/* tqexp -- drop 5 priorities per
					 *          quantum exhaustion */
#define TS_MAXWAIT		1	/* maxwait -- seconds a thread may
					 *            wait in the queue */
#define TS_LWAIT		KSCHED_PRI_TS_DEFAULT
					/* lwait -- what it gets then */
#define TS_BUSY			(TS_LWAIT - TS_DEMOTE_STEP)
					/* what the others below it get each
					 * second: one queue less */

/* A tick, 10 ms, in steps of cntpct_el0.  So far apart the clock's interrupts should come. */
static uint64_t tick_len;

static void sys_cl_wakeup(struct kthread *t)
{
	/* Plain SYS thread: a wakeup doesn't change priority.  The
	 * thread already has KSCHED_PRI_SYS_DEFAULT; leave it. */
	(void)t;
}

static int sys_cl_tick(struct kthread *t)
{
	/* SYS class never voluntarily yields from sched_tick.  Phase
	 * 4 keeps round-robin among SYS peers at the same priority by
	 * still letting the timer-driven kthread_yield run -- this
	 * hook only signals "preempt right now" for class reasons,
	 * which SYS never wants. */
	(void)t;
	return 0;
}

static void sys_cl_fork(struct kthread *t)
{
	t->t_pri          = KSCHED_PRI_SYS_DEFAULT;
	t->t_quantum_left = 0;
}

static void ts_cl_wakeup(struct kthread *t)
{
	/* ts_slpret: a thread blocking on I/O gets its priority
	 * snapped back to KSCHED_PRI_TS_DEFAULT regardless of how
	 * far cl_tick had demoted it.  The quantum resets too. */
	t->t_pri          = KSCHED_PRI_TS_DEFAULT;
	t->t_quantum_left = TS_QUANTUM_TICKS;
	t->t_dispwait     = 0;
}

/* So many ticks of its turn the thread has used since the clock's last interrupt: those in which it had
 * this CPU, and one at least (ADR-0071). */
static int ticks_used(const struct kthread *t)
{
	const struct cpu *c = curcpu();
	const uint64_t had = (cntpct() - c->cpu_since + tick_len / 2) / tick_len;
	int used = (int)(had < c->cpu_ticks ? had : c->cpu_ticks);
	if (used < 1) used = 1;
	return used < t->t_quantum_left ? used : t->t_quantum_left;
}

static int ts_cl_tick(struct kthread *t)
{
	t->t_quantum_left -= ticks_used(t);
	if (t->t_quantum_left == 0) {
		/* ts_tqexp: demote one row, floor at KSCHED_PRI_TS_MIN. */
		int newp = t->t_pri - TS_DEMOTE_STEP;
		if (newp < KSCHED_PRI_TS_MIN) newp = KSCHED_PRI_TS_MIN;
		t->t_pri          = newp;
		t->t_quantum_left = TS_QUANTUM_TICKS;
		t->t_dispwait     = 0;
		t->t_back         = 1;
		return 1;	/* preempt: someone may now have higher pri */
	}
	return 0;
}

static void ts_cl_fork(struct kthread *t)
{
	t->t_pri          = KSCHED_PRI_TS_DEFAULT;
	t->t_quantum_left = TS_QUANTUM_TICKS;
	t->t_dispwait     = 0;
}

static const struct sclass_ops sys_class = {
	.name      = "SYS",
	.cl_wakeup = sys_cl_wakeup,
	.cl_tick   = sys_cl_tick,
	.cl_fork   = sys_cl_fork,
};

static const struct sclass_ops ts_class = {
	.name      = "TS",
	.cl_wakeup = ts_cl_wakeup,
	.cl_tick   = ts_cl_tick,
	.cl_fork   = ts_cl_fork,
};

const struct sclass_ops *sclass[3] = {
	[SCLASS_SYS]   = &sys_class,
	[SCLASS_TS]    = &ts_class,
	[SCLASS_EEVDF] = &eevdf_class,
};

enum sclass_id defaultcid = SCLASS_TS;

void kthread_setclass(struct kthread *t, enum sclass_id cid)
{
	if (cid != SCLASS_SYS && cid != defaultcid) return;
	t->t_cid = cid;
	sclass[cid]->cl_fork(t);
}

/* Global wait queue for sys_wait().  Every kthread_exit wakes
 * everyone on it; each waiter re-checks whether ITS target tid is
 * now gone.  A single broadcast is fine -- the cost is one yield
 * per waiter per peer-exit, and waitpid storms aren't a hot path. */
struct wait_queue thread_exit_wq;

/* See sched.h note: kernel pollers sleep on this instead of yielding. */
struct wait_queue sched_tick_wq;

/* CPUs that take part, not the size of the table. */
unsigned sched_ncpu(void)
{
	unsigned n = 1;
	while (n < KSCHED_NCPU && cpus[n].cpu_online) n++;
	return n;
}

unsigned long kthread_cpu_ms(const struct kthread *t)
{
	uint64_t hz, time = t->t_time;
	for (unsigned i = 0; i < KSCHED_NCPU; i++)	/* and the turn that it has now */
		if (cpus[i].cpu_online && cpus[i].cpu_thread == t)
			time += cntpct() - cpus[i].cpu_since;
	/* A handler's time is taken off before the turn's is added (intr_end).  So this can be below 0 for a
	 * moment, when another CPU changes its thread between the two looks at it. */
	if ((int64_t)time < 0) time = 0;
	__asm__ volatile ("mrs %0, cntfrq_el0" : "=r"(hz));
	return hz ? time / (hz / 1000) : 0;
}

void sched_get_cpu_info(unsigned i, struct sched_cpu_info *out)
{
	if (!out) return;
	if (i >= KSCHED_NCPU) {
		out->cpu_id    = 0;
		out->dispq_len = 0;
		out->idle      = 0;
		out->cur_name  = "?";
		out->busy_ms   = 0;
		out->kernel_ms = 0;
		return;
	}
	/* All single-word reads; the snapshot may be stale by the time
	 * the caller formats it, which is fine for a diagnostic dump.
	 * No lock is taken for them, so /proc/cpuload doesn't contend
	 * with the scheduler hot path. */
	struct cpu *c = &cpus[i];
	out->cpu_id    = c->cpu_id;
	out->dispq_len = c->cpu_nrunnable;
	out->idle      = c->cpu_idling;
	out->cur_name  = (c->cpu_thread && c->cpu_thread->name)
			 ? c->cpu_thread->name
			 : "?";
	/*
	 * The thread that asks runs on this CPU for as long as it asks.  Named
	 * here, it would say at every look that the CPU is busy with the
	 * looking, and that CPU is always the first one: it runs all of the
	 * kernel (ADR-0006).  So this CPU is shown as it is without the
	 * thread that asks: with the one that gets it next, the first of the
	 * highest priority in its queue, which then does not count as
	 * waiting, or idle when the queue is empty.
	 */
	if (c == curcpu()) {
		unsigned long f = spin_lock_irq_save(&c->cpu_disp_lock);
		struct kthread *next = c->cpu_qactmap
			? c->cpu_dispq_head[63 - (unsigned)__builtin_clzll(c->cpu_qactmap)]
			: NULL;
		if (next) {
			out->cur_name  = next->name ? next->name : "?";
			out->dispq_len = c->cpu_nrunnable - 1;
		} else if (c->cpu_idle && c->cpu_idle->name) {
			out->cur_name  = c->cpu_idle->name;
		}
		out->idle = !next;
		spin_unlock_irq_restore(&c->cpu_disp_lock, f);
	}
	/* What is not the idle thread's time is work. */
	unsigned long idle = c->cpu_idle ? kthread_cpu_ms(c->cpu_idle) : 0;
	uint64_t hz;
	__asm__ volatile ("mrs %0, cntfrq_el0" : "=r"(hz));
	unsigned long on = c->cpu_online && hz ? (cntpct() - c->cpu_start) / (hz / 1000) : 0;
	out->busy_ms   = on > idle ? on - idle : 0;
	/* What was not user mode either is the kernel's: system calls, interrupts and
	 * the kernel's own threads.  With the stretch of user mode that it is in now. */
	uint64_t user, since;
	do {
		user  = c->cpu_user;
		since = c->cpu_user_since;
	} while (user != c->cpu_user);
	if (since) user += cntpct() - since;
	unsigned long user_ms = hz ? user / (hz / 1000) : 0;
	out->kernel_ms = out->busy_ms > user_ms ? out->busy_ms - user_ms : 0;
}

/*
 * The load average: how many threads ran or waited for a CPU, on average over
 * the last 1, 5 and 15 minutes.  It is BSD's, where uptime and w show it:
 * every five seconds the kernel counts those threads, and each of the three
 * averages goes a part of the way to that count: 1 - exp(-5/60) of it for the
 * minute, 1 - exp(-5/300) and 1 - exp(-5/900) for the others.  4.4BSD does it
 * in whole numbers with 11 bits behind the point (loadav in vm_meter.c); here
 * are 16, so that the average of 15 minutes is as exact as the others.
 *
 * sched_tick calls this on the master, before it wakes the threads that wait
 * for the tick: those only look whether there is work, and are no load.  A
 * CPU's idle thread is none either.
 */
#define LOADAV_TICKS	500		/* five seconds */
#define FSHIFT		16
#define FSCALE		(1UL << FSHIFT)
static const unsigned long cexp[3] = {
	60296,		/* exp(-5/60)  * FSCALE */
	64453,		/* exp(-5/300) * FSCALE */
	65173,		/* exp(-5/900) * FSCALE */
};
static volatile unsigned long avenrun[3];	/* times FSCALE */

static void loadav(void)
{
	unsigned long nrun = MASTER->cpu_nrunnable;	/* all that wait are here */
	for (unsigned i = 0; i < KSCHED_NCPU; i++)
		if (cpus[i].cpu_online && !cpus[i].cpu_idling)
			nrun++;
	for (int i = 0; i < 3; i++)
		avenrun[i] = (cexp[i] * avenrun[i] + nrun * FSCALE * (FSCALE - cexp[i])) >> FSHIFT;
}

void sched_get_counts(struct sched_counts *out)
{
	uint64_t hz;
	__asm__ volatile ("mrs %0, cntfrq_el0" : "=r"(hz));
	out->pswitch = out->syscall = 0;
	for (unsigned i = 0; i < KSCHED_NCPU; i++) {
		out->pswitch += cpus[i].cpu_pswitch;
		out->syscall += cpus[i].cpu_syscall;
	}
	for (int k = 0; k < INTR_KINDS; k++) {
		uint64_t took = 0;
		for (unsigned i = 0; i < KSCHED_NCPU; i++) {
			out->intr[k][i] = cpus[i].cpu_intr[k];
			took += cpus[i].cpu_intr_time[k];
		}
		out->intr_us[k] = hz ? took * 1000 / (hz / 1000) : 0;
	}
	/* To the nearest hundredth, as uptime prints it. */
	for (int i = 0; i < 3; i++)
		out->loadavg[i] = (avenrun[i] * 100 + FSCALE / 2) >> FSHIFT;
}

/*
 * The numbers of threads (ADR-0020).
 *
 * A number goes up from 1, begins again below MAXPID, and is skipped while it is in use.
 * That is newproc() of Research Unix with its counter mpid; the Seventh Edition set the
 * top to 30000 and skipped the number of a living process group as well, and System V
 * Release 4 kept both (MAXPID in sys/param.h, pid_assign).  In use is the number of a
 * thread in the table, of a group or session that such a thread is in, and of a zombie.
 *
 * tid_table holds the threads that are there, KSCHED_NTHREAD at most, each at its number
 * modulo KSCHED_NTHREAD, so that finding one stays a single step.  A number whose place is
 * taken is skipped too.  Here kappara leaves System V, which chains the numbers of one
 * hash value (prfind): no chains, and for that a limit, which memory reaches first.
 *
 * A thread is in the table from kthread_create until it is reaped, the DEAD ones too.
 */
#define MAXPID		30000	/* the numbers are 1 .. MAXPID-1 */
#define KSCHED_NTHREAD	256	/* threads at one time */
static struct kthread *tid_table[KSCHED_NTHREAD];
static unsigned        nthread;		/* places of tid_table that are taken */
static unsigned        mpid;		/* the number that was given last */

/*
 * What a thread ended with, kept until somebody asks for it with wait(), which takes it
 * out.  In Unix the process itself stays for that, as a zombie in the process table, and
 * only its parent may ask.  In kappara every thread may ask for every thread, so nothing
 * says who will: only the number and the value stay, in a table of their own.  When all
 * KSCHED_NZOMB are in use, the one that has waited longest goes.
 */
#define KSCHED_NZOMB	256
static struct zombie {
	unsigned      z_tid;		/* 0: free */
	int           z_status;
	unsigned      z_sig;		/* the signal that ended it, or 0 */
	unsigned long z_seq;		/* the order in which they ended */
} zombies[KSCHED_NZOMB];
static unsigned long   zombie_seq;

static spinlock_t      tid_lock = SPINLOCK_INIT;	/* all of the above */

/* Is the number n in use?  tid_lock is held. */
static int tid_in_use(unsigned n)
{
	if (tid_table[n % KSCHED_NTHREAD]) return 1;
	for (unsigned i = 0; i < KSCHED_NTHREAD; i++) {
		const struct kthread *t = tid_table[i];
		if (t && (t->t_pgrp == n || t->t_session == n)) return 1;
	}
	for (unsigned i = 0; i < KSCHED_NZOMB; i++)
		if (zombies[i].z_tid == n) return 1;
	return 0;
}

/*
 * Give t the next free number and its place in the table.  -1 when KSCHED_NTHREAD threads
 * are there.  (Also when a place is free and none of its numbers is, which takes more than
 * a hundred zombies on one place.)  Once round all the numbers is at most 30000 short looks.
 */
static int tid_assign(struct kthread *t)
{
	int rc = -1;
	unsigned long f = spin_lock_irq_save(&tid_lock);
	for (unsigned looked = 1; nthread < KSCHED_NTHREAD && looked < MAXPID; looked++) {
		if (++mpid >= MAXPID) mpid = 1;
		if (tid_in_use(mpid)) continue;
		t->tid = mpid;
		tid_table[mpid % KSCHED_NTHREAD] = t;
		nthread++;
		rc = 0;
		break;
	}
	spin_unlock_irq_restore(&tid_lock, f);
	return rc;
}

/* The thread goes: its place is free.  Its number stays in use while a zombie has it. */
static void tid_release(struct kthread *t)
{
	unsigned long f = spin_lock_irq_save(&tid_lock);
	if (tid_table[t->tid % KSCHED_NTHREAD] == t) {
		tid_table[t->tid % KSCHED_NTHREAD] = NULL;
		nthread--;
	}
	spin_unlock_irq_restore(&tid_lock, f);
}

static void kstack_free(void *stack);

/*
 * Multi-priority dispatch helpers -- SVR4 disp_t shape.
 *
 * cpu_dispq_head[p]/cpu_dispq_tail[p] is the FIFO at priority p.
 * cpu_qactmap has bit p set iff that FIFO is non-empty.
 * cpu_maxrunpri caches the highest set bit (or KSCHED_PRI_IDLE).
 * cpu_nrunnable totals every priority; cpu_nmovable counts those that any
 * CPU may run.  Both are read unlocked as well.
 *
 * All these fields are touched by every push/pop and protected by
 * c->cpu_disp_lock.
 */
static inline int dispq_clamp_pri(int pri)
{
	if (pri < 0)              return 0;
	if (pri >= KSCHED_NPRI)   return KSCHED_NPRI - 1;
	return pri;
}

static inline void dispq_recompute_max(struct cpu *c)
{
	c->cpu_maxrunpri = c->cpu_qactmap
		? (int)(63 - (unsigned)__builtin_clzll(c->cpu_qactmap))
		: KSCHED_PRI_IDLE;
}

/*
 * The record of the scheduler's steps (ADR-0032).  It is under the first CPU's cpu_disp_lock, which
 * everybody holds who changes a queue or gives a CPU to a thread.  When nobody has asked for a
 * record, and when it is full, `on` is 0 and nothing is written.
 */
static struct {
	int              on;
	unsigned         n;
	uint64_t         since;		/* in ticks of cntpct_el0 */
	uint64_t         us;		/* a tick in microseconds, times 2^32 */
	unsigned         threads;	/* that there were when it began */
	unsigned         mode;		/* what it says of the thread on the first CPU */
	struct disp_step step[DISP_STEPS];
} disp_record;

static uint32_t disp_us(void)
{
	return (uint32_t)(((cntpct() - disp_record.since) * disp_record.us) >> 32);
}

/* What a step says, all but the time. */
static struct disp_step disp_says(enum disp_what what, const struct kthread *t, int pri, unsigned cpu)
{
	/* A CPU that is not the first one has only threads in user mode (ADR-0006).  A thread that has
	 * never run is a new one; what it will be, a program's or the kernel's, its class says later. */
	const unsigned mode = what == DISP_QUEUE && !t->t_time ? DISP_NEW
			    : t->t_cid == SCLASS_SYS ? DISP_KERNEL
			    : t->t_in_user || (what == DISP_RUN && cpu) ? DISP_USER : DISP_CALL;
	struct disp_step s = {
		.ds_tid  = (unsigned)t->tid & 0x7fff,
		.ds_pri  = (unsigned)pri & 63,
		.ds_what = (unsigned)what & 7,
		.ds_mode = mode & 3,
		.ds_cpu  = cpu & 7,
		.ds_used = (unsigned)(t->t_cid == SCLASS_TS ? TS_QUANTUM_TICKS - t->t_quantum_left : 0) & 7,
	};
	if (t->t_cid == SCLASS_EEVDF) eevdf_says(&s, t);
	return s;
}

static __attribute__((noinline)) void disp_write(enum disp_what what, const struct kthread *t, int pri, unsigned cpu)
{
	struct cpu *c = curcpu();
	struct disp_step *s = &disp_record.step[disp_record.n++];
	*s = disp_says(what, t, pri, cpu);
	s->ds_when = disp_us();
	if (what == DISP_RUN && !cpu) disp_record.mode = s->ds_mode;
	disp_record.on = disp_record.n < DISP_STEPS;
	if (c->cpu_intr_step) {		/* an interrupt has done it: its handler, or it ended this CPU's rest */
		struct disp_step *i = &disp_record.step[c->cpu_intr_step];
		if (what == DISP_QUEUE) {
			i->ds_owed++;
			s->ds_cpu = i->ds_pri + 1;	/* who put it there: the end of its line says so */
		} else if (what == DISP_RUN && s->ds_tid != i->ds_tid) {
			i->ds_due = 1;
			c->cpu_intr_step = 0;
		}
	}
}

static inline void disp_note(enum disp_what what, const struct kthread *t, int pri, unsigned cpu)
{
	if (disp_record.on) disp_write(what, t, pri, cpu);
}

/* The step of an interrupt has the thread that it interrupts, or 0 when the CPU was at rest, and in the
 * place of the priority who it is.  The rest comes to it later: what it does from disp_write, and how long
 * its handler took from disp_took. */
static __attribute__((noinline)) void disp_intr(struct cpu *c, enum intr_kind kind)
{
	spin_lock(&MASTER->cpu_disp_lock);
	c->cpu_intr_step = 0;
	if (disp_record.on) {
		struct disp_step *s = &disp_record.step[disp_record.n];
		*s = disp_says(DISP_INTR, c->cpu_thread, (int)kind, c->cpu_id);
		if (c->cpu_thread == c->cpu_idle) s->ds_tid = 0;
		s->ds_used  = 0;
		s->ds_owed  = s->ds_due = 0;
		s->ds_share = 0;
		s->ds_when  = disp_us();
		if (kind == INTR_CORES) {	/* another CPU called: call_core */
			s->ds_used    = c->cpu_caller & 7;
			c->cpu_caller = 0;
		}
		c->cpu_intr_step = (uint16_t)disp_record.n++;
		disp_record.on = disp_record.n < DISP_STEPS;
	}
	spin_unlock(&MASTER->cpu_disp_lock);
}

static __attribute__((noinline)) void disp_took(const struct cpu *c, uint64_t took)
{
	spin_lock(&MASTER->cpu_disp_lock);
	if (c->cpu_intr_step)
		disp_record.step[c->cpu_intr_step].ds_share = (int32_t)((took * disp_record.us * 10) >> 32);
	spin_unlock(&MASTER->cpu_disp_lock);
}

/* An interrupt has come: the CPU leaves its thread where it is and calls the handler. */
void intr_begin(enum intr_kind kind)
{
	struct cpu *c = curcpu();
	c->cpu_intr[kind]++;
	c->cpu_intr_kind = (uint8_t)kind;
	if (disp_record.on) disp_intr(c, kind);
	trace(IRQ_HANDLER_ENTRY, kind);
	c->cpu_intr_since = cntpct();	/* to write that down is not the handler's work */
}

/* The handler has done its work, or it is about to give the CPU to another thread.  That time is not the
 * thread's that it interrupted. */
static void intr_over(struct cpu *c)
{
	const uint64_t took = cntpct() - c->cpu_intr_since;
	trace(IRQ_HANDLER_EXIT, c->cpu_intr_kind);
	c->cpu_intr_since = 0;
	c->cpu_intr_time[c->cpu_intr_kind] += took;
	c->cpu_thread->t_time -= took;
	if (c->cpu_intr_step) disp_took(c, took);
}

/* The CPU goes on where it was interrupted, or with a more urgent thread that the interrupt has woken.  When it was at
 * rest, what the idle loop does next is still because of this interrupt. */
static void kthread_preempt(void);
void intr_end(void)
{
	struct cpu *c = curcpu();
	if (c->cpu_intr_since) intr_over(c);
	if (c->cpu_runrun && c->cpu_thread->t_in_user) {	/* ADR-0076 */
		c->cpu_runrun = 0;
		kthread_preempt();
		c = curcpu();		/* this thread goes on, perhaps on another CPU */
	}
	if (c->cpu_thread != c->cpu_idle) {
		c->cpu_intr_step = 0;
		trace(IRQ_RETURNS);
	}
}

/* The clock has interrupted the thread of the first CPU, with IRQs masked. */
static void disp_tick(const struct kthread *t)
{
	if (!disp_record.on || t->t_cid == SCLASS_SYS
	 || disp_record.mode == (t->t_in_user ? DISP_USER : DISP_CALL)) return;
	spin_lock(&MASTER->cpu_disp_lock);
	disp_note(DISP_RUN, t, t->t_pri, 0);
	spin_unlock(&MASTER->cpu_disp_lock);
}

unsigned disp_end(const struct disp_step **first, uint32_t *us, unsigned *threads)
{
	unsigned long f = spin_lock_irq_save(&MASTER->cpu_disp_lock);
	disp_record.on = 0;
	spin_unlock_irq_restore(&MASTER->cpu_disp_lock, f);
	*first   = disp_record.step;
	*us      = disp_us();
	*threads = disp_record.threads;
	return disp_record.n;
}

/* Who runs, and then who waits, the next one first.  The caller holds cpu_disp_lock. */
static unsigned disp_who(struct disp_step *to, unsigned room)
{
	unsigned n = 0;
	for (unsigned i = 0; i < KSCHED_NCPU; i++) {
		const struct kthread *t = cpus[i].cpu_thread;
		if (t && t != cpus[i].cpu_idle && n < room)
			to[n++] = disp_says(DISP_RUN, t, t->t_pri, i);
	}
	for (int pri = KSCHED_NPRI - 1; pri >= 0; pri--)
		for (const struct kthread *t = MASTER->cpu_dispq_head[pri]; t && n < room; t = t->next)
			to[n++] = disp_says(DISP_QUEUE, t, pri, 0);
	return n;
}

unsigned disp_now(const struct disp_step **first)
{
	static struct disp_step now[KSCHED_NCPU + KSCHED_NTHREAD];
	unsigned long f = spin_lock_irq_save(&MASTER->cpu_disp_lock);
	if (eevdf_on()) eevdf_look();
	const unsigned n = disp_who(now, sizeof(now) / sizeof(now[0]));
	spin_unlock_irq_restore(&MASTER->cpu_disp_lock, f);
	*first = now;
	return n;
}

/* With each record the class EEVDF begins anew to count what everybody should have got.  ftrace goes on with this. */
static uint32_t share_before;

/* A record begins, with who runs and who waits.  The caller holds cpu_disp_lock. */
static void disp_start(void)
{
	uint64_t hz;
	for (unsigned i = 0; i < KSCHED_NCPU; i++) {	/* they were of the old record */
		cpus[i].cpu_intr_step = 0;
		cpus[i].cpu_caller    = 0;
	}
	__asm__ volatile ("mrs %0, cntfrq_el0" : "=r"(hz));
	disp_record.us    = (1000000ULL << 32) / hz;
	disp_record.since = cntpct();
	if (eevdf_on()) {
		share_before += (uint32_t)disp_says(DISP_RUN, curthread, 0, 0).ds_share;
		eevdf_record();
	}
	disp_record.n     = disp_who(disp_record.step, DISP_STEPS);
	disp_record.on    = 1;
	disp_record.mode  = disp_record.step[0].ds_mode;	/* who looks is on the first CPU */
	disp_record.threads = 0;	/* a new one is counted when it comes, by DISP_NEW */
	for (unsigned i = 0; i < KSCHED_NTHREAD; i++) {
		const struct kthread *t = tid_table[i];
		disp_record.threads += t && t->t_pri != KSCHED_PRI_IDLE && t->state != KT_DEAD
				       && (t->t_time || t->state == KT_RUNNING);
	}
}

unsigned disp_begin(const struct disp_step **first)
{
	unsigned long f = spin_lock_irq_save(&MASTER->cpu_disp_lock);
	disp_start();
	const unsigned n = disp_record.n;
	spin_unlock_irq_restore(&MASTER->cpu_disp_lock, f);
	*first = disp_record.step;
	return n;
}

/* ---- What ftrace writes down of a thread (ADR-0074) ---------------------- */

void sched_says(const struct kthread *t, struct ftrace_step *say, struct ftrace_of *of)
{
	struct disp_step s = { 0 };
	of->prio = (int8_t)t->t_pri;
	of->mode = t->t_cid == SCLASS_SYS ? FTRACE_KERNEL : t->t_in_user ? FTRACE_USER : FTRACE_CALL;
	if (t->t_cid == SCLASS_TS) of->used = (uint8_t)((TS_QUANTUM_TICKS - t->t_quantum_left) * 10);
	say->eevdf = (uint8_t)eevdf_on();
	if (!say->eevdf) return;
	eevdf_says(&s, t);
	if (t->t_cid == SCLASS_EEVDF) {
		of->owed = s.ds_owed;
		of->due  = s.ds_due;
	}
	say->share = (int32_t)(share_before + (uint32_t)s.ds_share);
}

/* Who has a CPU, who waits, the next one first, and who sleeps.  The caller holds cpu_disp_lock, and is on the first
 * CPU: nobody is made, woken or ended there meanwhile.  Another CPU may have taken a thread off and waits for the lock
 * to put it into its queue.  That one waits too, behind all the others, or in front of those of its priority (R+). */
static void say_states(void)
{
	uint8_t said[KSCHED_NTHREAD / 8] = { 0 };
	if (eevdf_on()) eevdf_look();
	for (unsigned i = 0; i < KSCHED_NCPU; i++) {
		const struct kthread *t = cpus[i].cpu_thread;
		if (!t || t == cpus[i].cpu_idle) continue;
		trace(SCHED_STATE, t, 'O', i);
		said[t->tid % KSCHED_NTHREAD / 8] |= (uint8_t)(1 << t->tid % 8);
	}
	for (int pri = KSCHED_NPRI - 1; pri >= 0; pri--)
		for (const struct kthread *t = MASTER->cpu_dispq_head[pri]; t; t = t->next) {
			trace(SCHED_STATE, t, 'R', 0u);
			said[t->tid % KSCHED_NTHREAD / 8] |= (uint8_t)(1 << t->tid % 8);
		}
	for (unsigned i = 0; i < KSCHED_NTHREAD; i++) {
		const struct kthread *t = tid_table[i];
		if (!t || said[i / 8] >> i % 8 & 1 || t->t_pri == KSCHED_PRI_IDLE || t->state == KT_DEAD) continue;
		if (t->state != KT_BLOCKED && !t->t_time) continue;	/* just made: SCHED_WAKEUP_NEW comes later */
		trace(SCHED_STATE, t, t->state != KT_BLOCKED ? 'R' : t->t_stopsig ? 'T' : 'S', 0u);
	}
}

void sched_states(void (*begin)(int))
{
	unsigned long f = spin_lock_irq_save(&MASTER->cpu_disp_lock);
	begin(1);
	say_states();
	spin_unlock_irq_restore(&MASTER->cpu_disp_lock, f);
}

/* Put t into the queue of its priority: at the end, or in front when it was displaced before its turn was over.  In the
 * class EEVDF its deadline says where it stands there.  Caller MUST hold c->cpu_disp_lock. */
static void dispq_push_locked(struct cpu *c, struct kthread *t)
{
	if (eevdf_on())
		eevdf_enter(t);
	int pri = dispq_clamp_pri(t->t_pri);
	disp_note(t->t_front ? DISP_FRONT : DISP_QUEUE, t, pri, 0);
	if (t->t_cid == SCLASS_EEVDF) {
		eevdf_insert(t);
	} else if (t->t_front && c->cpu_dispq_head[pri]) {
		t->next = c->cpu_dispq_head[pri];
		c->cpu_dispq_head[pri] = t;
	} else {
		t->next = NULL;
		if (c->cpu_dispq_tail[pri])
			c->cpu_dispq_tail[pri]->next = t;
		else
			c->cpu_dispq_head[pri] = t;
		c->cpu_dispq_tail[pri] = t;
	}
	t->t_front = 0;
	c->cpu_qactmap |= (uint64_t)1 << pri;
	if (pri > c->cpu_maxrunpri)
		c->cpu_maxrunpri = pri;
	c->cpu_nrunnable++;
	c->cpu_nmovable += (unsigned)t->t_in_user;
	/* The first CPU gives way to a more urgent thread before it goes on in user mode, and does not wait for the
	 * clock (ADR-0076).  It is System V's runrun. */
	if (pri > MASTER->cpu_thread->t_pri)
		MASTER->cpu_runrun = 1;
}

/* Take the first thread of the highest priority that CPU `for_cpu` may run,
 * or the one that the class EEVDF chooses.  That may be `stays`: the thread that
 * runs there and may go on, or NULL.  Caller MUST hold c->cpu_disp_lock.
 *
 * In the class TS `stays` goes on when it is more urgent than all that wait, and until its turn is over when others
 * are as urgent (ADR-0076).  Only on the first CPU it gives way even then to one that needs the kernel, which no other
 * CPU can run, and goes on on another one. */
static struct kthread *dispq_pop_locked(struct cpu *c, const struct cpu *for_cpu,
					struct kthread *stays)
{
	int any = for_cpu == MASTER;
	if (!any && !c->cpu_nmovable)
		return NULL;
	for (uint64_t map = c->cpu_qactmap; map; ) {
		int pri = (int)(63 - (unsigned)__builtin_clzll(map));
		map &= ~((uint64_t)1 << pri);
		const int less = stays && stays->t_cid == SCLASS_TS
			      && (pri < stays->t_pri || (pri == stays->t_pri && !stays->t_back));
		if (less && !any)
			return stays;
		struct kthread *before = NULL, *t = c->cpu_dispq_head[pri];
		if (t->t_cid == SCLASS_EEVDF) {
			t = eevdf_first(for_cpu, stays, &before);
			if (t && t == stays) return t;
		} else while (t && (less ? t->t_in_user : !any && !t->t_in_user)) {
			before = t;
			t = t->next;
		}
		if (!t) continue;
		if (before) before->next = t->next;
		else c->cpu_dispq_head[pri] = t->next;
		if (c->cpu_dispq_tail[pri] == t)
			c->cpu_dispq_tail[pri] = before;
		if (!c->cpu_dispq_head[pri]) {
			c->cpu_qactmap &= ~((uint64_t)1 << pri);
			dispq_recompute_max(c);
		}
		t->next = NULL;
		c->cpu_nrunnable--;
		c->cpu_nmovable -= (unsigned)t->t_in_user;
		return t;
	}
	return NULL;
}

/*
 * Once a second: the threads of programs that wait in the queue go up, with a
 * new quantum, behind those that have that priority already.
 *
 * One that the look before found here too, and that has not used up its
 * quantum since, gets the priority of one that comes back from a sleep
 * (ADR-0025).  Without this a thread that has used up its time waits for the
 * master as long as threads that sleep often keep it busy: each sleep gives
 * them their priority back.  A short turn in between changes nothing: who gets
 * only those still waits.
 *
 * Every other one below TS_BUSY gets TS_BUSY (ADR-0033).  So busy threads walk
 * down through the queues again each second, and do not stay in the last one.
 * It is one queue less than after a sleep: who sleeps still goes first.
 * Those that have a CPU are lifted at the same moment and go on there.  If they
 * were not, one that waited would be more urgent now, and take the CPU away
 * (ADR-0076).  So is one that has just left its CPU and is not in its queue yet
 * (cpu_pending_requeue).  All of that changes only under cpu_disp_lock.
 *
 * System V Release 4 does it in ts_update, once a second from a timeout,
 * with ts_maxwait and ts_lwait of the thread's row in ts_dptbl.  In Solaris's
 * table ts_maxwait is 0: every thread that waits is lifted, as high as one
 * that slept.  Here every row has the same numbers, and sched_tick looks at the
 * clock for the second.  Threads of the class SYS stay where they are.
 */
static void dispq_notify(void);
static void ts_update(void)
{
	struct cpu *c = MASTER;
	struct kthread *lifted = NULL, **end = &lifted;
	unsigned long f = spin_lock_irq_save(&c->cpu_disp_lock);

	for (unsigned i = 0; i < 2 * KSCHED_NCPU; i++) {
		const struct cpu *on = &cpus[i / 2];
		struct kthread *t = i % 2 ? on->cpu_pending_requeue : on->cpu_thread;
		if (!on->cpu_online || !t || t->t_cid != SCLASS_TS || t->t_pri >= TS_BUSY) continue;
		t->t_pri          = TS_BUSY;
		t->t_quantum_left = TS_QUANTUM_TICKS;
	}
	for (int pri = KSCHED_PRI_TS_MIN; pri < TS_LWAIT; pri++) {
		struct kthread *before = NULL, *t = c->cpu_dispq_head[pri];
		while (t) {
			struct kthread *next = t->next;
			if (t->t_cid != SCLASS_TS
			 || (++t->t_dispwait <= TS_MAXWAIT && pri >= TS_BUSY)) {
				before = t;
			} else {
				/* Out of its row; the others keep their order. */
				if (before) before->next = next;
				else c->cpu_dispq_head[pri] = next;
				if (c->cpu_dispq_tail[pri] == t)
					c->cpu_dispq_tail[pri] = before;
				c->cpu_nrunnable--;
				c->cpu_nmovable -= (unsigned)t->t_in_user;
				t->next = NULL;
				*end = t;
				end = &t->next;
			}
			t = next;
		}
		if (!c->cpu_dispq_head[pri])
			c->cpu_qactmap &= ~((uint64_t)1 << pri);
	}
	dispq_recompute_max(c);
	while (lifted) {
		struct kthread *t = lifted;
		const int was = t->t_pri;
		lifted = t->next;
		t->t_pri          = t->t_dispwait > TS_MAXWAIT ? TS_LWAIT : TS_BUSY;
		t->t_quantum_left = TS_QUANTUM_TICKS;
		if (t->t_pri == TS_LWAIT)
			t->t_dispwait = 0;
		dispq_push_locked(c, t);
		trace(SCHED_CHANGE_PRI, t, was);
	}
	spin_unlock_irq_restore(&c->cpu_disp_lock, f);
	dispq_notify();		/* one of them may be more urgent than a thread that runs */
}

/* One CPU calls another: there is something for it in the queue.  The record says who called (ADR-0053). */
static void call_core(unsigned i)
{
	if (disp_record.on)
		cpus[i].cpu_caller = (uint8_t)(curcpu()->cpu_id + 1);
	__asm__ volatile ("dsb ishst" ::: "memory");	/* that CPU sees the queue as it is now: before the IRQ */
	trace(IPI_SEND_CPU, i);
	ipi_send(i);
}

/* The priority of the most urgent thread that waits and may go on on any CPU.  The caller holds cpu_disp_lock. */
static int movable_pri(void)
{
	for (uint64_t map = MASTER->cpu_nmovable ? MASTER->cpu_qactmap : 0; map; ) {
		const int pri = (int)(63 - (unsigned)__builtin_clzll(map));
		for (const struct kthread *t = MASTER->cpu_dispq_head[pri]; t; t = t->next)
			if (t->t_in_user) return pri;
		map &= ~((uint64_t)1 << pri);
	}
	return KSCHED_PRI_IDLE;
}

/* The CPU with the least urgent thread of all.  The caller holds cpu_disp_lock.  The first CPU is the last choice. */
static unsigned least_urgent(void)
{
	unsigned least = 0;
	for (unsigned i = 1; i < KSCHED_NCPU; i++)
		if (cpus[i].cpu_online && cpus[i].cpu_thread->t_pri <= cpus[least].cpu_thread->t_pri)
			least = i;
	return least;
}

/*
 * Wake a CPU that sleeps for the threads in the queue.  Not under its lock.
 *
 * No wake-up is lost: this queues first and then looks who sleeps, and a CPU
 * says that it sleeps first and then looks into the queue (sched_idle_loop),
 * both with a barrier in between.
 *
 * When none sleeps, one that waits may still be more urgent than one that runs.  Then the CPU of the least
 * urgent one is called, and gives it up (ADR-0076).  It does not wait for the end of a turn.
 */
static void dispq_notify(void)
{
	struct cpu *me = curcpu();
	__asm__ volatile ("dmb ish" ::: "memory");
	if (me != MASTER && MASTER->cpu_nrunnable > MASTER->cpu_nmovable)
		call_core(0);		/* only the master can run that one */
	if (!MASTER->cpu_nmovable)
		return;
	/* The master last: it is needed for the kernel. */
	for (unsigned i = KSCHED_NCPU; i-- > 0; )
		if (&cpus[i] != me && cpus[i].cpu_online && cpus[i].cpu_idling) {
			call_core(i);
			return;
		}
	unsigned long f = spin_lock_irq_save(&MASTER->cpu_disp_lock);
	const unsigned least = least_urgent();
	const int more = movable_pri() > cpus[least].cpu_thread->t_pri;
	spin_unlock_irq_restore(&MASTER->cpu_disp_lock, f);
	if (more && &cpus[least] != me)		/* this CPU has just chosen, or looks at runrun */
		call_core(least);
}

/* Queue a thread that was woken or created: SCHED_WAKEUP or SCHED_WAKEUP_NEW. */
static void dispq_push(struct kthread *t, enum ftrace_what why)
{
	unsigned long f = spin_lock_irq_save(&MASTER->cpu_disp_lock);
	dispq_push_locked(MASTER, t);
	trace(why, t);
	spin_unlock_irq_restore(&MASTER->cpu_disp_lock, f);
	dispq_notify();
}

void sched_init(void)
{
	static struct kthread main_thread;
	main_thread.name  = "main";
	main_thread.tid   = 0;
	main_thread.state = KT_RUNNING;
	main_thread.t_pri = KSCHED_PRI_IDLE;	/* doubles as cpu 0's idle */
	main_thread.t_cid = SCLASS_SYS;
	/* Initial main_thread is the boot session leader: tid 0 / pgrp 0
	 * / session 0.  user-init (and any subsequent shell) gets the
	 * inherited 0; calling setsid() in the shell promotes it to its
	 * own session + pgrp.  Pgrp 0 signals are a no-op so transient
	 * "before anyone called setsid" state is harmless. */
	main_thread.t_pgrp    = 0;
	main_thread.t_session = 0;
	/* Phase R1: main thread is the first thread of init_process,
	 * which wraps the boot-time L0 page table.  All subsequent
	 * kthread_create calls inherit t_proc until R1c2 sys_execve
	 * starts handing out fresh processes. */
	main_thread.t_proc    = &init_process;
	main_thread.next  = NULL;

	/* Initialise every CPU's disp_t to "no runnable threads".  BSS
	 * zero already gives us qactmap=0 and nrunnable=0; we just need
	 * maxrunpri = KSCHED_PRI_IDLE (which is -1, NOT zero). */
	for (unsigned i = 0; i < KSCHED_NCPU; i++)
		cpus[i].cpu_maxrunpri = KSCHED_PRI_IDLE;

	/* Initialize core 0's per-CPU struct and publish via TPIDR_EL1
	 * before anything touches curcpu/curthread.  Spinlocks live
	 * in the bss-zeroed `cpus` array so they start unlocked. */
	cpus[0].cpu_id        = 0;
	cpus[0].cpu_thread    = &main_thread;
	cpus[0].cpu_idle      = &main_thread;	/* main IS our idle */
	set_curcpu(&cpus[0]);

	/*
	 * Polymorphic state lock: main_thread is KT_RUNNING on cpu 0,
	 * so its t_lockp is cpu 0's cpu_thread_lock per the discipline
	 * documented on struct kthread::t_lockp.  Phase 1 sets the
	 * pointer for future readers; nothing reads it yet.
	 */
	main_thread.t_lockp   = &cpus[0].cpu_thread_lock;

	/* Core 0 starts on its idle (== main) thread.  Mark it so. */
	cpus[0].cpu_idling = 1;
	__asm__ volatile ("mrs %0, cntfrq_el0" : "=r"(tick_len));
	tick_len /= 100;
	cpus[0].cpu_start = cpus[0].cpu_since = cpus[0].cpu_ticked = cntpct();
	cpus[0].cpu_online = 1;

	fpsimd_init_this_cpu();
	eevdf_init();

	tid_table[0] = &main_thread;	/* number 0 is never given again */
	nthread = 1;
	kprintf("sched: cpu 0 main thread is tid=0\n");
}

static struct kthread *kthread_create_internal(const char *name,
                                               void (*fn)(void *), void *arg)
{
	struct kthread *t = kmalloc(sizeof(*t));
	if (!t)
		return NULL;
	/* Slab returns recycled memory; zero the whole struct so any
	 * field we don't explicitly assign (fdt[], future signal
	 * fields, ...) starts clean instead of holding stale bytes
	 * from a previously freed thread. */
	kmemset(t, 0, sizeof(*t));
	void *stack = kstack_alloc();
	if (!stack) {
		kfree(t);
		return NULL;
	}

	/* Copy `name` into t->comm so the caller can pass a string with
	 * any lifetime (a stack-allocated basename from sys_execve, a
	 * .rodata literal, ...) and t->name stays valid for as long as
	 * the kthread does.  Bounded to comm[31] + NUL. */
	if (name) {
		size_t i = 0;
		while (name[i] && i + 1 < sizeof(t->comm)) {
			t->comm[i] = name[i];
			i++;
		}
		t->comm[i] = '\0';
	}
	t->name       = t->comm;
	if (tid_assign(t) < 0) {
		/* KSCHED_NTHREAD threads are there.  The caller hears NULL, as when memory
		 * is missing, and gives back what it has made so far. */
		kstack_free(stack);
		kfree(t);
		return NULL;
	}
	t->stack_base = stack;
	t->t_ret      = ftrace_ret_new();
	t->state      = KT_READY;
	/* Default class is SYS; sys_execve flips child threads to TS
	 * (via kthread_setclass) right after this returns.  cl_fork
	 * sets t_pri + t_quantum_left for the class. */
	t->t_cid      = SCLASS_SYS;
	sclass[SCLASS_SYS]->cl_fork(t);
	/* Inherit session + pgrp + process from the creator -- classic
	 * Unix fork() semantics applied to our spawn-shaped model.
	 * setsid / setpgid still get to override at the receiver's
	 * end.  Phase R1: t_proc inheritance means a newly created
	 * thread shares the parent's vm_map, which is the natural
	 * pthread_create shape -- if a future caller wants a fresh
	 * address space it'll be sys_execve's job to install one. */
	{
		struct kthread *parent = curthread;
		if (parent) {
			t->t_session = parent->t_session;
			t->t_pgrp    = parent->t_pgrp;
			t->t_proc    = parent->t_proc;
		} else {
			t->t_proc    = &init_process;
		}
		if (t->t_proc) t->t_proc->refs++;
	}
	t->next       = NULL;
	/* Initial polymorphic state lock: the per-thread default.
	 * dispq_push() will transition t_lockp to the target CPU's
	 * cpu_disp_lock in a later phase; for now this is just a
	 * stable initial value so nothing reads NULL. */
	t->t_lockp    = &t->t_lock;
	t->sp         = arch_thread_init_frame((char *)stack + KSTACK_SIZE,
					       fn, arg);

	/* Defer dispatch -- the matching kthread_dispatch lives below
	 * and is what plain kthread_create calls.  Callers that need
	 * to twiddle thread state after creation but before the
	 * scheduler can pick it up (R1c2: sys_execve overrides t_proc
	 * to a fresh process before letting the thread start) can call
	 * kthread_create_no_dispatch + kthread_dispatch directly. */
	return t;
}

void kthread_dispatch(struct kthread *t)
{
	if (!t) return;
	dispq_push(t, SCHED_WAKEUP_NEW);
}

struct kthread *kthread_create_no_dispatch(const char *name,
                                           void (*fn)(void *), void *arg)
{
	return kthread_create_internal(name, fn, arg);
}

/* One that gets no list, because there is no memory, is not shown. */
void kthread_traced(void)
{
	for (unsigned i = 0; i < KSCHED_NTHREAD; i++) {
		struct kthread *t = tid_table[i];
		if (t && !t->t_ret) t->t_ret = ftrace_ret_new();
	}
}

struct kthread *kthread_create(const char *name, void (*fn)(void *), void *arg)
{
	struct kthread *t = kthread_create_internal(name, fn, arg);
	if (!t) return NULL;
	kthread_dispatch(t);
	return t;
}

/* ---- Kernel stacks -------------------------------------------------
 *
 * Several pages in one piece, which pmm cannot take back, so free ones wait
 * here for the next thread.  The marker is at the lowest address.  Below it is
 * somebody else's page: an overflow that nobody notices changes another
 * program's memory, and that one fails later and elsewhere.
 */
#define KSTACK_MARK	0x6b737461636b2121UL

static void      *kstack_list;		/* linked by the second word */
static spinlock_t kstack_lock = SPINLOCK_INIT;

void *kstack_alloc(void)
{
	unsigned long f = spin_lock_irq_save(&kstack_lock);
	uint64_t *s = kstack_list;
	if (s) kstack_list = (void *)(uintptr_t)s[1];
	spin_unlock_irq_restore(&kstack_lock, f);
	if (!s) s = pmm_alloc_run(KSTACK_SIZE / PAGE_SIZE);
	if (s) s[0] = KSTACK_MARK;
	return s;
}

static void kstack_free(void *stack)
{
	unsigned long f = spin_lock_irq_save(&kstack_lock);
	((uint64_t *)stack)[1] = (uint64_t)(uintptr_t)kstack_list;
	kstack_list = stack;
	spin_unlock_irq_restore(&kstack_lock, f);
}

static void kstack_check(const struct kthread *t)
{
	if (!t->stack_base || *(uint64_t *)t->stack_base == KSTACK_MARK) return;
	kprintf("\nthread %u (%s) used more than its kernel stack\n", t->tid, t->name);
	kpanic("kernel stack overflow");
}

/* Common scheduler step.  With SLEEPS the outgoing thread has already
 * been parked somewhere else (a wait queue, exit limbo, ...) and we
 * MUST NOT put it back on the dispatch queue.  With the others it goes
 * back there: GIVES_WAY when it wants to (cooperative yield), GOES_ON
 * when it was interrupted or changes its CPU.  The class EEVDF may let
 * that one go on; for the others the two are the same.
 *
 * extra_release (Phase 5): an optional second spinlock that the caller
 * is currently holding and wants released ONLY after context_switch's
 * save phase has committed prev->sp.  Used by kthread_sleep_on to
 * carry wq->sq_lock across the switch -- a waker that grabs sq_lock
 * before prev->sp is committed could see a thread on the queue whose
 * sp is stale, exactly the steal-mid-save race that Phase 2 closed
 * for the yield path.  The OUTGOING thread stashes the pointer in
 * c->cpu_pending_release_lock; the INCOMING thread (or
 * sched_finish_switch on first-run) releases it after the requeue
 * drain, before releasing cpu_thread_lock.  NULL means "no extra lock".
 *
 * Lock discipline: spin_lock_irq_save at entry masks IRQs for the
 * entire switch; spin_unlock releases the queue lock but KEEPS IRQs
 * masked until the end.  When the queue has nothing for this CPU, the
 * outgoing thread goes on if it may, and otherwise the idle thread of
 * this CPU runs, which sleeps in WFI.
 */
enum { SLEEPS, GOES_ON, GIVES_WAY };
/* So often a thread of the class EEVDF left its CPU with a priority of the class TS.  Only a clock
 * tick that ran beside a change of the class could do that, and class_tick keeps the two apart
 * (ADR-0035).  The next change of the class says it on the console, and make test looks for it. */
static unsigned wrong_pri;

static void switch_to_next(int requeue_current, spinlock_t *extra_release)
{
	struct cpu *c = curcpu();
	/*
	 * Phase 2 swtch() -- Solaris discipline.
	 *
	 * (1) Acquire cpu_thread_lock.  This is the OUTGOING thread's
	 *     t_lockp by the invariant set up in phase 1.  Held across
	 *     context_switch; released by the resumed thread (or
	 *     thread_trampoline for first-run threads).
	 * (2) Acquire cpu_disp_lock for the dispatch-queue scan.
	 * (3) Pop next.
	 * (4) If requeuing the outgoing thread, transition its t_lockp
	 *     cpu_thread_lock -> cpu_disp_lock atomically under both
	 *     locks held, then push onto the dispq.  Other CPUs
	 *     that see the outgoing thread on the dispq are seeing a
	 *     thread whose sp will be committed AFTER context_switch
	 *     completes.  However another CPU that pops it will read
	 *     prev->sp -- if the read happens before context_switch's
	 *     save phase commits, it sees a STALE sp.  That's
	 *     the steal-mid-save race.
	 *
	 *     The fix that actually closes the race: DEFER the dispq
	 *     push to AFTER context_switch's save phase, on the
	 *     resumed thread's side.  Until then, prev is stashed in
	 *     cpu_pending_requeue and its t_lockp stays at
	 *     cpu_thread_lock (which we still hold across the switch),
	 *     so any concurrent thread_lock(prev) blocks on us.
	 * (5) Transition next's t_lockp cpu_disp_lock ->
	 *     cpu_thread_lock atomically under both locks held.
	 * (6) Release cpu_disp_lock.  cpu_thread_lock stays held.
	 * (7) context_switch.  The save phase commits prev->sp; the
	 *     load phase brings in next.  On return we are next.
	 * (8) Drain c->cpu_pending_requeue: push prev onto the dispq
	 *     under cpu_disp_lock, transitioning its t_lockp from
	 *     cpu_thread_lock (which we still hold) to cpu_disp_lock.
	 * (9) Release cpu_thread_lock.  curthread is next; its
	 *     t_lockp == cpu_thread_lock per the invariant.
	 * (10) Drain to_reap as before.
	 *
	 * For first-run threads the path past (7) goes through
	 * thread_trampoline, which calls sched_finish_switch() to do
	 * steps (8)-(9) before unmasking IRQs.
	 */
	unsigned long flags = spin_lock_irq_save(&c->cpu_thread_lock);
	spin_lock(&MASTER->cpu_disp_lock);

	struct kthread *prev = c->cpu_thread;
	kstack_check(prev);
	struct kthread *stays = NULL;
	if (prev->t_cid == SCLASS_TS && requeue_current == GOES_ON && (c == MASTER || prev->t_in_user))
		stays = prev;
	if (eevdf_on()) {
		eevdf_look();
		wrong_pri += prev->t_cid == SCLASS_EEVDF && prev->t_pri != EEVDF_PRI;
		if (prev->t_here && requeue_current == GIVES_WAY)
			eevdf_yield(prev);
		if (prev->t_here && requeue_current == GOES_ON
		    && (c == MASTER || prev->t_in_user))
			stays = prev;
	}
	struct kthread *next = dispq_pop_locked(MASTER, c, stays);
	const int back = prev->t_back;
	prev->t_back = 0;
	if (!next)
		next = requeue_current && (c == MASTER || prev->t_in_user)
		       ? prev : c->cpu_idle;
	if (next == prev) {
		spin_unlock(&MASTER->cpu_disp_lock);
		if (extra_release)
			spin_unlock(extra_release);
		spin_unlock(&c->cpu_thread_lock);
		__asm__ volatile ("msr daif, %0" :: "r"(flags) : "memory");
		return;
	}

	/* (4) Deferred requeue of prev: stash, set KT_READY.
	 *
	 * prev->t_lockp stays at cpu_thread_lock (which we still
	 * hold).  The resumed thread will transition it to
	 * cpu_disp_lock under both locks held, then push, in step (8).
	 *
	 * The idle thread is ready for its CPU too, but in no queue.
	 *
	 * For !requeue_current (sleep / exit), prev is already linked
	 * elsewhere by the caller (wait queue, to_reap) -- nothing for
	 * swtch to do with prev. */
	if (requeue_current)
		prev->state = KT_READY;
	c->cpu_pending_requeue = requeue_current && prev != c->cpu_idle ? prev : NULL;
	/* One that was displaced before its turn was over goes to the front of its queue, with the rest of its turn
	 * (ADR-0076; priocntl(2) of System V). */
	prev->t_front = stays == prev && prev->t_cid == SCLASS_TS && !back;

	/* (4b) Stash extra_release.  For sleep this is &wq->sq_lock,
	 * which the caller is currently holding.  The resumer releases
	 * it AFTER context_switch's save phase commits prev->sp, which
	 * is what closes the wake-side variant of the steal-mid-save
	 * race -- wakers spinning on sq_lock can't proceed until then. */
	c->cpu_pending_release_lock = extra_release;

	c->cpu_runrun = 0;
	const uint64_t now = eevdf_on() ? eevdf_switch(c, prev, next, !requeue_current) : cntpct();

	/* For the record, if there is one (ADR-0032).  When prev goes back into
	 * a queue, dispq_push_locked writes that down a little later. */
	if (!requeue_current && prev != c->cpu_idle)
		disp_note(prev->state == KT_DEAD ? DISP_END : DISP_SLEEP, prev, prev->t_pri, c->cpu_id);
	if (next != c->cpu_idle)
		disp_note(DISP_RUN, next, next->t_pri, c->cpu_id);

	/* (5) next's t_lockp transition cpu_disp_lock -> cpu_thread_lock.
	 * We hold both, so concurrent thread_lock(next) sees the flip
	 * atomically.  After this, next is owned by cpu_thread_lock. */
	next->t_lockp = &c->cpu_thread_lock;
	next->state   = KT_RUNNING;
	c->cpu_thread = next;
	c->cpu_pswitch++;
	prev->t_time += now - c->cpu_since;
	c->cpu_since  = now;
	trace(SCHED_SWITCH, prev, next);

	c->cpu_idling = next == c->cpu_idle;
	/* Only the master needs a tick when there is nothing to run. */
	if (c != MASTER && (prev == c->cpu_idle || next == c->cpu_idle))
		timer_tick_enable(next != c->cpu_idle);

	/* (6) Release disp_lock; cpu_thread_lock stays held across (7). */
	spin_unlock(&MASTER->cpu_disp_lock);

	/* (6b) Phase R1c2: swap TTBR0_EL1 when crossing a process
	 * boundary.  Done BEFORE context_switch so the new process's
	 * page tables are live by the time we load its sp -- which
	 * sits on its kernel stack (mapped identically across all
	 * processes for now) but its ret target may reach into user
	 * pages.  TLBI is per-CPU; no broadcast needed.  Skipped when
	 * both threads share a process (the common pthread-style
	 * case) so we don't pay a TLB flush per context switch. */
	if (next->t_proc && prev->t_proc
	    && next->t_proc->vm != prev->t_proc->vm)
		mmu_vmap_switch(next->t_proc->vm);

	/* (6c) FP/SIMD state.  Safe before the stack swap because the
	 * kernel never uses those registers itself. */
	fpsimd_switch(prev, next);

	/* (7) The actual swap.  Save commits prev->sp before load. */
	context_switch(&prev->sp, next->sp);

	/* (8) Drain pending_requeue: push prev with t_lockp transition.
	 *
	 * We arrive here as `next`, with cpu_thread_lock held (carried
	 * across the switch).  If our predecessor stashed a thread for
	 * us to requeue, do it now.
	 *
	 * Re-read curcpu() in case we somehow migrated -- on this
	 * architecture context_switch never changes CPU, but the
	 * re-read is free insurance against future changes. */
	{
		struct cpu *c2 = curcpu();
		struct kthread *to_push = c2->cpu_pending_requeue;
		if (to_push) {
			spin_lock(&MASTER->cpu_disp_lock);
			c2->cpu_pending_requeue = NULL;
			to_push->t_lockp = &MASTER->cpu_disp_lock;
			dispq_push_locked(MASTER, to_push);
			spin_unlock(&MASTER->cpu_disp_lock);
		}
		dispq_notify();

		/* (8b) Release the optional extra_release lock that the
		 * sleeper stashed.  Order matters: release this BEFORE
		 * cpu_thread_lock so a waker spinning on sq_lock can
		 * make progress while we still own "the running thread on
		 * this CPU is stable" via cpu_thread_lock. */
		spinlock_t *extra = c2->cpu_pending_release_lock;
		c2->cpu_pending_release_lock = NULL;
		if (extra)
			spin_unlock(extra);

		/* (9) Release cpu_thread_lock.  curthread is `next`;
		 * its t_lockp == cpu_thread_lock per the invariant, and
		 * we are that thread, so releasing the lock is what hands
		 * off "the running thread on this CPU is stable" to
		 * code outside swtch. */
		spin_unlock(&c2->cpu_thread_lock);
	}

	/* (10) Drain the to-reap list.  That is kernel work: master only. */
	if (curcpu() != MASTER) {
		__asm__ volatile ("msr daif, %0" :: "r"(flags) : "memory");
		return;
	}
	unsigned long f2 = spin_lock_irq_save(&to_reap_lock);
	struct kthread *grab = to_reap;
	to_reap = NULL;
	spin_unlock_irq_restore(&to_reap_lock, f2);
	while (grab) {
		struct kthread *t = grab;
		grab = t->next;
		if (t->stack_base) {
			tid_release(t);
			kstack_free(t->stack_base);
			if (t->sig_actions) kfree(t->sig_actions);
			if (t->t_fp) kfree(t->t_fp);
			if (t->t_ret) kfree(t->t_ret);
			sve_free(t->t_sve);
			/* R5: drop the process ref this thread held.  Last
			 * ref triggers vm_map_put, which releases the exec
			 * slot back to the pool. */
			if (t->t_proc) process_put(t->t_proc);
			kfree(t);
		}
	}

	/* Restore the IRQ state from when we entered switch_to_next. */
	__asm__ volatile ("msr daif, %0" :: "r"(flags) : "memory");
}

void kthread_yield(void)
{
	switch_to_next(GIVES_WAY, NULL);
}

/* The thread does not ask for it: somebody else may be more urgent, or it
 * needs another CPU. */
static void kthread_preempt(void)
{
	switch_to_next(GOES_ON, NULL);
}

/*
 * The threads of all programs go over to another class, while they run.
 *
 * This is kernel code and so on the master, where nobody makes or ends a thread
 * meanwhile.  The lock keeps the other CPUs from the queue.  A thread that such
 * a CPU has just taken off and not yet put back (cpu_pending_requeue) has its
 * new class when it comes into the queue.  A record of the steps that is on
 * begins anew: it tells of one class only.
 */
int sched_use(const char *name)
{
	const enum sclass_id cid = !kstrcmp(name, eevdf_class.name) ? SCLASS_EEVDF : SCLASS_TS;
	if (kstrcmp(name, sclass[cid]->name))
		return -1;

	struct cpu *m = MASTER;
	struct kthread *all = NULL, **end = &all;
	unsigned long f = spin_lock_irq_save(&m->cpu_disp_lock);
	if (cid == defaultcid) {
		spin_unlock_irq_restore(&m->cpu_disp_lock, f);
		return 0;
	}
	/* Out of the queues, in the order in which they would run. */
	for (int pri = KSCHED_PRI_TS_MAX; pri >= KSCHED_PRI_TS_MIN; pri--) {
		struct kthread *t;
		while ((t = m->cpu_dispq_head[pri])) {
			m->cpu_dispq_head[pri] = t->next;
			m->cpu_nrunnable--;
			m->cpu_nmovable -= (unsigned)t->t_in_user;
			t->next = NULL;
			*end = t;
			end = &t->next;
		}
		m->cpu_dispq_tail[pri] = NULL;
		m->cpu_qactmap &= ~((uint64_t)1 << pri);
	}
	dispq_recompute_max(m);

	const unsigned wrong = wrong_pri;
	wrong_pri = 0;
	defaultcid = cid;
	for (unsigned i = 0; i < KSCHED_NTHREAD; i++) {
		struct kthread *t = tid_table[i];
		if (!t || t->t_cid == SCLASS_SYS) continue;
		t->t_cid  = cid;
		t->t_here = 0;
		sclass[cid]->cl_fork(t);
	}
	if (eevdf_on())
		eevdf_begin();
	while (all) {
		struct kthread *t = all;
		all = t->next;
		dispq_push_locked(m, t);
	}
	say_states();		/* in case ftrace is on: everybody has another place now */
	if (disp_record.on)
		disp_start();
	spin_unlock_irq_restore(&m->cpu_disp_lock, f);
	if (wrong)
		kprintf("sched: %u times a thread had a wrong priority\n", wrong);
	return 0;
}

/* A thread comes from user mode into the kernel, by a system call or a fault,
 * with IRQs masked.  When this returns, it is on the master. */
void sched_enter_kernel(void)
{
	if (curcpu() != MASTER)
		kthread_preempt();
}

/* What has to be done before a program goes on: a service routine of STREAMS, or giving way
 * to a more urgent thread.  When a service routine ran, it may have woken such a one, so look
 * again.  While the thread gives way, it may go on on any CPU. */
static __attribute__((noinline)) void before_user(void)
{
	struct kthread *cur = curthread;

	do {
		if (curcpu()->cpu_runrun) {
			curcpu()->cpu_runrun = 0;
			cur->t_in_user = 1;
			kthread_preempt();
			cur->t_in_user = 0;
		}
	} while (streams_run());
}

/* The thread goes to user mode, IRQs masked, back or for the first time.  All ways there
 * come by here: after a system call, a fault and an interrupt (trap_dispatch), a program's
 * first step (enter_userspace), and that of a child of fork (fork_trampoline).
 *
 * Before that the service routines of STREAMS run, as in System V ("before any user level
 * process are run", srv(9E); ADR-0044).  Mostly there is nothing, and that is two looks:
 * each of them costs every system call. */
void sched_leave_kernel(void)
{
	const struct cpu *c = curcpu();

	if (c->cpu_runrun || c->cpu_srvq_head)
		before_user();
}

/* An interrupt says that another thread should run. */
static void sched_preempt(void)
{
	struct cpu *c = curcpu();
	if (c->cpu_thread == c->cpu_idle || c->cpu_thread->t_in_user) {
		intr_over(c);
		kthread_preempt();
	} else
		c->cpu_runrun = 1;
}

/* Another CPU queued something for us.  The idle loop looks by itself.  The first CPU gives way to whoever needs the
 * kernel too, and the others only to a more urgent thread, if that one still waits. */
void sched_ipi(void)
{
	const struct cpu *c = curcpu();
	int gives = c == MASTER;
	if (c->cpu_thread == c->cpu_idle)
		return;
	if (!gives) {
		spin_lock(&MASTER->cpu_disp_lock);
		gives = movable_pri() > c->cpu_thread->t_pri;
		spin_unlock(&MASTER->cpu_disp_lock);
	}
	if (gives)
		sched_preempt();
}

/* What a CPU does when there is nothing to run.  IRQs stay masked between the
 * look into the queue and WFI, which wakes for a masked one as well.  A service
 * routine of STREAMS may wake a thread, so then it looks again. */
void sched_idle_loop(void)
{
	for (;;) {
		__asm__ volatile ("msr daifset, #2; dmb ish" ::: "memory");
		do
			kthread_preempt();
		while (streams_run());
		__asm__ volatile ("dsb sy; wfi; msr daifclr, #2; isb" ::: "memory");
	}
}

/*
 * sched_finish_switch -- called by thread_trampoline (switch.S) as
 * the very first act of a brand-new thread, before it executes any
 * of its fn(arg) body.
 *
 * It does the same handoff work that swtch's resumed-thread side
 * does (steps (8) and (9) of the comment in switch_to_next).  A
 * first-run thread doesn't go through that code because its saved
 * x30 points at thread_trampoline rather than back into swtch.
 *
 * IRQ discipline: arrives with DAIF.I set (initial saved DAIF in
 * arch_thread_init_frame is 0x80).  Stays masked through the
 * dispq_push and the cpu_thread_lock release; the trampoline issues
 * `daifclr, #2` AFTER this function returns.  Without I masked, a
 * timer IRQ between trampoline entry and the unlock would re-enter
 * swtch on this CPU and deadlock on the cpu_thread_lock we still
 * hold.
 */
void sched_finish_switch(void)
{
	struct cpu *c = curcpu();
	struct kthread *to_push = c->cpu_pending_requeue;
	if (to_push) {
		spin_lock(&MASTER->cpu_disp_lock);
		c->cpu_pending_requeue = NULL;
		to_push->t_lockp = &MASTER->cpu_disp_lock;
		dispq_push_locked(MASTER, to_push);
		spin_unlock(&MASTER->cpu_disp_lock);
	}
	dispq_notify();
	spinlock_t *extra = c->cpu_pending_release_lock;
	c->cpu_pending_release_lock = NULL;
	if (extra)
		spin_unlock(extra);
	spin_unlock(&c->cpu_thread_lock);
}

/* Bracket the wait-queue mutation + context switch so the timer
 * tick can't fire between marking us BLOCKED and actually leaving
 * the CPU -- otherwise we'd be on a wait queue AND on the ready
 * queue, and the next scheduling decision would run us with
 * state=BLOCKED.  IRQs are restored on the wake side by the new
 * thread's own resume path. */
static inline unsigned long irq_save_and_disable(void)
{
	unsigned long daif;
	__asm__ volatile ("mrs %0, daif" : "=r"(daif));
	__asm__ volatile ("msr daifset, #2" ::: "memory");
	return daif;
}

static inline void irq_restore(unsigned long daif)
{
	__asm__ volatile ("msr daif, %0" :: "r"(daif) : "memory");
}

void kthread_sleep_on(struct wait_queue *wq)
{
	unsigned long flags = spin_lock_irq_save(&wq->sq_lock);
	kthread_sleep_on_locked(wq, flags);
}

void kthread_sleep_on_locked(struct wait_queue *wq, unsigned long flags)
{
	/*
	 * Caller holds wq->sq_lock with IRQs masked.  We carry sq_lock
	 * across context_switch via extra_release; the INCOMING thread
	 * releases it AFTER context_switch commits our sp.  Until that
	 * point any concurrent waker spins on sq_lock and cannot observe
	 * us in a half-saved state.  See Phase 5 design notes on struct
	 * wait_queue::sq_lock.
	 */
	struct kthread *t = curthread;
	t->state      = KT_BLOCKED;
	t->waiting_on = wq;
	t->next       = wq->head;
	wq->head      = t;
	switch_to_next(0, &wq->sq_lock);
	/* Reached here after someone called kthread_wake_*; the new
	 * DAIF that context_switch restored is whatever this thread
	 * had at the moment it slept (masked) -- so restore the
	 * pre-sleep state explicitly to put us back at the caller's
	 * IRQ-mask level. */
	curthread->waiting_on = NULL;
	irq_restore(flags);
}

/* ---- Whom the interrupts wake (ADR-0049) ---------------------------------
 *
 * For each kind of interrupt the last threads that its handler woke, the newest first, for /proc/intr.
 * Only the first CPU wakes threads, and with interrupts masked, so this needs no lock. */
static struct intr_woke intr_woke[INTR_KINDS][INTR_WOKE];
_Static_assert(sizeof(((struct intr_woke *)0)->name) == sizeof(((struct kthread *)0)->comm), "the same name");

static void intr_has_woken(const struct cpu *c, const struct kthread *t)
{
	struct intr_woke *w = intr_woke[c->cpu_intr_kind];
	unsigned i = 0;

	while (i < INTR_WOKE - 1 && w[i].tid != t->tid)
		i++;
	for (; i; i--)				/* the newest first */
		w[i] = w[i - 1];
	w[0].tid = t->tid;
	w[0].since = c->cpu_intr_since;
	kmemcpy(w[0].name, t->comm, sizeof w[0].name);
}

/* t has slept and is ready now.  Inline, because nearly always that is two looks. */
static inline void woken(const struct kthread *t)
{
	const struct cpu *c = curcpu();

	if (c->cpu_intr_since) intr_has_woken(c, t);
}

void intr_get_woke(enum intr_kind kind, struct intr_woke to[INTR_WOKE])
{
	unsigned long flags = irq_save_and_disable();
	kmemcpy(to, intr_woke[kind], sizeof intr_woke[kind]);
	irq_restore(flags);
}

void kthread_wake_all(struct wait_queue *wq)
{
	unsigned long flags = spin_lock_irq_save(&wq->sq_lock);
	struct kthread *t = wq->head;
	wq->head = NULL;
	/* Mark them READY under sq_lock so a racing thread_lock(t) that
	 * sees t->t_lockp transitioned to dispq_lock by dispq_push sees
	 * KT_READY rather than stale KT_BLOCKED.  Also call cl_wakeup
	 * to let the class promote priority back to its slpret entry
	 * (TS: snap to KSCHED_PRI_TS_DEFAULT) BEFORE dispq_push reads
	 * t->t_pri to pick the queue. */
	for (struct kthread *p = t; p; p = p->next) {
		p->waiting_on = NULL;
		p->state      = KT_READY;
		sclass[p->t_cid]->cl_wakeup(p);
		woken(p);
	}
	spin_unlock_irq_restore(&wq->sq_lock, flags);
	while (t) {
		struct kthread *n = t->next;
		t->next = NULL;
		dispq_push(t, SCHED_WAKEUP);
		t = n;
	}
}

void kthread_wake_one(struct wait_queue *wq)
{
	unsigned long flags = spin_lock_irq_save(&wq->sq_lock);
	struct kthread *t = wq->head;
	if (t) {
		wq->head      = t->next;
		t->next       = NULL;
		t->waiting_on = NULL;
		t->state      = KT_READY;
		sclass[t->t_cid]->cl_wakeup(t);
		woken(t);
	}
	spin_unlock_irq_restore(&wq->sq_lock, flags);
	if (t)
		dispq_push(t, SCHED_WAKEUP);
}

/* Take t off the queue that it sleeps in, and make it ready.  The queue's lock is held.  The caller
 * puts t into the run queue when he has let go of the lock.  System V has the name. */
static void unsleep(struct kthread *t)
{
	struct kthread **at = &t->waiting_on->head;

	while (*at && *at != t) at = &(*at)->next;
	if (*at) *at = t->next;
	t->next       = NULL;
	t->waiting_on = NULL;
	t->state      = KT_READY;
	sclass[t->t_cid]->cl_wakeup(t);
	woken(t);
}

/* The same, wherever t sleeps, with interrupts masked.  0: it does not sleep. */
static int unsleep_anywhere(struct kthread *t)
{
	struct wait_queue *wq = t->state == KT_BLOCKED ? t->waiting_on : NULL;

	if (!wq) return 0;
	spin_lock(&wq->sq_lock);
	const int slept = t->state == KT_BLOCKED && t->waiting_on == wq;
	if (slept) unsleep(t);
	spin_unlock(&wq->sq_lock);
	return slept;
}

/* ---- A sleep with an end (ADR-0044) --------------------------------------
 *
 * The threads whose sleep has an end, the earliest first.  The clock tick looks at the first one.
 * Only the first CPU uses the list, with interrupts masked. */
static struct kthread *timed;

void kthread_timeout(int64_t until)
{
	struct kthread *me = curthread, **at = &timed;
	unsigned long flags = irq_save_and_disable();

	while (*at && (*at)->t_until <= until) at = &(*at)->t_later;
	me->t_until = until;
	me->t_later = *at;
	*at = me;
	irq_restore(flags);
}

int kthread_untimeout(void)
{
	struct kthread *me = curthread, **at = &timed;
	unsigned long flags = irq_save_and_disable();
	const int over = !me->t_until;

	while (*at && *at != me) at = &(*at)->t_later;
	if (*at) *at = me->t_later;
	me->t_until = 0;
	irq_restore(flags);
	return over;
}

/* The end of t's sleep has come.  When somebody has woken it a moment ago, it is awake already. */
static void time_over(struct kthread *t)
{
	timed      = t->t_later;
	t->t_until = 0;
	if (unsleep_anywhere(t)) dispq_push(t, SCHED_WAKEUP);
}

struct kthread *kthread_find(unsigned tid)
{
	/* The place holds another number, or a thread that has ended: not found.  Looked
	 * at under the lock, which the reaper takes before it frees the thread. */
	unsigned long f = spin_lock_irq_save(&tid_lock);
	struct kthread *t = tid_table[tid % KSCHED_NTHREAD];
	if (t && (t->tid != tid || t->state == KT_DEAD)) t = NULL;
	spin_unlock_irq_restore(&tid_lock, f);
	return t;
}

struct kthread *kthread_next(long after)
{
	struct kthread *best = NULL;
	unsigned long f = spin_lock_irq_save(&tid_lock);
	for (unsigned i = 0; i < KSCHED_NTHREAD; i++) {
		struct kthread *t = tid_table[i];
		if (t && (long)t->tid > after && (!best || t->tid < best->tid))
			best = t;
	}
	spin_unlock_irq_restore(&tid_lock, f);
	return best;
}

const char *kthread_state_name(const struct kthread *t)
{
	if (t->t_stopsig && t->state != KT_DEAD) return "STOP";
	switch (t->state) {
	case KT_READY:   return "READY";
	case KT_RUNNING: return "RUN";
	case KT_BLOCKED: return "SLEEP";
	case KT_DEAD:    return "DEAD";
	}
	return "?";
}

int kthread_signal(struct kthread *t, unsigned sig)
{
	if (!t || sig == 0 || sig >= NSIG) return -1;
	/* The kernel's own threads sleep where programs stop, but fg cannot reach them. */
	if ((SIGBIT(sig) & SIG_STOP_MASK) && t->t_cid == SCLASS_SYS) return 0;
	unsigned long flags = irq_save_and_disable();

	/*
	 * Set sig_pending under the target's PER-THREAD sigwait_wq.sq_lock.
	 * This interlocks with sys_sigsuspend_impl, which holds the same
	 * sq_lock around its (pending & ~mask) check.  Phase 6: closes
	 * the sigsuspend lost-wakeup window where a signal arriving
	 * between check and sleep would otherwise be ignored.
	 *
	 * For non-sigsuspend targets (the common case), this is a
	 * single uncontended acquire -- sigwait_wq is per-thread, so
	 * different signalers targeting different threads don't
	 * collide, and a thread not in sigsuspend has nobody else
	 * touching its sigwait_wq.sq_lock.
	 */
	spin_lock(&t->sigwait_wq.sq_lock);

	/* What stops a thread and what makes it go on cancel each other, as in
	 * 4.2BSD: a pending signal of the other kind goes.  SIGCONT ends the stop
	 * whatever the program has said about it, and it stays pending only for a
	 * handler, so that a call that sleeps sleeps on. */
	int goes_on = 0;
	if (SIGBIT(sig) & SIG_STOP_MASK) {
		t->sig_pending &= ~SIGBIT(SIGCONT);
		if (t->t_stopsig) sig = 0;	/* it has stopped already */
	} else if (sig == SIGCONT) {
		t->sig_pending &= ~SIG_STOP_MASK;
		goes_on = t->t_stopsig != 0;
		if (goes_on) {
			t->t_stopsig = 0;
			t->t_news    = T_CONTINUED;
		}
		if (!t->sig_actions || t->sig_actions[SIGCONT].sa_handler <= SIG_IGN)
			sig = 0;
	}
	if (!sig && !goes_on) {
		spin_unlock(&t->sigwait_wq.sq_lock);
		irq_restore(flags);
		return 0;
	}
	if (sig) t->sig_pending |= SIGBIT(sig);

	/* If t is asleep on its OWN sigwait_wq (i.e. it's in
	 * sys_sigsuspend), surgically remove it here while we still
	 * hold sigwait_wq.sq_lock -- avoids dropping and re-acquiring.
	 * The signaler that wakes a sigsuspended thread does the
	 * normal wake + push afterwards. */
	int slept = t->state == KT_BLOCKED && t->waiting_on == &t->sigwait_wq;
	if (slept) unsleep(t);
	spin_unlock(&t->sigwait_wq.sq_lock);

	/*
	 * If t was BLOCKED on some OTHER wait queue (stream_read,
	 * sys_wait, ...), take it off THAT queue, under its own lock.
	 */
	if (!slept) slept = unsleep_anywhere(t);

	irq_restore(flags);
	if (slept)
		dispq_push(t, SCHED_WAKEUP);
	if (goes_on)
		kthread_wake_all(&thread_exit_wq);	/* waitpid tells it */
	return 0;
}

/* Has a thread of t's program, in the same group, said what happens with sig? */
static int program_speaks(const struct kthread *t, unsigned sig)
{
	for (unsigned i = 0; i < KSCHED_NTHREAD; i++) {
		const struct kthread *o = tid_table[i];
		if (o && o->state != KT_DEAD && o->t_proc == t->t_proc
		    && o->t_pgrp == t->t_pgrp && signal_spoken(o, sig)) return 1;
	}
	return 0;
}

int kthread_signal_pgrp(unsigned pgrp, unsigned sig)
{
	if (pgrp == 0) return 0;	/* "no group" -- nothing to signal */
	int n = 0;
	for (unsigned i = 0; i < KSCHED_NTHREAD; i++) {
		struct kthread *t = tid_table[i];
		if (!t) continue;
		if (t->state == KT_DEAD) continue;
		if (t->t_pgrp != pgrp) continue;
		n++;
		/* All the threads of a stopped program have to go on, whoever
		 * has a handler for it. */
		if (sig && sig != SIGCONT && !signal_spoken(t, sig)
		    && program_speaks(t, sig)) continue;
		if (sig) (void)kthread_signal(t, sig);
	}
	return n;
}

void kthread_set_pgrp(struct kthread *t, unsigned pgrp)
{
	if (t->t_proc && t->t_proc != &init_process)
		for (unsigned i = 0; i < KSCHED_NTHREAD; i++) {
			struct kthread *o = tid_table[i];
			if (o && o->t_proc == t->t_proc) o->t_pgrp = pgrp;
		}
	t->t_pgrp = pgrp;
}

/* Where stopped threads sleep.  Nobody wakes the queue: kthread_signal takes a thread out
 * of it, and the thread looks whether its stop is over. */
static struct wait_queue stopped_wq;

void kthread_stop(unsigned sig)
{
	struct kthread *me = curthread;

	unsigned long flags = spin_lock_irq_save(&thread_exit_wq.sq_lock);
	me->t_stopsig = (uint8_t)sig;
	me->t_news    = T_STOPPED;
	spin_unlock_irq_restore(&thread_exit_wq.sq_lock, flags);
	kthread_wake_all(&thread_exit_wq);	/* whoever waits for it may want to know */

	for (;;) {
		flags = spin_lock_irq_save(&stopped_wq.sq_lock);
		if (!me->t_stopsig || (me->sig_pending & SIGBIT(SIGKILL))) break;
		kthread_sleep_on_locked(&stopped_wq, flags);
	}
	me->t_stopsig = 0;
	spin_unlock_irq_restore(&stopped_wq.sq_lock, flags);
}

/* The clock on this CPU, for the thread that runs.  Meanwhile the class cannot change on another
 * CPU, and with it the priority (sched_use).  Solaris's ts_tick holds the thread's lock too. */
static int class_tick(struct kthread *t)
{
	spin_lock(&MASTER->cpu_disp_lock);
	const int gone = sclass[t->t_cid]->cl_tick(t);
	spin_unlock(&MASTER->cpu_disp_lock);
	return gone;
}

void sched_tick(void)
{
	/* So many ticks are over since the clock's last interrupt on this CPU: 1, and more when this one is
	 * late.  It counts for all of them (ADR-0071).  What is left over belongs to the next one. */
	struct cpu *c = curcpu();
	c->cpu_ticks   = (unsigned)((cntpct() - c->cpu_ticked) / tick_len);
	c->cpu_ticked += c->cpu_ticks * tick_len;
	if (c != MASTER) {
		/* A program: give its place up when its time is used. */
		if (class_tick(curthread)) {
			intr_over(c);
			kthread_preempt();
		}
		return;
	}
	/* The load average, before anything below wakes a thread that only
	 * looks whether there is work. */
	static unsigned load_ticks;
	if ((load_ticks += c->cpu_ticks) >= LOADAV_TICKS) {
		load_ticks = 0;
		loadav();
	}
	/* Each tick: drain any deferred STREAMS work, then consult the
	 * scheduling class.  Phase 8: honour the cl_tick preempt
	 * signal.  cl_tick returns 1 for TS threads whose quantum just
	 * expired (priority was demoted); we also yield if the dispq
	 * has a peer at >= curthread's priority so same-priority
	 * round-robin still works (a TS thread sharing pri with a peer,
	 * or a SYS thread whose pri-60 peer just became runnable, gets
	 * rotated even though cl_tick returns 0).
	 *
	 * A CPU-bound SYS thread with no peers at its priority
	 * therefore runs uninterrupted until it voluntarily blocks --
	 * which is what SYS class is for. */
	streams_run();
	/* TCP tick: bump a counter the tcp_retransmit_main kthread
	 * polls for RTO expiry.  Cheap (one addition); the
	 * actual retransmit work runs in thread context. */
	extern void tcp_tick(unsigned over);
	tcp_tick(c->cpu_ticks);
	kmem_tick(c->cpu_ticks);
	/* Wake every polling thread parked on the tick wait queue.
	 * tcp_rtx + uart_rx use this so they're not yielding hot at
	 * SYS priority (pri 60) and starving TS-class user threads. */
	if (sched_tick_wq.head)
		kthread_wake_all(&sched_tick_wq);
	/* And everybody whose sleep has an end that has come. */
	while (timed && timed->t_until <= clock_up())
		time_over(timed);
	/* Before the look at the queue below: a thread that ts_update has
	 * lifted may be the reason to switch.  A second by the clock, and not
	 * 100 interrupts, because those may come late (ADR-0069). */
	static int64_t ts_last;
	if (clock_up() - ts_last >= NSEC) {
		ts_last = clock_up();
		ts_update();
	}
	struct kthread *cur = curthread;
	if (!cur)
		return;
	int preempt = class_tick(cur);
	if (!preempt)
		disp_tick(cur);
	/* Peers of the class EEVDF do not take turns: cl_tick has compared them. */
	const int pri = curcpu()->cpu_maxrunpri;
	if (pri == cur->t_pri && cur->t_cid == SCLASS_TS)
		cur->t_back = 1;	/* here they take turns with each tick */
	if (preempt || pri > cur->t_pri || (pri == cur->t_pri && cur->t_cid != SCLASS_EEVDF))
		sched_preempt();
}

/*
 * Another CPU, in two halves.  sched_cpu_prepare runs on the master, before the
 * CPU is switched on, and makes its idle thread, which stands for what the CPU
 * does until it takes a first thread.  The stack is not in stack_base, because
 * nobody reaps an idle thread.  sched_cpu_start runs on the CPU itself.
 */
int sched_cpu_prepare(unsigned cpu_id)
{
	struct cpu *c = &cpus[cpu_id];
	struct kthread *idle = kmalloc(sizeof(*idle));
	if (!idle) return -1;
	kmemset(idle, 0, sizeof(*idle));

	if (tid_assign(idle) < 0) {
		kfree(idle);
		return -1;
	}

	idle->name       = "idle";
	idle->state      = KT_RUNNING;
	idle->t_pri      = KSCHED_PRI_IDLE;	/* never enqueued; marker */
	idle->t_cid      = SCLASS_SYS;
	idle->t_proc     = &init_process;
	idle->t_lockp    = &c->cpu_thread_lock;

	c->cpu_id     = cpu_id;
	c->cpu_thread = idle;
	c->cpu_idle   = idle;
	c->cpu_idling = 1;
	return 0;
}

void sched_cpu_start(unsigned cpu_id)
{
	set_curcpu(&cpus[cpu_id]);
	fpsimd_init_this_cpu();
	timer_init_this_cpu();
	timer_tick_enable(0);
	__asm__ volatile ("dmb ish" ::: "memory");
	cpus[cpu_id].cpu_start = cpus[cpu_id].cpu_since = cpus[cpu_id].cpu_ticked = cntpct();
	cpus[cpu_id].cpu_online = 1;
}

/* ---- zombies: what a thread ended with ----------------------------------- */

/* Keep what thread `tid` ended with; see the zombies above. */
static void zombie_store(unsigned tid, int status, unsigned sig)
{
	unsigned long fl = spin_lock_irq_save(&tid_lock);
	struct zombie *z = NULL, *oldest = &zombies[0];
	for (unsigned i = 0; i < KSCHED_NZOMB && !z; i++) {
		if (!zombies[i].z_tid) z = &zombies[i];
		else if (zombies[i].z_seq < oldest->z_seq) oldest = &zombies[i];
	}
	if (!z) z = oldest;	/* all are in use */
	z->z_tid    = tid;
	z->z_status = status;
	z->z_sig    = sig;
	z->z_seq    = ++zombie_seq;
	spin_unlock_irq_restore(&tid_lock, fl);
}

int kthread_exit_status(unsigned tid, int *status, unsigned *sig)
{
	int rc = -1;
	unsigned long fl = spin_lock_irq_save(&tid_lock);
	for (unsigned i = 0; tid && i < KSCHED_NZOMB; i++) {
		if (zombies[i].z_tid != tid) continue;
		*status = zombies[i].z_status;
		*sig    = zombies[i].z_sig;
		zombies[i].z_tid = 0;
		rc = 0;
		break;
	}
	spin_unlock_irq_restore(&tid_lock, fl);
	return rc;
}

void kthread_exit(int status)
{
	struct kthread *me = curthread;
	/* Store exit status before going KT_DEAD so sys_wait can read
	 * it even after the kthread is reaped. */
	me->t_exit_status = status;
	zombie_store(me->tid, status, me->t_endsig);
	/* Release every file the dying thread still holds.  pipe ends
	 * inherited from the parent get their refcount dropped here so
	 * the pipe goes away naturally when both ends are closed. */
	vfs_drain_fds(me);

	/*
	 * Lock acquisition order:
	 *   to_reap_lock          -- carried across the switch so a
	 *                            remote drain can't pmm_free our
	 *                            stack mid-save (phase 5b).
	 *   thread_exit_wq.sq_lock -- set state=KT_DEAD AND wake any
	 *                            sys_wait() waiters under the same
	 *                            lock the waiter takes for its
	 *                            check-then-sleep window.  Without
	 *                            this, a waiter could read
	 *                            state=KT_RUNNING, decide to sleep,
	 *                            then sleep AFTER our wake (which
	 *                            saw an empty wq) -- a classic
	 *                            lost-wakeup hang.  sys_wait_impl
	 *                            and kthread_sleep_on_locked are
	 *                            the matched pair.
	 */
	unsigned long flags = irq_save_and_disable();
	spin_lock(&to_reap_lock);
	spin_lock(&thread_exit_wq.sq_lock);

	me->state = KT_DEAD;
	me->next  = to_reap;
	to_reap   = me;

	/* Inline wake_all so we can do it under the sq_lock we already
	 * hold (re-acquiring would deadlock on this non-recursive lock).
	 * Set state=KT_READY and unlink under sq_lock; dispq_push happens
	 * AFTER we release sq_lock, since dispq_push acquires disp_lock
	 * and we want the lock order to stay sq_lock -> disp_lock with
	 * no inversion via the resumer drain path. */
	struct kthread *t = thread_exit_wq.head;
	thread_exit_wq.head = NULL;
	for (struct kthread *p = t; p; p = p->next) {
		p->waiting_on = NULL;
		p->state      = KT_READY;
	}
	spin_unlock(&thread_exit_wq.sq_lock);

	while (t) {
		struct kthread *n = t->next;
		t->next = NULL;
		dispq_push(t, SCHED_WAKEUP);
		t = n;
	}

	switch_to_next(0, &to_reap_lock);
	/* unreachable: switch_to_next with requeue=0 never returns
	 * once cur is no longer in the ready queue and never woken. */
	(void)flags;
	for (;;)
		__asm__ volatile ("wfe");
}
