/*
 * include/kappara/proc/sched.h -- kernel thread + scheduler API
 *
 * kappara's threading model:
 *
 *   * All CPUs share one queue for each of the 64 priorities; the highest
 *     one that has a thread runs first, equals take turns.
 *   * One kernel stack of KSTACK_SIZE per thread (kstack_alloc).
 *   * Cooperative kthread_yield() + preemptive sched_tick() (called
 *     from the timer IRQ handler) both end up doing the same thing.
 *
 * cur is the globally-visible "currently running thread" pointer.
 * For now it's used only by kthread_exit() to identify what just
 * died, but anything that needs current-thread state (a future
 * sleep queue, kalarm, errno-equivalent) will reach for it.
 */
#ifndef KAPPARA_SCHED_H
#define KAPPARA_SCHED_H

#include "kappara/arch/intr.h"
#include <stdint.h>

#include "kappara/core/spinlock.h"

struct process;	/* fwd; defined in kappara/proc/process.h */

enum kt_state {
	KT_READY = 0,
	KT_RUNNING,
	KT_BLOCKED,
	KT_DEAD,	/* kthread_exit called; awaiting reap by another
			 * thread (we can't free the stack we're standing
			 * on -- the next switch_to_next picks the body
			 * off the to-reap list once we're safely off it). */
};

/* Per-thread fd table size.  Stays in lockstep with FD_MAX in vfs.c;
 * kept here to avoid pulling all of vfs.h into sched.h. */
#define KT_FD_MAX	16

/*
 * SVR4 priority space.  Solaris uses 0..169 carved up by scheduling
 * class: TS gets 0..59, IA 0..59, FSS 0..59, SYS 60..99, RT 100..159.
 * We collapse that to 0..63 (one uint64_t for the active-priority
 * bitmap) for now -- phase 4's class layer will partition this range:
 *
 *   pri 0..49  -- TS-class user threads (default 30)
 *   pri 50..62 -- SYS-class kernel threads (default 60)
 *   pri 63     -- reserved for future RT
 *
 * Higher pri = picked first.  Idle threads live below this range
 * (KSCHED_PRI_IDLE = -1) and are never enqueued -- they're the
 * fallback when every priority is empty.
 */
#define KSCHED_NPRI		64
#define KSCHED_PRI_TS_MIN	0
#define KSCHED_PRI_TS_MAX	49
#define KSCHED_PRI_TS_DEFAULT	30
#define KSCHED_PRI_SYS_MIN	50
#define KSCHED_PRI_SYS_MAX	62
#define KSCHED_PRI_SYS_DEFAULT	60
#define KSCHED_PRI_IDLE		(-1)

/*
 * SVR4 scheduling classes.  Each class has an sclass_ops vector
 * (cl_tick, cl_wakeup) hooked by sched_tick + the wake path.  There
 * are three:
 *
 *   SCLASS_SYS -- kernel threads (uart_rx, klogd, idle, /proc/ps
 *                 readers spawned from kshell).  Fixed priority
 *                 KSCHED_PRI_SYS_DEFAULT, no quantum tracking;
 *                 sched_tick returns "no preempt" so they keep
 *                 running until they voluntarily yield/block.
 *
 *   SCLASS_TS  -- user-space threads.  TS-flavoured aging: each
 *                 thread carries `t_quantum_left` ticks; cl_tick
 *                 decrements it and, when it hits zero, demotes
 *                 the priority via the inlined `ts_dptbl` and
 *                 returns "preempt" so swtch picks a peer.  On
 *                 wakeup the priority is reset to the entry the
 *                 dptbl says (`ts_slpret`) -- I/O bound threads
 *                 ride at high priority, CPU-bound drift downward.
 *                 A thread that has waited a second in the queue
 *                 below that priority gets it back as well
 *                 (`ts_maxwait`, `ts_lwait`; ADR-0025).
 *
 *   SCLASS_EEVDF -- user-space threads as well.  Each has an account
 *                 of the CPU time it got, and all get the same
 *                 (ADR-0034): uts/os/proc/eevdf.c.
 *
 * The threads of all programs are in one class at a time, in TS or in
 * EEVDF.  That is defaultcid, the name that Solaris has for it, and
 * sched_use changes it while they run.  sys_execve gives it to the
 * new thread; everything else stays SCLASS_SYS.
 */
enum sclass_id {
	SCLASS_SYS   = 0,
	SCLASS_TS    = 1,
	SCLASS_EEVDF = 2,
};

