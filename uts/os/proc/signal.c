/*
 * uts/os/proc/signal.c -- DEC/BSD-style reliable signal delivery
 *
 * Bottom layer (sys_kill + pending bitmap + check_signals at trap
 * return): unchanged in shape since the first signal commit.  This
 * file now adds the top layer: per-thread `struct sigaction_k`,
 * sendsig() to push a signal context onto the user stack and
 * redirect ERET into a user handler, and sigreturn to unwind that
 * frame back into the saved trap state.
 *
 * Disposition ladder for the lowest deliverable signal:
 *
 *   SIGKILL          -> always exit, never blockable, never catchable.
 *   SIGSTOP          -> always stop, the same.
 *   sa_handler==SIG_DFL  ->  fatal? exit.  one that stops? stop.  else drop.
 *   sa_handler==SIG_IGN  ->  drop, clear pending bit.
 *   any other handler    ->  sendsig() builds a sigframe on the user
 *                            stack, rewrites tf so ERET vectors into
 *                            the handler with x0=signo and x30 pointing
 *                            at a kernel-emitted trampoline that issues
 *                            SYS_sigreturn.
 *
 * The trampoline lives inside the sigframe itself.  The user binary's
 * 2 MB region is mapped RWX (see uts/aarch64/mmu.c) so executing
 * stack-resident instructions is legal here -- not portable, but for
 * a learning OS without a vDSO it keeps the design self-contained.
 * One DC CVAU + IC IVAU + DSB + ISB per frame keeps real hardware
 * (QEMU TCG doesn't care) coherent across the I-side.
 */

#include "kappara/core/clock.h"
#include "kappara/core/printk.h"
#include "kappara/proc/sched.h"
#include "kappara/proc/signal.h"
#include "kappara/arch/fpsimd.h"
#include "kappara/arch/trap.h"
#include "kappara/core/uaccess.h"
#include "kappara/proc/user.h"	/* sys_exit_impl */
#include "kappara/core/kmem.h"
#include "kappara/abi/syscall.h"	/* WNOHANG and the others */

/* What waitpid answers beside a number and 0.  libc makes errno out of it. */
#define ECHILD	10	/* there is no such program */

/* SPSR bits a user may set through a signal frame: the N Z C V flags.
 * Everything else -- exception level, interrupt masks -- is privilege. */
#define SPSR_USER_MASK	0xf0000000UL

extern void *kmalloc(size_t size);
extern void  kmemset(void *dst, int v, size_t n);

/*
 * The on-stack signal frame.  Layout is deliberately fixed so that
 * sigreturn's restore step is a single copy_from_user.  Everything
 * sendsig writes here, sigreturn reads back.
 *
 * When has_fp is set, a struct fpsimd_state follows immediately after.
 * A thread that has never used FP gets the short frame.
 */
struct sigframe {
	uint32_t trampoline[2];	/* MOVZ x8,#SYS_sigreturn ; SVC #0 */
	uint32_t signo;		/* handler's first arg, also for debug */
	uint32_t saved_mask;	/* sig_mask before the handler call    */
	uint64_t saved_x[31];	/* x0..x30 from the interrupted state  */
	uint64_t saved_sp_el0;
	uint64_t saved_elr;
	uint64_t saved_spsr;
	uint64_t has_fp;
	uint64_t pad;		/* keeps the FP state 16-byte aligned  */
};

/* The signals to deliver to t now.  SIGKILL and SIGSTOP bypass the mask
 * entirely, everything else obeys it. */
static uint32_t deliverable_signals(const struct kthread *t)
{
	return t->sig_pending & (~t->sig_mask | SIG_CANTMASK);
}

/* The signal that has to stop t now, or 0. */
static unsigned stops_now(const struct kthread *t)
{
	const uint32_t these = deliverable_signals(t) & SIG_STOP_MASK;
	for (unsigned sig = SIGSTOP; these >> (sig - 1); sig++)
		if ((these & SIGBIT(sig)) && !signal_spoken(t, sig)) return sig;
	return 0;
}

