/*
 * include/kappara/proc/signal.h -- BSD/DEC-style signals with BSD's numbers
 *
 * Numbers 1 to 15 come from Research Unix and are the same in every
 * Unix.  The five of job control and SIGWINCH came with BSD, and have
 * the numbers that they have there (ADR-0030); System V Release 4 has
 * others for them, 20 and 23 to 27.
 *
 * Delivery model (DEC/BSD reliable signals)
 * -----------------------------------------
 * Each thread carries:
 *
 *   sig_pending    bitmap of signals set but not yet delivered
 *   sig_mask       bitmap of signals temporarily blocked
 *   sig_action[]   per-signal disposition: SIG_DFL / SIG_IGN / handler
 *
 * sys_kill(tid, sig) just sets the bit in the target's sig_pending
 * and wakes the thread if it's parked on a wait queue.  Delivery
 * happens on the return-to-user path (check_signals from
 * trap_dispatch, after a system call, a fault or an interrupt) where issig() scans pending&~mask,
 * picks the lowest bit, and either takes the default action
 * (terminate / ignore) or rewrites the trap frame to vector into a
 * user-space handler -- the same mechanism 4BSD's sendsig() used on
 * the VAX, just with an AArch64 trap frame instead of a VAX PSL+PC
 * sigcontext.
 *
 * A fatal signal without a handler makes the thread call sys_exit when it
 * returns to user mode.  A handler set with sigaction runs in user mode:
 * sendsig prepares its stack, and sigreturn goes back to where the program
 * was interrupted.
 *
 * Job control (ADR-0030)
 * ----------------------
 * SIGSTOP, SIGTSTP, SIGTTIN and SIGTTOU stop a thread, SIGCONT makes it go
 * on.  A thread stops on its way back to user mode, or inside a system call
 * that sleeps until something comes from outside (kthread_sleep_sig).  There
 * it goes on sleeping after SIGCONT, and the program never hears of the stop.
 */

#ifndef KAPPARA_SIGNAL_H
#define KAPPARA_SIGNAL_H

#include <stdint.h>

struct trap_frame;	/* fwd; defined in trap.h */

/* Gaps are intentional: SIGEMT (7), SIGBUS (10), SIGCHLD (20),
 * SIGUSR1/2 (30/31), etc. -- we just leave the slots reserved for
 * whenever they're needed. */
#define SIGHUP		1
#define SIGINT		2
#define SIGQUIT		3
#define SIGILL		4
#define SIGTRAP		5
#define SIGABRT		6
#define SIGFPE		8
#define SIGKILL		9
#define SIGSEGV		11
#define SIGPIPE		13
#define SIGALRM		14
#define SIGTERM		15
#define SIGSTOP		17	/* stop; cannot be caught, ignored or blocked */
#define SIGTSTP		18	/* stop, from the keyboard: Ctrl-Z */
#define SIGCONT		19	/* go on */
#define SIGTTIN		21	/* stop: the background wants to read the terminal */
#define SIGTTOU		22	/* stop: the background wants to change its settings */
#define SIGWINCH	28	/* the window has another size; ignored by default */

#define NSIG		32	/* one past the largest signal number */

/* Bit position of signal N in a uint32_t bitmap.  Signals are 1-based;
 * bit (N-1) carries the pending/mask flag for SIGN. */
#define SIGBIT(n)	(1u << ((n) - 1))

/* The mask of signals whose default action is "terminate".  Everything
 * else either coredumps (we don't have cores yet) or is ignored.  Note
 * that SIGKILL is in this set AND cannot be masked or caught -- the
 * delivery path enforces both. */
#define SIG_FATAL_MASK	(SIGBIT(SIGHUP)  | SIGBIT(SIGINT)  | \
			 SIGBIT(SIGQUIT) | SIGBIT(SIGKILL) | \
			 SIGBIT(SIGPIPE) | SIGBIT(SIGTERM) | \
			 SIGBIT(SIGSEGV) | SIGBIT(SIGABRT))

/* The signals whose default action is to stop the thread. */
#define SIG_STOP_MASK	(SIGBIT(SIGSTOP) | SIGBIT(SIGTSTP) | \
			 SIGBIT(SIGTTIN) | SIGBIT(SIGTTOU))

/* No program can catch, ignore or block these. */
#define SIG_CANTMASK	(SIGBIT(SIGKILL) | SIGBIT(SIGSTOP))

/* Magic sa_handler values, kept in the same encoding as the user's
 * `void (*)(int)` so the dispatch can compare directly.  A 0 / 1
 * pointer is never a valid user code address (user VA starts at
 * 0x10000000), so these are unambiguous. */
#define SIG_DFL		0UL
#define SIG_IGN		1UL

/* `how` values for sigprocmask. */
#define SIG_BLOCK	0
#define SIG_UNBLOCK	1
#define SIG_SETMASK	2

/* sa_flags bits.  Only one defined so far; reserved space for the
 * common POSIX flags (SA_NODEFER, SA_SIGINFO, SA_RESTART) when we
 * want them. */
#define SA_RESETHAND	0x04	/* reset to SIG_DFL after first delivery */

/*
 * Kernel-side per-signal disposition.  Same layout as the user-visible
 * `struct sigaction` -- 16 bytes, naturally aligned -- so we can copy
 * the user buffer in with one memcpy.
 */