struct kthread;
struct sclass_ops {
	const char *name;
	/* Called the moment a thread transitions to runnable from
	 * blocked (kthread_wake_*, kthread_signal surgical-removal).
	 * The implementation typically resets t_pri to a higher value
	 * (TS: ts_slpret) so a recently-blocked thread is responsive
	 * when its I/O completes. */
	void (*cl_wakeup)(struct kthread *t);
	/* Called from sched_tick on curthread.  Returns 1 if the
	 * thread should be preempted (its quantum expired); the
	 * caller (sched_tick) then yields.  The master's
	 * cpu_disp_lock is held. */
	int  (*cl_tick)(struct kthread *t);
	/* Called from kthread_create to set initial t_pri,
	 * t_quantum_left etc. for this class. */
	void (*cl_fork)(struct kthread *t);
};

extern const struct sclass_ops *sclass[3];
extern enum sclass_id defaultcid;

/* All programs go over to the class of this name, "TS" or "EEVDF", at once.  -1: no such class. */
int sched_use(const char *name);

/* Switch a thread (typically curthread) into a new class.  Used by
 * sys_execve to transition kernel-created threads to defaultcid just
 * before they enter EL0.  No lock; the thread either owns itself (caller
 * is curthread) or is brand-new (caller is the creator). */
void kthread_setclass(struct kthread *t, enum sclass_id cid);

struct file;		/* fwd; defined in vfs.h */
struct kthread;		/* fwd; defined just below struct wait_queue */

/*
 * Wait queue.  Defined HERE -- before struct kthread -- because
 * kthread embeds a per-thread sigwait_wq inline (phase 6 sigsuspend
 * interlock).  The longer comment on the role of sq_lock lives at
 * the public declarations near kthread_sleep_on() further down.
 */
struct wait_queue {
	struct kthread *head;
	spinlock_t      sq_lock;
};

#define WAIT_QUEUE_INIT		{ .head = NULL, .sq_lock = SPINLOCK_INIT }

/* Forward decl: per-signal disposition, defined in signal.h.
 * We don't pull signal.h in here -- it'd be a circular include
 * (signal.h needs struct trap_frame -> trap.h, kthread is too
 * far up the chain to start dragging that). */
struct sigaction_k;

/*
 * A system call, an interrupt on top of it, and in the interrupt a packet that
 * comes in and one that goes out: that needs about 8 KB.  Solaris has 20 to 24.
 */
#define KSTACK_SIZE	(16 * 1024UL)