int sys_kill_impl(int tid, int sig)
{
	if (sig < 0 || sig >= NSIG) return -1;
	if (tid < -1)	/* a process group; -1 would be everybody */
		return kthread_signal_pgrp((unsigned)-tid, (unsigned)sig) ? 0 : -1;
	if (tid <= 0) return -1;
	/* No such thread: the caller hears -1, and that is all.  A program may ask
	 * for a number just to learn whether its thread is still there. */
	struct kthread *t = kthread_find((unsigned)tid);
	if (!t) return -1;
	/* sig == 0 is the POSIX "tid alive?" probe -- we found the
	 * thread, return 0 without doing anything else. */
	if (sig == 0) return 0;
	return kthread_signal(t, (unsigned)sig);
}

long sys_sigaction_impl(int sig,
			const struct sigaction_k *uact,
			struct sigaction_k *uoldact)
{
	struct kthread *t = curthread;
	if (!t) return -1;
	if (sig <= 0 || sig >= NSIG) return -1;
	if (SIGBIT(sig) & SIG_CANTMASK) return -1;	/* uncatchable */

	/* Lazy-allocate the dispositions table on first use.  A thread
	 * that never installs a handler pays nothing in slab. */
	if (!t->sig_actions) {
		struct sigaction_k *tbl = kmalloc(sizeof(*tbl) * NSIG);
		if (!tbl) return -1;
		kmemset(tbl, 0, sizeof(*tbl) * NSIG);
		t->sig_actions = tbl;
	}

	struct sigaction_k old = t->sig_actions[sig];

	if (uact) {
		struct sigaction_k new;
		if (copy_from_user(&new, uact, sizeof(new)) < 0) return -1;
		t->sig_actions[sig] = new;
	}
	if (uoldact) {
		if (copy_to_user(uoldact, &old, sizeof(old)) < 0) return -1;
	}
	return 0;
}

/*
 * Build a signal frame at the top of the user stack and rewrite tf
 * so ERET lands in the user handler.  Caller has already verified
 * that `handler` is a real user handler (not SIG_DFL / SIG_IGN).
 *
 * Returns 0 on success; -1 if the user stack pointer is bogus, in
 * which case the caller should fall back to the default action
 * (typically: kill the thread).
 */
