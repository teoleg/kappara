/*
 * uts/aarch64/trap.c -- AArch64 exception dispatch
 * =================================================
 *
 * What this file is
 * -----------------
 * The C side of the exception path.  uts/aarch64/vectors.S has just
 * saved a 288-byte struct trap_frame on the kernel stack and called
 * trap_dispatch(tf, vec_id).  This file decides whether it's an IRQ
 * (route to irq_dispatch in the timer driver) or a synchronous fault
 * (decode ESR_EL1, dump every register; SIGSEGV for a program, panic for
 * the kernel).
 *
 * ESR_EL1 layout (the Exception Syndrome Register)
 * -----------------------------------------------
 *
 *      bit 31         26 25 24                 0
 *     +-----------------+--+---------------------+
 *     |       EC        |IL|         ISS         |
 *     +-----------------+--+---------------------+
 *      Exception class   |  Instruction-Specific
 *                        Length bit (1=32b instr)
 *
 *   EC encodes the cause of the synchronous exception.  ec_name() has
 *   the cases we'll see during bring-up; full list is in the ARM ARM
 *   table D17-2 (~70 entries).  Most useful for us:
 *
 *     0x21  Instruction Abort from current EL  -- bad PC translation
 *     0x25  Data Abort       from current EL  -- bad load/store
 *     0x22  PC alignment fault
 *     0x26  SP alignment fault
 *     0x2F  SError
 *     0x3C  brk #imm  (AArch64 software breakpoint)
 *
 * trap_init
 * ---------
 *   msr VBAR_EL1, <addr of arm_vectors>
 *   isb
 * After this, any exception while at EL1 follows the table.  EL1h is
 * the SP-banked variant; we use it (the boot.S SPSR_EL2 = 0x3C5
 * sets M[4:0]=0101 = EL1h), so synchronous faults / IRQs / FIQs /
 * SErrors all land in the 0x200..0x380 quarter of the table.
 */

#include <stdint.h>

#include "kappara/core/ftrace.h"	/* events_asked */
#include "kappara/core/kallsyms.h"
#include "kappara/core/printk.h"
#include "kappara/proc/sched.h"	/* cur */
#include "kappara/proc/signal.h"
#include "kappara/abi/syscall.h"
#include "kappara/arch/timer.h"
#include "kappara/arch/fpsimd.h"
#include "kappara/arch/trap.h"
#include "kappara/core/uaccess.h"
#include "kappara/proc/user.h"	/* sys_exit_impl */

extern char vectors[];

void trap_init(void)
{
	__asm__ volatile (
		"msr	vbar_el1, %0\n"
		"isb\n"
		: : "r"(vectors) : "memory");
}

static const char *vec_name(unsigned id)
{
	static const char *const names[] = {
		"sync_sp0",   "irq_sp0",   "fiq_sp0",   "serror_sp0",
		"sync_spx",   "irq_spx",   "fiq_spx",   "serror_spx",
		"sync_lo64",  "irq_lo64",  "fiq_lo64",  "serror_lo64",
		"sync_lo32",  "irq_lo32",  "fiq_lo32",  "serror_lo32",
	};
	return id < 16 ? names[id] : "??";
}

static const char *ec_name(unsigned ec)
{
	switch (ec) {
	case 0x00: return "unknown";
	case 0x07: return "SIMD/FP trap";
	case 0x15: return "svc (aarch64)";
	case 0x18: return "msr/mrs/sys trap";
	case 0x20: return "instruction abort (lower EL)";
	case 0x21: return "instruction abort (curr EL)";
	case 0x22: return "PC alignment";
	case 0x24: return "data abort (lower EL)";
	case 0x25: return "data abort (curr EL)";
	case 0x26: return "SP alignment";
	case 0x2c: return "FP exception";
	case 0x2f: return "SError";
	case 0x30: return "breakpoint (lower EL)";
	case 0x31: return "breakpoint (curr EL)";
	case 0x32: return "software step (lower EL)";
	case 0x33: return "software step (curr EL)";
	case 0x34: return "watchpoint (lower EL)";
	case 0x35: return "watchpoint (curr EL)";
	case 0x3c: return "brk (aarch64)";
	default:   return "(other)";
	}
}

static void trap_sync(struct trap_frame *tf, unsigned vec_id);