struct sigaction_k {
	uint64_t  sa_handler;	/* user VA; SIG_DFL or SIG_IGN allowed */
	uint32_t  sa_mask;	/* signals blocked across handler call */
	uint32_t  sa_flags;	/* SA_RESETHAND, or 0 */
};

/* sys_kill(tid, sig).  Returns 0 on success or -1 if tid not found
 * or sig out of range.  sig==0 is the POSIX "just probe whether the
 * tid exists" form; for symmetry we accept it but it never wakes.
 * A negative number, less than -1, means the process group with that
 * number: a job of the shell. */
int sys_kill_impl(int tid, int sig);

/* sys_sigaction(sig, act, oldact): install a per-thread disposition.
 * SIGKILL and SIGSTOP are rejected (cannot be caught or ignored). */
long sys_sigaction_impl(int sig,
			const struct sigaction_k *uact,
			struct sigaction_k *uoldact);

/* sys_sigreturn: restore the saved trap frame at the top of the user
 * stack and unwind the signal mask.  Called from the trampoline that
 * sendsig() built into the signal frame; not exposed to user code as
 * a callable wrapper.  Implemented inside trap.c's dispatch path
 * because it needs to mutate tf in place. */
long sys_sigreturn_impl(struct trap_frame *tf);

/* sys_sigprocmask: change the calling thread's signal-block mask
 * according to `how` (SIG_BLOCK | SIG_UNBLOCK | SIG_SETMASK).  Both
 * pointer args may be NULL.  SIGKILL and SIGSTOP are silently filtered
 * out of any incoming mask -- they cannot be blocked. */
long sys_sigprocmask_impl(int how, const uint32_t *uset, uint32_t *uoldset);

/* sys_sigsuspend: atomically replace the calling thread's mask with
 * `mask`, sleep until a deliverable signal lands, then restore the
 * previous mask just before returning -1.  The standard atomic-wait
 * primitive that race-free signal handling needs. */
long sys_sigsuspend_impl(uint32_t mask);

/* sys_wait: block until tid has exited (or return immediately if the
 * tid is already gone).  Returns its exit status, -1 if tid
 * is malformed or the wait was interrupted by a fatal signal.  Lives
 * in uts/os/proc/signal.c next to the other thread-state syscalls. */
long sys_wait_impl(int tid);

/* sys_waitpid: the same, and it tells more (ADR-0030; SYS_waitpid in abi/syscall.h). */
long sys_waitpid_impl(int tid, int *ustatus, int options);

/* SVR4 session / pgrp + controlling-tty foreground group.  See
 * sys_setpgid_impl and friends in uts/os/proc/signal.c for the bodies. */
long sys_setpgid_impl(int pid, int pgid);
long sys_getpgrp_impl(void);
long sys_setsid_impl(void);
long sys_tcsetpgrp_impl(int fd, int pgid);
long sys_tcgetpgrp_impl(int fd);

/* Trap-return signal delivery point.  Called from the SVC handler
 * after the syscall's impl returns and before ERET.  Walks the
 * deliverable bits in pending&~mask, picks the lowest, and either:
 *
 *   - takes the default action (terminate for SIG_FATAL_MASK signals,
 *     stop for SIG_STOP_MASK, drop everything else),
 *   - drops on SIG_IGN,
 *   - calls sendsig() to rewrite tf so ERET vectors into the user
 *     handler with a sigframe pushed onto the user stack.
 *
 * SIGKILL is delivered unconditionally and always takes the default
 * action -- it cannot be masked or caught. */
void check_signals(struct trap_frame *tf);

/* Would check_signals deliver one to t?  Any CPU may ask. */
struct kthread;
int  signal_waits(const struct kthread *t);

/* Has t got one for which a system call that waits must return -1?  That is one that ends
 * programs, or one with a handler, which has to run now. */
int  signal_interrupts(const struct kthread *t);

/* Does t ignore or block sig?  Then it is no use to send it.  (System V Release 4: cantsend.) */
int  signal_unheard(const struct kthread *t, unsigned sig);

/* Has t said itself what happens with sig: a handler, or SIG_IGN? */
int  signal_spoken(const struct kthread *t, unsigned sig);

/* Stop the running thread here and now if a signal has come that stops it. */
void signal_stop_here(void);

/* kthread_sleep_on_locked for a program's thread that waits for something from outside the
 * kernel: a key, a packet, the end of a program.  When a signal has come that stops it, it
 * stops here, and the caller looks again at what it waits for.  A sleep that ends by itself
 * soon, as for the disk, keeps kthread_sleep_on. */
struct wait_queue;
void kthread_sleep_sig(struct wait_queue *wq, unsigned long flags);

/* The same until the next clock interrupt. */
void kthread_sleep_sig_tick(void);

/* As cv_timedwait_sig(9F): sleep until somebody wakes wq (1), a signal comes for which a system
 * call ends (0), or clock_up says `until` (-1), that is, at the next clock tick then.  Below 0
 * the sleep has no end.  After a 1 the caller looks again at what it waits for. */
int  kthread_sleep_sig_until(struct wait_queue *wq, unsigned long flags, int64_t until);

#endif