struct kthread {
	void          *sp;		/* saved kernel SP for context switch */
	void          *stack_base;	/* lowest address of the kernel stack */
	/* Display name for diagnostics (`/proc/ps`, kprintf).  Always
	 * points into the embedded `comm` field below -- kthread_create
	 * copies the caller's string in, so the source can be a stack
	 * buffer (e.g. sys_execve's resolved basename) without worry. */
	const char    *name;
	char           comm[32];
	/*
	 * Solaris-style polymorphic thread-state lock.
	 *
	 * t_lockp points at whichever spinlock currently owns this
	 * thread's mutable state (sp, state, waiting_on, next, queue
	 * linkage).  It is updated as the thread transitions between
	 * dispatch / sleep / per-CPU ownership:
	 *
	 *   newly created          -> &kthread.t_lock (per-thread default)
	 *   KT_RUNNING on a CPU    -> &cpu.cpu_thread_lock
	 *   KT_READY on a dispq    -> &cpu.cpu_disp_lock
	 *   KT_BLOCKED on a wait q -> &wait_queue.wq_lock  (phase 5)
	 *   KT_DEAD on to_reap     -> &to_reap_lock
	 *
	 * Future code mutates t state ONLY after acquiring *t_lockp,
	 * with retries when t_lockp changes mid-acquire (see
	 * thread_lock() in include/kappara/core/thread_lock.h, added in
	 * phase 1).  This is what closes the steal-mid-save race that
	 * the "/proc/ps text in a recycled stack page's saved-register
	 * slots" panic exposed.
	 *
	 * Phase 1 (this commit): the fields exist and are initialised
	 * but nothing reads t_lockp yet.  Phase 2 will wire swtch().
	 */
	spinlock_t    *t_lockp;
	spinlock_t     t_lock;
	unsigned       tid;
	/* Phase R1: the process this thread belongs to.  Every kthread
	 * starts out pointing at init_process; sys_execve (R1c2) will
	 * allocate fresh processes with their own vm_map.  Used by
	 * switch_to_next to decide whether to swap TTBR0_EL1. */
	struct process *t_proc;
	/* SVR4 session and process group.  Both are tid values: a
	 * thread that calls setsid() makes its tid the session and
	 * pgrp id; setpgid(pid=0, pgid=0) makes its tid the pgrp id
	 * (joining itself as the new pgrp leader); other threads
	 * inherit at kthread_create time from the caller.  0 means
	 * "no session / no pgrp" -- the initial state of the boot
	 * main_thread before user-init has been spawned; signals to
	 * pgrp 0 are no-ops. */
	unsigned       t_session;
	unsigned       t_pgrp;
	enum kt_state  state;
	/*
	 * Dispatch priority.  Higher value = picked first.  Set at
	 * kthread_create from the thread's scheduling class default
	 * (cl_fork).  Idle threads carry KSCHED_PRI_IDLE (-1) --
	 * they're never enqueued, so the value is just a marker.
	 *
	 * SCLASS_TS adjusts t_pri at runtime (cl_tick demotes on
	 * quantum expiry, cl_wakeup re-promotes after a sleep).
	 * SCLASS_SYS leaves it alone.
	 */
	int            t_pri;
	/*
	 * Scheduling class.  Defaults to SCLASS_SYS at kthread_create;
	 * sys_execve flips user-thread creates to defaultcid.
	 */
	enum sclass_id t_cid;
	/* 1 while a timer or another interrupt has stopped the thread in user
	 * mode.  Only then may it go on on any CPU. */
	int            t_in_user;
	/* Where it goes when it has to leave its CPU and could go on (ADR-0076).  t_back: its turn is over, so it goes
	 * to the end of its queue (Solaris: TSBACKQ).  Without that it goes to the front, and t_front says so until
	 * it is there. */
	uint8_t        t_back, t_front;
	int            t_syscall_from_user;	/* see uaccess.h */
	/* Where to go on when a copy from or to the program faults, else 0. */
	uintptr_t      t_lofault;
	/* TS-class quantum bookkeeping.  cl_tick decrements
	 * t_quantum_left each tick; when it reaches 0 the priority is
	 * demoted and the quantum is reloaded from the dptbl.  Unused
	 * by SCLASS_SYS. */
	short          t_quantum_left;
	/* How often ts_update has found the thread in the queue since it last
	 * woke up or had used up its quantum (SVR4: ts_dispwait). */
	short          t_dispwait;
	/* CPU time before the current turn, in ticks of cntpct_el0; see kthread_cpu_ms. */
	uint64_t       t_time;
	/* The class EEVDF (uts/os/proc/eevdf.c), also in ticks of cntpct_el0 and under
	 * cpu_disp_lock.  t_got, t_from and t_till are on one scale for all threads. */
	int            t_here;		/* it runs or waits for a CPU, so its account counts */
	int64_t        t_got;		/* the account: how much time it got */
	int64_t        t_from, t_till;	/* its request: from when on, and the deadline */
	int64_t        t_owed;		/* what it was owed when it went to sleep */
	int64_t        t_need;		/* how long it goes on before it sleeps */
	int64_t        t_ran;		/* how long it has since it woke up */
	struct kthread *next;
	/* Pending-signal bitmap.  sys_kill sets bits, check_signals
	 * (from trap_dispatch's SVC return) consumes them.  See
	 * include/kappara/proc/signal.h for the layout and SIGBIT(). */
	uint32_t       sig_pending;
	/* Currently-blocked signals.  pending & ~mask is what
	 * check_signals will actually deliver.  SIGKILL bypasses
	 * this mask -- enforced inside check_signals. */
	uint32_t       sig_mask;
	/* sigsuspend(2)'s "atomically restore on return" support.
	 * sigsuspend stashes the pre-call mask here and leaves
	 * sig_mask = the temporary mask while waiting.  sendsig
	 * uses sig_saved_mask (instead of sig_mask) when populating
	 * the sigframe so sigreturn unwinds to the right value;
	 * check_signals restores it directly if no handler ran.
	 * sig_mask_save_pending is the flag/guard. */
	uint32_t       sig_saved_mask;
	int            sig_mask_save_pending;
	/* Per-signal dispositions.  Indexed by signal number 1..NSIG-1
	 * (entry [0] is unused).  The array is allocated on its own,
	 * when a thread first needs it.
	 * sizeof(sigaction_k) is 16, NSIG is 32 -> 512 bytes. */
	struct sigaction_k *sig_actions;	/* allocated on first sigaction call */
	/* User FP/SIMD registers, or NULL if this thread has never used
	 * them (ADR-0002).  Stale while the thread is running: the live
	 * values are in the CPU.  Freed by the reaper. */
	struct fpsimd_state *t_fp;
	struct sve_state *t_sve;	/* the same for SVE */
	struct ftrace_ret *t_ret;	/* where its functions return to, while function_graph is on */
	/* The wait queue this thread is parked on, or NULL.  Lets
	 * sys_kill surgically extract a sleeping thread from its
	 * queue so it wakes and observes the signal. */
	struct wait_queue *waiting_on;
	/* A sleep with an end (kthread_timeout): when it is over on clock_up, 0
	 * when there is none, and whose end comes next. */
	int64_t        t_until;
	struct kthread *t_later;
	/* Per-thread interlock wait queue used by sigsuspend.  Its
	 * sq_lock is taken by kthread_signal when it ORs `sig` into
	 * sig_pending, so a sigsuspend that's evaluating
	 * `pending & ~mask` under the same sq_lock either sees the
	 * just-set bit (no sleep) or sleeps and is then surgically
	 * removed by the same signaler (no lost wakeup).  Idle until
	 * the first sigsuspend on this thread; BSS zero (sq_lock=0,
	 * head=NULL) is a valid initial state for both fields. */
	struct wait_queue  sigwait_wq;
	/* Exit status set by kthread_exit(status); read by sys_wait. */
	int            t_exit_status;
	/* Job control (ADR-0030).  t_stopsig: the signal that has stopped this
	 * thread, 0 when it is not stopped; `ps` shows STOP.  t_news: what
	 * waitpid has not told yet, that it stopped or that it goes on.
	 * t_endsig: the signal that ended it, 0 when it ended by itself. */
	uint8_t        t_stopsig;
	enum { T_NO_NEWS, T_STOPPED, T_CONTINUED } t_news;
	uint8_t        t_endsig;
	/* The place of this thread's stack among the 32 of its program:
	 * 1 to 31, taken by sys_spawn and free again when the thread
	 * ends (ADR-0021; stack_used in struct vm_map).  0: it has none
	 * to give back, as the first thread of a program, a shell and a
	 * thread of the kernel. */
	unsigned       t_ustack;
	/* Per-thread open files.  Each entry is either NULL or a
	 * struct file * whose f_refs counts how many fd slots (across
	 * all threads) still point at it.  See uts/os/fs/vfs.c. */
	struct file   *fdt[KT_FD_MAX];
	/* One bit for each of them: a program that this thread starts does
	 * not get it (FD_CLOEXEC, ADR-0037).  An empty place has no bit. */
	uint16_t       fd_cloexec;
};

