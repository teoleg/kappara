/*
 * uts/aarch64/fpsimd.c -- user FP/SIMD state, allocated on first use
 * ==================================================================
 *
 * Policy and reasoning: docs/adr/0002-fp-state-allocated-on-first-use.md
 * and, for SVE, docs/adr/0004-sve-state-allocated-on-first-use.md
 *
 * Why the syscall-side functions can run with IRQs on
 * ---------------------------------------------------
 * The kernel never changes v0..v31 itself.  If fpsimd_save() is
 * preempted half way, fpsimd_switch() writes the same registers to the
 * same buffer and loads them back before we resume, so the result is
 * the same.  The exception is anything that writes t_fp or the
 * registers with NEW values (first use, sigreturn): a switch in the
 * middle would save the old registers over them.  Those mask IRQs.
 * sve_save() uses p0 to read FFR, so it always needs IRQs masked.
 */

#include <stddef.h>
#include <stdint.h>

#include "kappara/arch/fpsimd.h"
#include "kappara/core/kmem.h"
#include "kappara/core/pmm.h"
#include "kappara/core/string.h"
#include "kappara/core/uaccess.h"
#include "kappara/proc/sched.h"

_Static_assert(sizeof(struct fpsimd_state) == 528, "fpsimd_asm.S layout");
_Static_assert(offsetof(struct fpsimd_state, fpsr) == 512, "fpsimd_asm.S layout");

/* CPACR_EL1.FPEN, bits [21:20]: 01 = trap EL0 only, 11 = no trap. */
#define CPACR_FPEN_TRAP_EL0	(1UL << 20)
#define CPACR_FPEN_NO_TRAP	(3UL << 20)
/* CPACR_EL1.ZEN, bits [17:16]: the same for SVE. */
#define CPACR_ZEN_TRAP_EL0	(1UL << 16)
#define CPACR_ZEN_NO_TRAP	(3UL << 16)
#define ZCR_EL1			"s3_0_c1_c2_0"

/* No ISB: only EL0 behaviour changes, and the ERET that gets there is
 * itself a context synchronization event. */
static inline void el0_access(int fp, int sve)
{
	unsigned long v = (fp  ? CPACR_FPEN_NO_TRAP : CPACR_FPEN_TRAP_EL0)
	                | (sve ? CPACR_ZEN_NO_TRAP  : CPACR_ZEN_TRAP_EL0);
	__asm__ volatile ("msr cpacr_el1, %0" :: "r"(v));
}

int sve_present(void)
{
	uint64_t pfr0;
	__asm__ volatile ("mrs %0, id_aa64pfr0_el1" : "=r"(pfr0));
	return ((pfr0 >> 32) & 0xf) != 0;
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

unsigned sve_vector_bytes(void)
{
	return sve_present() ? sve_rdvl() : 16;
}

void fpsimd_init_this_cpu(void)
{
	/* The reset value is not ours to rely on, and UEFI may leave FP
	 * enabled.  ISB because the kernel may save/load at EL1 next. */
	el0_access(0, 0);
	__asm__ volatile ("isb");
	/* The widest vectors there are, up to SVE_VL_MAX. */
	if (sve_present())
		__asm__ volatile ("msr " ZCR_EL1 ", %0\n isb"
		                  :: "r"((uint64_t)SVE_VL_MAX / 16 - 1));
}

void fpsimd_switch(struct kthread *prev, struct kthread *next)
{
	if (prev->t_fp)
		fpsimd_save(prev->t_fp);
	if (prev->t_sve)
		sve_save(prev->t_sve);
	if (next->t_fp)
		fpsimd_load(next->t_fp);
	if (next->t_sve)
		sve_load(next->t_sve);	/* after: an ldr q clears z above it */
	if (prev->t_fp || next->t_fp)
		el0_access(next->t_fp != NULL, next->t_sve != NULL);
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
	el0_access(1, 0);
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

/* ---- SVE (ADR-0004) ----------------------------------------------- */

static struct sve_state *sve_alloc(void)
{
	struct sve_state *st = kmalloc(sizeof(*st));
	if (!st)
		return NULL;
	kmemset(st, 0, sizeof(*st));
	st->z[0] = pmm_alloc();			/* zeroed */
	st->z[1] = pmm_alloc();
	if (!st->z[0] || !st->z[1]) {
		sve_free(st);
		return NULL;
	}
	return st;
}

void sve_free(struct sve_state *st)
{
	if (!st)
		return;
	for (int i = 0; i < 2; i++)
		if (st->z[i]) pmm_free(st->z[i]);
	kfree(st);
}

/* Load st, but keep v0..v31, the low 128 bits of z0..z31.  IRQs masked. */
static void sve_load_above(const struct sve_state *st)
{
	fpsimd_save(curthread->t_fp);
	sve_load(st);
	fpsimd_load(curthread->t_fp);
}

int sve_first_use(void)
{
	struct kthread *t = curthread;
	if (!t || t->t_sve || !sve_present())
		return -1;
	if (!t->t_fp && fpsimd_first_use() < 0)
		return -1;
	struct sve_state *st = sve_alloc();
	if (!st)
		return -1;
	/* The registers still hold what the last SVE thread left. */
	sve_load_above(st);
	t->t_sve = st;
	el0_access(1, 1);
	return 0;
}

int sve_dup_current(struct sve_state **out)
{
	*out = NULL;
	if (!curthread->t_sve)
		return 0;
	struct sve_state *st = sve_alloc();
	if (!st)
		return -1;
	unsigned long f = irq_save();
	sve_save(st);
	irq_restore(f);
	*out = st;
	return 0;
}

long sve_copyout(void *udst)
{
	struct sve_state *st = curthread->t_sve;
	char *u = udst;
	unsigned long f = irq_save();
	sve_save(st);
	irq_restore(f);
	if (copy_to_user(u, st->z[0], SVE_Z_BYTES) < 0
	 || copy_to_user(u + SVE_Z_BYTES, st->z[1], SVE_Z_BYTES) < 0)
		return -1;
	return copy_to_user(u + 2 * SVE_Z_BYTES, st->p, SVE_P_BYTES);
}

long sve_copyin(const void *usrc)
{
	struct sve_state *st = curthread->t_sve;
	const char *u = usrc;
	unsigned long f = irq_save();
	long rc = copy_from_user(st->z[0], u, SVE_Z_BYTES);
	if (rc == 0) rc = copy_from_user(st->z[1], u + SVE_Z_BYTES, SVE_Z_BYTES);
	if (rc == 0) rc = copy_from_user(st->p, u + 2 * SVE_Z_BYTES, SVE_P_BYTES);
	if (rc == 0) sve_load(st);
	irq_restore(f);
	return rc;
}

void sve_clear_current(void)
{
	struct sve_state *st = curthread->t_sve;
	unsigned long f = irq_save();
	kmemset(st->z[0], 0, SVE_Z_BYTES);
	kmemset(st->z[1], 0, SVE_Z_BYTES);
	kmemset(st->p, 0, SVE_P_BYTES);
	sve_load_above(st);
	irq_restore(f);
}