void trap_dispatch(struct trap_frame *tf, unsigned vec_id)
{
	if (vec_id == VEC_IRQ_SP0 || vec_id == VEC_IRQ_SPX ||
	    vec_id == VEC_IRQ_LO64 || vec_id == VEC_IRQ_LO32) {
		/* From user mode the thread may go on on another CPU. */
		curthread->t_in_user = vec_id == VEC_IRQ_LO64;
		if (vec_id == VEC_IRQ_LO64) sched_user_ends();
		/* A fault in the interrupt's own code is not the copy's. */
		uintptr_t lofault = curthread->t_lofault;
		curthread->t_lofault = 0;
		irq_dispatch();
		curthread->t_lofault = lofault;
		curthread->t_in_user = 0;
		if (vec_id != VEC_IRQ_LO64) return;
		/* A program that never makes a system call gets its signals here
		 * (ADR-0009).  Only the first CPU may do it, so go there. */
		if (signal_waits(curthread)) {
			sched_enter_kernel();
			__asm__ volatile ("msr daifclr, #2" ::: "memory");
			check_signals(tf);
			__asm__ volatile ("msr daifset, #2" ::: "memory");
		}
		sched_leave_kernel();
		sched_user_begins();
		return;
	}
	if (vec_id == VEC_SYNC_LO64) {
		sched_user_ends();
		if (events_asked()) syscall_begins(tf);		/* here, and not when the first CPU has time (ADR-0076) */
		sched_enter_kernel();
	}
	trap_sync(tf, vec_id);
	if (vec_id == VEC_SYNC_LO64) {
		__asm__ volatile ("msr daifset, #2" ::: "memory");
		sched_leave_kernel();
		sched_user_begins();
	}
}