/*
 * SVR4-style per-CPU dispatcher state -- one struct cpu per core.
 *
 * Solaris terminology: this is the kernel's `cpu_t`.  Each CPU has
 * its own idle thread.  The dispatch queue and the STREAMS service
 * queue are used on the first CPU only ("Several CPUs" in
 * uts/os/proc/sched.c).  The `cpu_thread` field is the per-CPU "currently running" -- what we
 * used to call `cur` and still expose as `curthread`.
 *
 * Lookup is via TPIDR_EL1: each core writes the address of its
 * own `struct cpu` there at bring-up time, then `curcpu()` is one
 * MRS instruction.  `curthread` is sugar for `curcpu()->cpu_thread`.
 *
 * The cpu_disp_lock guards cpu_dispq + the queue links of every
 * thread that's currently on it (kthread.next).
 */
#define KSCHED_NCPU	4	/* the most that are used */

struct queue;	/* fwd; STREAMS queue_t -- see kappara/io/streams.h */

struct cpu {
	unsigned         cpu_id;
	struct kthread  *cpu_thread;	/* currently running on this CPU   */
	struct kthread  *cpu_idle;	/* this CPU's idle thread          */
	spinlock_t       cpu_disp_lock;
	/*
	 * cpu_thread_lock owns the t_lockp of whichever kthread is
	 * currently KT_RUNNING on this CPU.  In phase 2 swtch() will
	 * hold it across context_switch -- the OUTGOING thread's
	 * dispatcher acquires it (it equals outgoing->t_lockp at
	 * entry); the INCOMING thread's continuation releases it
	 * (it equals incoming->t_lockp after the transfer inside
	 * swtch).  That's the structural close for the
	 * steal-mid-save race.  In phase 1 the lock exists and is
	 * initialised but nothing uses it yet.
	 */
	spinlock_t       cpu_thread_lock;
	/*
	 * Pending requeue stash for swtch's deferred dispq push.
	 * The OUTGOING thread sets this BEFORE context_switch; the
	 * INCOMING thread (or thread_trampoline) reads it AFTER
	 * context_switch and pushes the stashed thread onto the
	 * dispq with its t_lockp transitioned to cpu_disp_lock.
	 * Deferring the push to the after-switch side is what closes
	 * the steal-mid-save race -- a CPU that takes the stashed
	 * thread reads a sp that has been committed by
	 * context_switch's save phase.
	 */
	struct kthread  *cpu_pending_requeue;
	/*
	 * Optional second lock the resumer releases after
	 * context_switch.  When the OUTGOING thread held a lock across
	 * the switch in addition to cpu_thread_lock (specifically:
	 * sleepers hold wq->sq_lock to keep wakers from observing the
	 * outgoing thread's stale sp during the save phase), it
	 * stashes the pointer here so the INCOMING continuation
	 * releases it.  NULL means "no extra lock" (the yield case).
	 */
	spinlock_t      *cpu_pending_release_lock;
	/*
	 * SVR4 disp_t -- multi-priority dispatch.  One FIFO per
	 * priority level (0..KSCHED_NPRI-1).  cpu_qactmap has bit `p`
	 * set iff cpu_dispq_head[p] is non-empty; the dispatcher picks
	 * by `__builtin_clzll(cpu_qactmap)` (or rather flsl-style:
	 * 63 - clzll = highest bit set = highest priority with work).
	 *
	 * cpu_maxrunpri is a cache of the same value.  Set to KSCHED_PRI_IDLE (-1) when nothing is runnable.
	 *
	 * cpu_nrunnable is the total thread count across all priorities,
	 * read unlocked by dispq_notify and /proc/cpuload.
	 */
	struct kthread  *cpu_dispq_head[KSCHED_NPRI];
	struct kthread  *cpu_dispq_tail[KSCHED_NPRI];
	uint64_t         cpu_qactmap;
	int              cpu_maxrunpri;
	volatile unsigned cpu_nrunnable;
	volatile unsigned cpu_nmovable;	/* those with t_in_user */
	volatile int     cpu_idling;	/* runs its idle thread */
	uint64_t         cpu_start;	/* cntpct_el0 when it came into use */
	volatile uint64_t cpu_since;	/* cntpct_el0 when cpu_thread got its turn */
	uint64_t         cpu_ticked;	/* cntpct_el0 up to which sched_tick has counted */
	unsigned         cpu_ticks;	/* and what it counted last: 1, more when the clock was late */
	int64_t          cpu_took;	/* what the clock of the class EEVDF said then */
	volatile int     cpu_runrun;	/* switch before going to user mode */
	volatile int     cpu_online;	/* takes part in scheduling */
	/* Counted since the start, for /proc/cpuload.  BSD counts the same
	 * for vmstat (v_swtch, v_syscall and v_intr in struct vmmeter), System V
	 * the first two for sar (struct sysinfo), and Solaris all three for
	 * each CPU by itself (cpu_sysinfo), as here: a CPU counts its own with
	 * interrupts masked, so there is no lock, and a reader adds them up. */
	volatile unsigned long cpu_pswitch;	/* switches to another thread */
	volatile unsigned long cpu_syscall;	/* system calls */
	/* Interrupts, by kind (intr.h), and how long their handlers took, in ticks of cntpct_el0, as
	 * Solaris counts them for intrstat.  That time is not the thread's that was interrupted: it is a
	 * part of its own, as in iostat of BSD. */
	volatile unsigned long cpu_intr[INTR_KINDS];
	volatile uint64_t cpu_intr_time[INTR_KINDS];
	uint64_t         cpu_intr_since;	/* when the handler began that works now, or 0; */
	uint8_t          cpu_intr_kind;	/* whose it is, */
	uint16_t         cpu_intr_step;	/* and its step in the scheduler's record, or 0 */
	volatile uint8_t cpu_caller;	/* while a record is on: 1 + the CPU that calls this one; 0: not known */
	/* How long it was in user mode, in ticks of cntpct_el0; the rest of its
	 * busy time is the kernel's.  The clock of Research Unix and System V
	 * looks 100 times a second which of the two it interrupts.  Here, as in
	 * Solaris (cpu_acct in struct cpu), each way in and out counts exactly:
	 * a CPU that goes idle switches its clock off, and with many short
	 * pieces of work it hardly ever comes. */
	volatile uint64_t cpu_user;
	volatile uint64_t cpu_user_since;	/* since when it is there now, or 0 */
	/* STREAMS service-procedure runqueue, drained by streams_run
	 * before a program goes on.  qenable on this CPU pushes here;
	 * the per-CPU drain is what gives us "natural" SVR4 streams
	 * scheduling on SMP. */
	struct queue    *cpu_srvq_head;
	struct queue    *cpu_srvq_tail;
	spinlock_t       cpu_srvq_lock;
};