static int sendsig(struct trap_frame *tf, int sig, uint64_t handler)
{
	uint64_t sp = tf->sp_el0;
	int has_fp = curthread->t_sve ? 2 : curthread->t_fp ? 1 : 0;
	size_t need = sizeof(struct sigframe)
		      + (has_fp ? sizeof(struct fpsimd_state) : 0)
		      + (has_fp == 2 ? SVE_FRAME_BYTES : 0);
	if (sp < need) return -1;		/* underflow guard */
	sp -= need;
	sp &= ~0xFUL;				/* 16-byte align */
	if (!user_ptr_ok((void *)(uintptr_t)sp, need))
		return -1;

	struct sigframe fr;
	/*
	 * Trampoline: two AArch64 instructions.
	 *   MOVZ x8, #SYS_sigreturn
	 *   SVC  #0
	 * MOVZ Xd, #imm16 encoding: 0xD2800000 | (imm << 5) | Rd.
	 * Rd=8, imm=23 -> 0xD2800000 | 0x2E0 | 0x8 = 0xD28002E8.
	 */
	fr.trampoline[0] = 0xD28002E8u;
	fr.trampoline[1] = 0xD4000001u;
	fr.signo         = (uint32_t)sig;
	/*
	 * If we're delivering on the way out of sigsuspend(2), the
	 * mask sigreturn must unwind to is the PRE-sigsuspend mask,
	 * not the temporary one currently in sig_mask.  Consume the
	 * save-pending flag here so a subsequent check_signals pass
	 * (after the handler eventually returns and sigreturn brings
	 * us back) sees a clean state. */
	if (curthread->sig_mask_save_pending) {
		fr.saved_mask = curthread->sig_saved_mask;
		curthread->sig_mask_save_pending = 0;
	} else {
		fr.saved_mask = curthread->sig_mask;
	}
	for (int i = 0; i < 31; i++) fr.saved_x[i] = tf->x[i];
	fr.saved_sp_el0  = tf->sp_el0;
	fr.saved_elr     = tf->elr;
	fr.saved_spsr    = tf->spsr;
	fr.has_fp        = (uint64_t)has_fp;
	fr.pad           = 0;

	if (copy_to_user((void *)(uintptr_t)sp, &fr, sizeof(fr)) < 0)
		return -1;
	if (has_fp && fpsimd_copyout((void *)(uintptr_t)(sp + sizeof(fr))) < 0)
		return -1;
	if (has_fp == 2 && sve_copyout((void *)(uintptr_t)(sp + sizeof(fr)
	                               + sizeof(struct fpsimd_state))) < 0)
		return -1;

	/*
	 * We just wrote new instructions into a page the user is about
	 * to execute.  AArch64 separates I- and D-cache; without the
	 * dance below the CPU may fetch stale bytes from the I-cache.
	 * QEMU TCG happens to see-through, real hardware doesn't.
	 */
	uint64_t tramp_addr = sp + (uint64_t)__builtin_offsetof(struct sigframe, trampoline);
	__asm__ volatile (
		"dc  cvau, %0    \n"
		"dsb ish         \n"
		"ic  ivau, %0    \n"
		"dsb ish         \n"
		"isb             \n"
		: : "r"(tramp_addr) : "memory");

	/* Rewrite trap frame for ERET into the handler. */
	tf->x[0]   = (uint64_t)(uint32_t)sig;	/* handler arg */
	tf->x[30]  = tramp_addr;		/* return address = trampoline */
	tf->elr    = handler;
	tf->sp_el0 = sp;
	return 0;
}

long sys_sigreturn_impl(struct trap_frame *tf)
{
	struct kthread *t = curthread;
	if (!t) return -1;
	uint64_t sp = tf->sp_el0;
	if (!user_ptr_ok((void *)(uintptr_t)sp, sizeof(struct sigframe)))
		return -1;

	struct sigframe fr;
	if (copy_from_user(&fr, (void *)(uintptr_t)sp, sizeof(fr)) < 0)
		return -1;

	/* If the handler was the first to use FP, the interrupted code had
	 * none to restore: hand it back the zeros it would have started
	 * with.  t_fp is never dropped while a thread lives, so has_fp
	 * without t_fp is a forged frame and is ignored. */
	if (t->t_fp) {
		if (!fr.has_fp)
			fpsimd_clear_current();
		else if (fpsimd_copyin((void *)(uintptr_t)(sp + sizeof(fr))) < 0)
			return -1;
	}

	/* The same for SVE (ADR-0004), which only frames with has_fp == 2 hold. */
	if (t->t_sve) {
		if (fr.has_fp != 2)
			sve_clear_current();
		else if (sve_copyin((void *)(uintptr_t)(sp + sizeof(fr)
		                    + sizeof(struct fpsimd_state))) < 0)
			return -1;
	}

	for (int i = 0; i < 31; i++) tf->x[i] = fr.saved_x[i];
	tf->sp_el0 = fr.saved_sp_el0;
	tf->elr    = fr.saved_elr;
	/* The frame sat in user memory, so don't believe its PSTATE.  Take
	 * only the condition flags; the rest stays as the hardware recorded
	 * it for this SVC, which came from EL0. */
	tf->spsr   = (tf->spsr & ~SPSR_USER_MASK)
		     | (fr.saved_spsr & SPSR_USER_MASK);
	t->sig_mask = fr.saved_mask;

	/*
	 * Returning tf->x[0] from this function would make the SVC
	 * return path overwrite x[0] with what we just restored,
	 * which is exactly what we want -- the saved x[0] becomes
	 * the resumed thread's x[0] without an extra store.
	 */
	return (long)tf->x[0];
}

