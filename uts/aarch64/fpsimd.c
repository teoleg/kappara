/*
 * uts/aarch64/fpsimd.c -- user FP/SIMD state, allocated on first use
 * ==================================================================
 *
 * Policy and reasoning: docs/adr/0002-fp-state-allocated-on-first-use.md
 *
 * Why the syscall-side functions can run with IRQs on
 * ---------------------------------------------------
 * The kernel never changes v0..v31 itself.  If fpsimd_save() is
 * preempted half way, fpsimd_switch() writes the same registers to the
 * same buffer and loads them back before we resume, so the result is
 * the same.  The exception is anything that writes t_fp or the
 * registers with NEW values (first use, sigreturn): a switch in the
 * middle would save the old registers over them.  Those mask IRQs.
 */

#include <stddef.h>
#include <stdint.h>

#include "kappara/arch/fpsimd.h"
#include "kappara/core/kmem.h"
#include "kappara/core/string.h"
#include "kappara/core/uaccess.h"
#include "kappara/proc/sched.h"

_Static_assert(sizeof(struct fpsimd_state) == 528, "fpsimd_asm.S layout");
_Static_assert(offsetof(struct fpsimd_state, fpsr) == 512, "fpsimd_asm.S layout");

/* CPACR_EL1.FPEN, bits [21:20]: 01 = trap EL0 only, 11 = no trap. */
#define CPACR_FPEN_TRAP_EL0	(1UL << 20)
#define CPACR_FPEN_NO_TRAP	(3UL << 20)

/* No ISB: only EL0 behaviour changes, and the ERET that gets there is
 * itself a context synchronization event. */
static inline void el0_fp_enable(void)
{
	__asm__ volatile ("msr cpacr_el1, %0" :: "r"(CPACR_FPEN_NO_TRAP));
}

static inline void el0_fp_disable(void)
{
	__asm__ volatile ("msr cpacr_el1, %0" :: "r"(CPACR_FPEN_TRAP_EL0));
}

static inline unsigned long irq_save(void)
{
	unsigned long f;
	__asm__ volatile ("mrs %0, daif\n msr daifset, #2" : "=r"(f) :: "memory");
	return f;
}

static inline void irq_restore(unsigned long f)
{
	__asm__ volatile ("msr daif, %0" :: "r"(f) : "memory");
}

void fpsimd_init_this_cpu(void)
{
	/* The reset value is not ours to rely on, and UEFI may leave FP
	 * enabled.  ISB because the kernel may save/load at EL1 next. */
	el0_fp_disable();
	__asm__ volatile ("isb");
}

void fpsimd_switch(struct kthread *prev, struct kthread *next)
{
	if (prev->t_fp)
		fpsimd_save(prev->t_fp);
	if (next->t_fp) {
		fpsimd_load(next->t_fp);
		el0_fp_enable();
	} else if (prev->t_fp) {
		el0_fp_disable();
	}
}

int fpsimd_first_use(void)
{
	struct kthread *t = curthread;
	if (!t || t->t_fp)
		return -1;
	struct fpsimd_state *st = kmalloc(sizeof(*st));
	if (!st)
		return -1;
	/* Zeroed, then loaded: the registers still hold whatever the last
	 * FP thread left, which this one must not see. */
	kmemset(st, 0, sizeof(*st));
	fpsimd_load(st);
	t->t_fp = st;
	el0_fp_enable();
	return 0;
}

int fpsimd_dup_current(struct fpsimd_state **out)
{
	*out = NULL;
	if (!curthread->t_fp)
		return 0;
	struct fpsimd_state *st = kmalloc(sizeof(*st));
	if (!st)
		return -1;
	fpsimd_save(st);
	*out = st;
	return 0;
}

long fpsimd_copyout(void *udst)
{
	struct fpsimd_state *st = curthread->t_fp;
	fpsimd_save(st);
	return copy_to_user(udst, st, sizeof(*st));
}

long fpsimd_copyin(const void *usrc)
{
	struct fpsimd_state *st = curthread->t_fp;
	unsigned long f = irq_save();
	long rc = copy_from_user(st, usrc, sizeof(*st));
	if (rc == 0)
		fpsimd_load(st);
	irq_restore(f);
	return rc;
}

void fpsimd_clear_current(void)
{
	struct fpsimd_state *st = curthread->t_fp;
	unsigned long f = irq_save();
	kmemset(st, 0, sizeof(*st));
	fpsimd_load(st);
	irq_restore(f);
}