/* By number.  The first one, the master, runs the kernel, and all threads that are ready wait in its
 * queues: "Several CPUs" at the top of uts/os/proc/sched.c. */
extern struct cpu cpus[KSCHED_NCPU];
#define MASTER	(&cpus[0])

#ifdef __aarch64__
static inline struct cpu *curcpu(void)
{
	struct cpu *c;
	__asm__ volatile ("mrs %0, tpidr_el1" : "=r"(c));
	return c;
}
static inline void set_curcpu(struct cpu *c)
{
	__asm__ volatile ("msr tpidr_el1, %0" :: "r"(c) : "memory");
}
#define curthread		(curcpu()->cpu_thread)
#define set_curthread(t)	do { curcpu()->cpu_thread = (t); } while (0)
#else
/* ARMv7 fallback: pretend there's one CPU, keep cur in a global. */
extern struct cpu  *_only_cpu;
static inline struct cpu *curcpu(void) { return _only_cpu; }
#define curthread		(curcpu()->cpu_thread)
#define set_curthread(t)	do { curcpu()->cpu_thread = (t); } while (0)
#endif

void            sched_init(void);

/* Several CPUs: see the top of uts/os/proc/sched.c. */
int             sched_cpu_prepare(unsigned cpu_id);
void            sched_cpu_start(unsigned cpu_id);
void            sched_enter_kernel(void);
void            sched_leave_kernel(void);