long sys_sigprocmask_impl(int how, const uint32_t *uset, uint32_t *uoldset)
{
	struct kthread *t = curthread;
	if (!t) return -1;

	uint32_t old = t->sig_mask;
	if (uoldset) {
		if (copy_to_user(uoldset, &old, sizeof(old)) < 0) return -1;
	}
	if (!uset) return 0;

	uint32_t set;
	if (copy_from_user(&set, uset, sizeof(set)) < 0) return -1;
	/* SIGKILL and SIGSTOP are silently filtered out -- POSIX
	 * guarantees they can never be blocked.  No EINVAL since the user
	 * expects to be able to pass a full-fills mask without an error. */
	set &= ~SIG_CANTMASK;

	switch (how) {
	case SIG_BLOCK:   t->sig_mask = old | set;  break;
	case SIG_UNBLOCK: t->sig_mask = old & ~set; break;
	case SIG_SETMASK: t->sig_mask = set;        break;
	default: return -1;
	}
	return 0;
}

long sys_sigsuspend_impl(uint32_t mask)
{
	/*
	 * Atomically install the temporary mask, sleep until a
	 * deliverable signal lands, return -1.  The mask restore is
	 * deferred: check_signals takes care of it via sig_saved_mask
	 * either by handing it to sendsig (so sigreturn unwinds to
	 * the pre-call value) or by writing it directly back into
	 * sig_mask if no handler ran.  Doing the restore here would
	 * re-block the very signal we're about to dispatch -- the bug
	 * that took the first masktest down.
	 *
	 * Sleep on the thread's PER-THREAD sigwait_wq, taking sq_lock
	 * around both the mask install AND the (pending & ~mask) check.
	 * kthread_signal takes the SAME sigwait_wq.sq_lock around the
	 * sig_pending |=, so the check-then-sleep window is closed --
	 * either we see the just-set bit and skip sleep, or we sleep
	 * holding sq_lock and the signaler spins waiting for us to
	 * release in switch_to_next's resumer (phase 5's extra_release
	 * mechanism).  Mirrors phase 5c's sys_wait fix.
	 */
	struct kthread *t = curthread;
	if (!t) return -1;

	unsigned long flags = spin_lock_irq_save(&t->sigwait_wq.sq_lock);

	t->sig_saved_mask         = t->sig_mask;
	t->sig_mask_save_pending  = 1;
	t->sig_mask               = mask & ~SIG_CANTMASK;

	/* A signal that stops the thread is not the one it waits for: it
	 * stops, and after SIGCONT it waits on. */
	while (!(t->sig_pending & ~t->sig_mask) || stops_now(t)) {
		kthread_sleep_sig(&t->sigwait_wq, flags);
		flags = spin_lock_irq_save(&t->sigwait_wq.sq_lock);
	}
	spin_unlock_irq_restore(&t->sigwait_wq.sq_lock, flags);

	return -1;	/* check_signals handles delivery + mask unwind */
}