static void trap_sync(struct trap_frame *tf, unsigned vec_id)
{

	unsigned ec  = (unsigned)((tf->esr >> 26) & 0x3f);
	unsigned iss = (unsigned)(tf->esr & 0x1ffffff);

	/*
	 * SVC from AArch64.  ELR_EL1 already points at the instruction
	 * AFTER the svc, so no PC adjustment is needed; the result we
	 * stash in tf->x[0] becomes the return value the user sees in x0.
	 *
	 * Unmask IRQs (PSTATE.I=0) before the handler runs, so that
	 * the clock and the devices are served during a syscall (no
	 * other thread runs until it sleeps or returns) -- otherwise a syscall that calls
	 * kthread_yield (e.g. sys_yield) would context-switch the next
	 * thread in with PSTATE.I still set, leaving it unable to be
	 * preempted by the timer and starving other threads.
	 */
	if (ec == 0x15) {
		const long num = (long)tf->x[8];
		curcpu()->cpu_syscall++;	/* IRQs are still masked */
		/* SPSR.M[3:0]: 0 = EL0t, 5 = EL1h.  Anything other than 5
		 * means the caller was at EL0 and the pointers it gave us
		 * are USER pointers that need bounds checking. */
		syscall_from_user = ((tf->spsr & 0xf) == 0) ? 1 : 0;
		__asm__ volatile ("msr daifclr, #2" ::: "memory");

		/*
		 * SYS_sigreturn is short-circuited here because it needs
		 * to mutate `tf` in place -- the generic dispatcher only
		 * sees register arguments, not the frame.  The handler
		 * restores everything from the user-stack sigframe and
		 * returns the (already-restored) x[0] so the standard
		 * "tf->x[0] = dispatch(...)" pattern is a no-op.
		 *
		 * Also: we deliberately skip check_signals on the way
		 * out -- we just unwound the previous delivery, kicking
		 * another one here would re-loop endlessly if the same
		 * signal is still pending.
		 */
		if (num == SYS_sigreturn) {
			tf->x[0] = (uint64_t)sys_sigreturn_impl(tf);
			syscall_from_user = 0;
			if (events_asked()) syscall_ends(num, (long)tf->x[0]);
			return;
		}

		/* SYS_fork needs the trap frame to snapshot the caller's
		 * EL0 state into the child kthread's saved-frame layout.
		 * Routed here for the same reason as sigreturn. */
		if (num == SYS_fork)
			tf->x[0] = (uint64_t)sys_fork_impl(tf);
		else
			tf->x[0] = (uint64_t)syscall_dispatch(num,
				(long)tf->x[0], (long)tf->x[1], (long)tf->x[2],
				(long)tf->x[3], (long)tf->x[4], (long)tf->x[5]);
		syscall_from_user = 0;
		if (events_asked()) syscall_ends(num, (long)tf->x[0]);
		/* DEC/BSD reliable-signal delivery point: check_signals
		 * walks pending&~mask, takes the configured disposition
		 * (default / ignore / user handler via sendsig), and on
		 * the user-handler path rewrites tf so ERET vectors
		 * into the handler instead of back to the syscall site.
		 */
		check_signals(tf);
		return;
	}

	/* First FP/SIMD instruction in this thread.  ELR still points at
	 * it, so returning retries it with access on.  IRQs stay masked:
	 * see uts/aarch64/fpsimd.c.  On failure fall through and treat it
	 * like any other EL0 fault. */
	if (ec == 0x07 && vec_id == VEC_SYNC_LO64 && fpsimd_first_use() == 0)
		return;
	if (ec == 0x19 && vec_id == VEC_SYNC_LO64 && sve_first_use() == 0)
		return;

	/* A copy from or to a program met an address without memory: go on where
	 * uaccess.c said, and the system call returns -1. */
	if (ec == 0x25 && vec_id == VEC_SYNC_SPX && curthread->t_lofault) {
		tf->elr = curthread->t_lofault;
		curthread->t_lofault = 0;
		return;
	}

	kprintf("\n!! trap: %s  ec=0x%x (%s)  iss=0x%x\n",
		vec_name(vec_id), ec, ec_name(ec), iss);
	kprintf("   elr=0x%016lx  spsr=0x%08lx\n",
		(unsigned long)tf->elr, (unsigned long)tf->spsr);
	kprintf("   esr=0x%08lx  far=0x%016lx\n",
		(unsigned long)tf->esr, (unsigned long)tf->far);

	for (int i = 0; i < 30; i += 2) {
		kprintf("   x%-2d=0x%016lx  x%-2d=0x%016lx\n",
			i,     (unsigned long)tf->x[i],
			i + 1, (unsigned long)tf->x[i + 1]);
	}
	kprintf("   x30=0x%016lx  sp0=0x%016lx\n",
		(unsigned long)tf->x[30], (unsigned long)tf->sp_el0);

	/* Decode the faulting PC and walk the call stack via the saved
	 * (x29, x30) pair so the trace covers the faulting code, not
	 * the trap handler.  ksym_lookup turns each address into a
	 * function name + offset. */
	uint64_t off = 0;
	const char *name = ksym_lookup(tf->elr, &off);
	kprintf("   at %s+0x%lx\n",
		name ? name : "?", (unsigned long)off);
	kernel_backtrace_from(tf->x[29], tf->x[30]);

	/* A synchronous fault FROM EL0 is a user bug, not a kernel
	 * bug -- the right Unix response is to send SIGSEGV and keep
	 * the kernel running.  vec_id 8 is "Lower EL using AArch64,
	 * synchronous" per the AArch64 vector table; the alternative
	 * VEC_SYNC_LO32 (AArch32) isn't reachable since we never
	 * enter EL0 in AArch32 mode.
	 *
	 * If the thread installed a SIGSEGV handler we deliver it
	 * via the normal check_signals -> sendsig path, BUT auto-
	 * reset the disposition to SIG_DFL first.  Otherwise the
	 * handler returns to the faulting instruction (sigreturn
	 * restores tf->elr to the original user PC), the fault
	 * re-fires, and we'd loop here forever.  One-shot semantics
	 * let the handler save state / log / longjmp out exactly
	 * once; a second fault kills the thread. */
	if (vec_id == VEC_SYNC_LO64) {
		struct kthread *t = curthread;
		if (t) {
			int caught = (t->sig_actions
				      && t->sig_actions[SIGSEGV].sa_handler
					 != SIG_DFL
				      && t->sig_actions[SIGSEGV].sa_handler
					 != SIG_IGN);
			if (caught) {
				/*
				 * Force one-shot via SA_RESETHAND so the
				 * handler runs once, sigreturn restores
				 * the faulting tf, the instruction re-
				 * faults, and check_signals takes
				 * SIG_DFL on the second pass.  Without
				 * this we'd loop in the fault forever.
				 */
				t->sig_actions[SIGSEGV].sa_flags |= SA_RESETHAND;
				kprintf("   delivering catchable SIGSEGV (one-shot) to tid=%u\n",
					t->tid);
			} else {
				kprintf("   killing tid=%u with SIGSEGV\n",
					t->tid);
			}
			t->sig_pending |= SIGBIT(SIGSEGV);
		}
		/* check_signals rewrites tf for the handler delivery, or
		 * (for SIG_DFL) tail-calls sys_exit_impl which never
		 * returns.  Either way the trap epilogue does the right
		 * thing on the way back out. */
		check_signals(tf);
		return;
	}

	/* EL1 fault = real kernel bug.  Panic so we get the dump and
	 * stop before doing more damage. */
	kpanic("unhandled trap");
}