#ifdef __aarch64__
/* The clock that all CPUs share. */
static inline uint64_t cntpct(void)
{
	uint64_t t;
	__asm__ volatile ("mrs %0, cntpct_el0" : "=r"(t));
	return t;
}

/* This CPU leaves user mode, and goes there.  IRQs are masked, up to the eret.  A child of fork
 * comes there by fork_trampoline (switch.S), where nobody says so: it was there all of its turn. */
static inline void sched_user_ends(void)
{
	struct cpu *c = curcpu();
	c->cpu_user      += cntpct() - (c->cpu_user_since ? c->cpu_user_since : c->cpu_since);
	c->cpu_user_since = 0;
}
static inline void sched_user_begins(void)
{
	curcpu()->cpu_user_since = cntpct();
}
#endif

void            sched_ipi(void);
void           *kstack_alloc(void);
void            sched_idle_loop(void) __attribute__((noreturn));

/* Diagnostic snapshot of a single CPU's dispatcher state -- consumed
 * by /proc/cpuload.  Cheap to fill (single-word reads, no locks).
 * Stale-by-an-instant by design: this is observation, not control. */
struct sched_cpu_info {
	unsigned     cpu_id;
	unsigned     dispq_len;
	int          idle;		/* 1 if this CPU is in its idle thread */
	const char  *cur_name;		/* the thread it runs; on the CPU that
					 * asks, the one that is next there    */
	unsigned long busy_ms;		/* how long it was not idle            */
	unsigned long kernel_ms;	/* and of that, not in user mode       */
};

unsigned        sched_ncpu(void);
void            sched_get_cpu_info(unsigned i, struct sched_cpu_info *out);

/*
 * The scheduler's steps, for /proc/dispq (ADR-0032).  A record begins with who runs and who waits at
 * that moment.  Then comes every step, until the record is full or somebody looks at it.  Solaris has
 * these steps as probes of DTrace's provider sched.
 *
 * On the first CPU a thread goes into system calls and comes out of them without a step.  There the
 * clock looks, and when that has changed, it writes DISP_RUN once more for the thread that is there.
 */
enum disp_what {
	DISP_QUEUE,		/* a thread goes to the end of the queue of its priority */
	DISP_RUN,		/* a CPU takes it; who was there has a step of its own */
	DISP_SLEEP,		/* it leaves its CPU and waits for something, or is stopped */
	DISP_END,		/* it has ended */
	DISP_INTR,		/* the CPU of this thread takes an interrupt */
	DISP_FRONT,		/* as DISP_QUEUE, but to the front: it was displaced before its turn was over */
};
enum disp_mode {		/* where the thread is at that step */
	DISP_USER,		/* a program's thread, in user mode */
	DISP_CALL,		/* a program's thread in the kernel, mostly by a system call */
	DISP_KERNEL,		/* a thread of the kernel */
	DISP_NEW,		/* it has just been made and has never run; only with DISP_QUEUE */
};
struct disp_step {
	uint32_t ds_when;	/* microseconds since the record began */
	uint32_t ds_tid  : 15;	/* 1 to 29999 */
	uint32_t ds_pri  : 6;
	uint32_t ds_what : 3;	/* enum disp_what */
	uint32_t ds_mode : 2;	/* enum disp_mode */
	uint32_t ds_cpu  : 3;	/* with DISP_QUEUE: 1 + the kind of the interrupt that put it there, or 0;
				 * with DISP_FRONT: 0 */
	uint32_t ds_used : 3;	/* ticks of its turn that a thread of the class TS has used.  With DISP_INTR:
				 * 1 + the CPU that called this one, or 0 */
	/* The class EEVDF, in units of 10 us: what the thread is owed, how far away its deadline is,
	 * and what the average got since the record began.
	 * With DISP_INTR: so many threads came into a queue because of it, whether the CPU went to another
	 * thread because of it, and how long its handler took, in units of 0.1 us. */
	int16_t  ds_owed, ds_due;
	int32_t  ds_share;
};
#define DISP_STEPS	2048	/* 32 KB: more than a second of threads that compute */