long sys_wait_impl(int tid)
{
	if (tid <= 0) return -1;
	for (;;) {
		/* Take thread_exit_wq.sq_lock BEFORE reading kthread_find,
		 * because kthread_exit sets state=KT_DEAD under the same
		 * sq_lock.  Without holding sq_lock here, a waiter could
		 * read state=KT_RUNNING (target still alive), then sleep
		 * AFTER the target's wake (which observed an empty wq) --
		 * the lost-wakeup hang seen in the phase-5 stress runs.
		 * kthread_sleep_on_locked atomically transitions to
		 * BLOCKED and releases sq_lock after ctx_switch save.
		 * kthread_find returns NULL for both "never existed" and
		 * "exited (KT_DEAD or already reaped)".  What the thread
		 * ended with tells them apart: it is kept until somebody
		 * asks, and this wait takes it out, as wait() frees the
		 * zombie in Unix.  So a number that kappara does not know,
		 * and a second wait for the same thread, give -1. */
		unsigned long flags =
			spin_lock_irq_save(&thread_exit_wq.sq_lock);
		struct kthread *t = kthread_find((unsigned)tid);
		if (!t) {
			int status;
			unsigned by;
			spin_unlock_irq_restore(&thread_exit_wq.sq_lock, flags);
			if (kthread_exit_status((unsigned)tid, &status, &by) < 0)
				return -1;
			return (long)status;
		}

		struct kthread *me = curthread;
		if (me && (me->sig_pending & SIG_FATAL_MASK)) {
			spin_unlock_irq_restore(&thread_exit_wq.sq_lock, flags);
			return -1;	/* EINTR shape */
		}

		kthread_sleep_sig(&thread_exit_wq, flags);
	}
}

/*
 * waitpid(tid, status, options), as in System V Release 4 (ADR-0030).  It says what wait()
 * cannot say: that a signal ended the program and which one, that it was stopped, that it
 * goes on.  A stop is told once, and so is going on.  Every thread may ask about every
 * thread, as with wait(), so there is no "any of my children": tid has to be a number.
 */
long sys_waitpid_impl(int tid, int *ustatus, int options)
{
	int word = 0;
	if (tid <= 0 || (options & ~(WNOHANG | WUNTRACED | WCONTINUED))) return -1;
	/* Before anything is taken out that could not be told. */
	if (ustatus && copy_to_user(ustatus, &word, sizeof(word)) < 0) return -1;

	for (;;) {
		/* The lock closes the same gap as in sys_wait_impl. */
		unsigned long flags = spin_lock_irq_save(&thread_exit_wq.sq_lock);
		struct kthread *t = kthread_find((unsigned)tid);
		if (!t) {
			int status;
			unsigned by;
			spin_unlock_irq_restore(&thread_exit_wq.sq_lock, flags);
			if (kthread_exit_status((unsigned)tid, &status, &by) < 0)
				return -ECHILD;
			word = by ? (int)by : (status & 0xff) << 8;
			break;
		}
		if (t->t_news == T_STOPPED && (options & WUNTRACED)) {
			t->t_news = T_NO_NEWS;
			word = t->t_stopsig << 8 | 0177;
		} else if (t->t_news == T_CONTINUED && (options & WCONTINUED)) {
			t->t_news = T_NO_NEWS;
			word = 0177777;
		}
		if (word || (options & WNOHANG)) {
			spin_unlock_irq_restore(&thread_exit_wq.sq_lock, flags);
			if (!word) return 0;		/* nothing new */
			break;
		}
		if (signal_interrupts(curthread)) {
			spin_unlock_irq_restore(&thread_exit_wq.sq_lock, flags);
			return -EINTR;
		}
		kthread_sleep_sig(&thread_exit_wq, flags);
	}
	if (ustatus && copy_to_user(ustatus, &word, sizeof(word)) < 0) return -1;
	return tid;
}

/* ---- session / pgrp -- phase 5 ----------------------------------------
 *
 * Bare-minimum POSIX: setpgid(0,0) puts the program into its own pgrp
 * (with itself as leader, pgid == tid).  All its threads go with it
 * (ADR-0030).  setsid() makes curthread, and only it, both session
 * leader AND pgrp leader: the shells do that, which are threads of one
 * program with a terminal each.  A leader gets its controlling terminal
 * with its first tcsetpgrp; see uts/os/io/tty.c.
 */

long sys_setpgid_impl(int pid, int pgid)
{
	struct kthread *t = (pid == 0) ? curthread : kthread_find((unsigned)pid);
	if (!t) return -1;
	if (pgid < 0) return -1;
	if (pgid == 0) pgid = (int)t->tid;
	kthread_set_pgrp(t, (unsigned)pgid);
	return 0;
}

long sys_getpgrp_impl(void)
{
	struct kthread *t = curthread;
	return t ? (long)t->t_pgrp : -1;
}

long sys_setsid_impl(void)
{
	struct kthread *t = curthread;
	if (!t) return -1;
	/* POSIX says setsid fails if caller is already a pgrp leader;
	 * we skip that check since we have no concept of pgrp-leader
	 * uniqueness yet.  The effect of being a leader (pgid == tid)
	 * is already what we install. */
	t->t_session = t->tid;
	t->t_pgrp    = t->tid;
	return (long)t->tid;
}

/* Tcsetpgrp / tcgetpgrp wrap tty.c's per-minor fg_pgrp array.  fd
 * must refer to a /dev/ttyN; checked via the underlying inode's
 * cdev major.  A terminal belongs to the session whose leader first
 * gave it a group, and only programs of that session may give it
 * another one.  From the background that stops the program, as any
 * change of the terminal does. */
#include "kappara/io/cdevsw.h"
#include "kappara/fs/vfs.h"
#include "kappara/io/tty.h"

static int fd_tty_minor(int fd)
{
	struct file *f = fd_get(fd);
	if (!f || !f->f_inode) return -1;
	if (MAJOR(f->f_inode->i_rdev) != CDEV_MAJ_TTY) return -1;
	return (int)MINOR(f->f_inode->i_rdev);
}

long sys_tcsetpgrp_impl(int fd, int pgid)
{
	int minor = fd_tty_minor(fd);
	if (minor < 0) return -1;
	if (pgid < 0) return -1;
	struct kthread *t = curthread;
	if (!tty_session(minor) && t->t_session == t->tid)
		tty_set_session(minor, t->t_session);
	if (tty_session(minor) != t->t_session) return -1;
	if (tty_access(minor, SIGTTOU) < 0) return -1;
	tty_set_fg_pgrp(minor, (unsigned)pgid);
	return 0;
}

long sys_tcgetpgrp_impl(int fd)
{
	int minor = fd_tty_minor(fd);
	if (minor < 0) return -1;
	return (long)tty_fg_pgrp(minor);
}

int signal_waits(const struct kthread *t)
{
	return deliverable_signals(t) != 0;
}

int signal_interrupts(const struct kthread *t)
{
	if (t->sig_pending & SIG_FATAL_MASK) return 1;
	uint32_t these = t->sig_actions ? deliverable_signals(t) : 0;
	for (unsigned sig = 1; these; sig++, these >>= 1)
		if ((these & 1) && t->sig_actions[sig].sa_handler > SIG_IGN) return 1;
	return 0;
}

int signal_spoken(const struct kthread *t, unsigned sig)
{
	return t->sig_actions && t->sig_actions[sig].sa_handler != SIG_DFL;
}

int signal_unheard(const struct kthread *t, unsigned sig)
{
	return (t->sig_mask & SIGBIT(sig))
	       || (t->sig_actions && t->sig_actions[sig].sa_handler == SIG_IGN);
}

/* ---- where a thread stops (ADR-0030) ----------------------------------
 *
 * System V Release 4 looks for a signal in two places, on the way back to user mode and in
 * a sleep that a signal may interrupt (issig), and stops the program right there.  So the
 * call that sleeps is not over: after SIGCONT it looks again at what it waits for, and
 * sleeps on.  BSD ends such a call and starts it again. */

void signal_stop_here(void)
{
	struct kthread *t = curthread;
	unsigned sig;
	while ((sig = stops_now(t)) != 0) {
		t->sig_pending &= ~SIGBIT(sig);
		kthread_stop(sig);
	}
}

void kthread_sleep_sig(struct wait_queue *wq, unsigned long flags)
{
	if (!stops_now(curthread)) {
		kthread_sleep_on_locked(wq, flags);
		return;
	}
	spin_unlock_irq_restore(&wq->sq_lock, flags);
	signal_stop_here();
}