/* All three give the first step and say how many there are.  Those of disp_begin and disp_now are who
 * runs and who waits at this moment.  disp_now, for /proc/runq, writes nothing down for later. */
unsigned disp_end(const struct disp_step **first, uint32_t *us,	/* us: how long ago it began, */
		  unsigned *threads);		/* and how many threads there were then */
unsigned disp_begin(const struct disp_step **first);
unsigned disp_now(const struct disp_step **first);

/* What all CPUs together have counted since the start, and the load average.
 * Also for /proc/cpuload, and read in the same way. */
struct sched_counts {
	unsigned long pswitch;		/* switches from one thread to another */
	unsigned long syscall;		/* system calls */
	unsigned long intr[INTR_KINDS][KSCHED_NCPU];	/* interrupts */
	unsigned long intr_us[INTR_KINDS];	/* and how long their handlers took on all CPUs */
	unsigned long loadavg[3];	/* of 1, 5 and 15 minutes, times 100 */
};
void            sched_get_counts(struct sched_counts *out);

struct kthread *kthread_create(const char *name, void (*fn)(void *), void *arg);

/* Two-step variants: create a thread WITHOUT pushing it on the dispatch
 * queue (so the caller can mutate t_proc / t_pri / etc. atomically
 * before the scheduler ever sees it), then dispatch separately.  R1c2
 * sys_execve_impl uses this to install a fresh process on the new
 * thread before it can run with the wrong TTBR0. */
struct kthread *kthread_create_no_dispatch(const char *name,
                                           void (*fn)(void *), void *arg);
void            kthread_dispatch         (struct kthread *t);
/* function_graph begins (uts/os/core/ftrace.c): every thread gets its list for it, t_ret. */
void            kthread_traced(void);
/* For the lines of ftrace about the scheduler (ADR-0074).  sched_says: where it has this thread now; the caller holds
 * the cpu_disp_lock of the first CPU.  sched_states: calls begin(1), and then there is a line, SCHED_STATE, for each
 * thread, and nobody has changed its place between the two. */
struct ftrace_step;
struct ftrace_of;
void            sched_says(const struct kthread *t, struct ftrace_step *say, struct ftrace_of *of);
void            sched_states(void (*begin)(int));
void            kthread_yield(void);
void            kthread_exit(int status) __attribute__((noreturn));

/* Take out what thread `tid` ended with: 0, and the value in *status and the signal that
 * ended it, or 0, in *sig.  -1 when nothing is kept under that number: no such thread ended,
 * or somebody has asked already, or 256 threads ended after it that nobody asked about (the
 * zombies in uts/os/proc/sched.c). */
int             kthread_exit_status(unsigned tid, int *status, unsigned *sig);
void            sched_tick(void);

/* Make `child` inherit `parent`'s open files: each non-NULL slot is
 * copied over and the file's refcount is bumped so closing in one
 * thread doesn't pull the rug out from under the other.  Used by
 * sys_spawn so a worker thread sees the fds its parent set up
 * (pipes, console, ...). */
void            kthread_inherit_fds(struct kthread *child,
				    const struct kthread *parent);

/* ---- Wait queues -----------------------------------------------------
 *
 * A wait_queue is a singly linked list of threads parked on some
 * condition (data on a stream-head read queue, timer expiry, ...).
 * kthread_sleep_on flips the caller from RUNNING to BLOCKED, threads
 * it onto wq, and yields without re-queuing -- so the scheduler skips
 * over the thread entirely until something wakes it.
 *
 * kthread_wake_all / _one pulls waiters off wq, marks them READY, and
 * pushes them back onto the run queue.  The freshly-woken thread
 * resumes inside sleep_on and loops to re-check its condition (think
 * "while empty, sleep" rather than "if empty, sleep") so spurious or
 * coalesced wakeups don't matter.
 *
 * SMP discipline (Solaris sleepq).  sq_lock guards the queue body
 * (wq->head + the linkage of every thread currently on it) AND, more
 * importantly, is held by the sleeper across context_switch's save
 * phase.  The mechanism: kthread_sleep_on acquires sq_lock, links
 * self onto wq->head, then passes &sq_lock to switch_to_next as
 * extra_release.  switch_to_next stashes it in cpu_pending_release_lock;
 * the INCOMING thread releases sq_lock AFTER context_switch returns.
 * A waker therefore cannot acquire sq_lock until the sleeper's sp has
 * been committed -- which closes the wake-side variant of the
 * steal-mid-save race that Phase 2 closed for the yield path.
 */