void kthread_sleep_sig_tick(void)
{
	kthread_sleep_sig(&sched_tick_wq, spin_lock_irq_save(&sched_tick_wq.sq_lock));
}

int kthread_sleep_sig_until(struct wait_queue *wq, unsigned long flags, int64_t until)
{
	int over = until >= 0 && until <= clock_up();

	if (over || signal_interrupts(curthread)) {
		spin_unlock_irq_restore(&wq->sq_lock, flags);
	} else {
		if (until >= 0) kthread_timeout(until);
		kthread_sleep_sig(wq, flags);
		if (until >= 0) over = kthread_untimeout();
	}
	return signal_interrupts(curthread) ? 0 : over ? -1 : 1;
}

void check_signals(struct trap_frame *tf)
{
	struct kthread *t = curthread;
	if (!t) return;

	for (;;) {
		/* We deliver one signal per trap-return pass; if there's more
		 * pending we'll come back at the next system call or clock
		 * interrupt. */
		uint32_t deliverable = deliverable_signals(t);
		if (!deliverable) {
			/*
			 * Nothing left to deliver.  If sigsuspend stashed
			 * a mask to restore but no handler ran (e.g. the
			 * waking signal was SIG_IGN'd), put the mask back
			 * here so the user-visible sig_mask matches the
			 * POSIX semantics.
			 */
			if (t->sig_mask_save_pending) {
				t->sig_mask = t->sig_saved_mask;
				t->sig_mask_save_pending = 0;
			}
			return;
		}

		unsigned sig;
		for (sig = 1; sig < NSIG; sig++)
			if (deliverable & SIGBIT(sig)) break;
		if (sig >= NSIG) return;

		/* Consume the pending bit before dispatching so a
		 * handler that does its own sys_kill doesn't see this
		 * one re-trigger. */
		t->sig_pending &= ~SIGBIT(sig);

		uint64_t handler = (SIGBIT(sig) & SIG_CANTMASK)
				 ? SIG_DFL
				 : (t->sig_actions
					? t->sig_actions[sig].sa_handler
					: SIG_DFL);

		if (handler == SIG_DFL) {
			if (SIG_FATAL_MASK & SIGBIT(sig)) {
				/* Whoever sent another signal knows it, and
				 * the shell says what ended a job.  A program
				 * with many threads would fill the screen. */
				if (sig == SIGSEGV)
					kprintf("kthread: tid=%u killed by signal %u\n",
						t->tid, sig);
				t->t_endsig = (uint8_t)sig;
				sys_exit_impl(-1);
				/* unreachable */
			}
			if (SIG_STOP_MASK & SIGBIT(sig))
				kthread_stop(sig);
			/* non-fatal default = ignore */
			continue;
		}
		if (handler == SIG_IGN)
			continue;

		/*
		 * User handler.  Build the frame on the user stack and
		 * mask this signal (plus the caller-requested mask)
		 * while the handler runs.  sigreturn will restore.
		 *
		 * Capture sa_flags BEFORE sendsig (which may consume the
		 * mask-save state) so we can honour SA_RESETHAND
		 * afterwards: reset the disposition to SIG_DFL so a
		 * second occurrence -- e.g. the handler returning to a
		 * re-faulting instruction in the EL0 SIGSEGV path --
		 * kills the thread instead of looping.
		 */
		uint32_t sa_flags = t->sig_actions[sig].sa_flags;
		uint32_t sa_mask  = t->sig_actions[sig].sa_mask;
		if (sendsig(tf, (int)sig, handler) < 0) {
			kprintf("kthread: tid=%u sendsig(%u) failed\n",
				t->tid, sig);
			t->t_endsig = (uint8_t)sig;
			sys_exit_impl(-1);
			/* unreachable */
		}
		if (sa_flags & SA_RESETHAND) {
			t->sig_actions[sig].sa_handler = SIG_DFL;
		}
		t->sig_mask |= sa_mask | SIGBIT(sig);
		return;	/* one delivery per pass */
	}
}