/* struct wait_queue + WAIT_QUEUE_INIT are defined up near struct
 * kthread (kthread embeds a sigwait_wq inline -- phase 6 -- so the
 * type has to be complete before kthread's declaration). */

void            kthread_sleep_on (struct wait_queue *wq);

/*
 * Atomic check-and-sleep variant.  Caller MUST already hold wq->sq_lock
 * (taken via spin_lock_irq_save, returning flags it captured) and pass
 * the captured flags in.  This routine links the caller onto wq and
 * yields without re-queuing -- the sq_lock release happens AFTER
 * context_switch commits sp (via extra_release), same as the regular
 * sleep path.  On return, sq_lock is NOT held and DAIF has been
 * restored to `flags`.
 *
 * The point: callers with a "while (!condition) sleep" pattern (sys_wait,
 * sys_sigsuspend, stream_read) can take sq_lock, evaluate `condition`
 * under it, and -- if they need to sleep -- hand off to this routine.
 * A waker on another CPU that sets the condition under sq_lock will
 * either:
 *   (a) get sq_lock first, set the condition, release.  The caller's
 *       subsequent acquire sees the new condition, no sleep.
 *   (b) spin on sq_lock until the caller has slept (release happens
 *       after ctx_switch save).  Then sets condition and wakes.
 * Either way, no lost wakeup.
 */
void            kthread_sleep_on_locked(struct wait_queue *wq,
					unsigned long flags);
void            kthread_wake_all (struct wait_queue *wq);
void            kthread_wake_one (struct wait_queue *wq);

/* A sleep with an end (ADR-0044).  Before it, kthread_timeout(until) says when the running
 * thread wakes up in any case: at the first clock tick when clock_up says `until` or more.
 * After it, kthread_untimeout takes that back.  1: the time was over.  kthread_sleep_sig_until
 * in signal.h does both. */
void            kthread_timeout(int64_t until);
int             kthread_untimeout(void);

/* Broadcast wait queue woken by every kthread_exit -- sys_wait sleeps
 * on it and re-checks the target tid on wake. */
extern struct wait_queue thread_exit_wq;

/* Broadcast wait queue woken on every sched_tick (100 Hz).  Kernel
 * polling threads (tcp_rtx, uart_rx) sleep on it instead of tight
 * kthread_yield loops -- yielding at SYS priority starves TS-class
 * user threads because dispq_pop always returns to the higher-priority
 * peer.  See commit log for the canonical telnet-shell starvation bug. */
extern struct wait_queue sched_tick_wq;

/* Return the kthread with the given tid, or NULL if no live thread
 * owns that id.  One step: the table has a place for each number
 * modulo its size.  sys_kill and sys_wait use this. */
struct kthread *kthread_find(unsigned tid);

/* The thread with the lowest number above `after`, DEAD ones included, or NULL after the
 * last.  /proc/ps walks the table with it, from -1, and so lists by rising number. */
struct kthread *kthread_next(long after);
/* CPU time that t has used, in milliseconds.  For an idle thread: how long there was
 * nothing to do. */
unsigned long   kthread_cpu_ms(const struct kthread *t);

/* The name of the thread's state, as `ps` shows it. */
const char     *kthread_state_name(const struct kthread *t);

/* Set `sig` pending on `t`, and if `t` is parked on a wait queue
 * surgically remove it and put it on the ready queue so it wakes
 * and observes the signal.  Returns 0 on success or -1 if sig is
 * out of range. */
int             kthread_signal(struct kthread *t, unsigned sig);

/* The signal to a whole process group: to every thread of it.  Only when one thread of a
 * program has said what happens with this signal (sigaction), the threads of that program
 * that have said nothing are left out: in Unix that word counts for the program.
 * No-op when pgrp == 0.  Returns the number of threads signaled. */
int             kthread_signal_pgrp(unsigned pgrp, unsigned sig);

/* Put t's program with all its threads into the process group pgrp.  A thread of the first
 * program, which is a shell or belongs to the kernel, goes alone. */
void            kthread_set_pgrp(struct kthread *t, unsigned pgrp);

/* Stop the running thread, because of `sig`, until SIGCONT or SIGKILL comes (System V
 * Release 4: stop()).  signal.c calls it, where a thread may stop. */
void            kthread_stop(unsigned sig);

/*
 * Arch-specific hook implemented in arch/<arch>/thread.c.  Lays
 * down the synthetic saved-register frame at stack_top so that
 * the first context_switch into the new thread pops fn/arg into
 * the callee-saved registers and "returns" into thread_trampoline.
 * Returns the SP value the thread should resume at.
 */
void *arch_thread_init_frame(void *stack_top, void (*fn)(void *), void *arg);

#endif
