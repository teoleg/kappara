#ifndef KAPPARA_ARCH_FPSIMD_H
#define KAPPARA_ARCH_FPSIMD_H

#include <stdint.h>

struct kthread;

/*
 * User FP/SIMD register state (ADR-0002).
 *
 * The kernel is built -mgeneral-regs-only, so v0..v31 always hold the
 * current thread's user values, including inside a syscall.  A thread
 * owns one of these from its first FP instruction until it is reaped;
 * kthread::t_fp is NULL until then.
 *
 * Invariant: EL0 FP access is enabled on a CPU exactly when that CPU's
 * curthread has t_fp != NULL.
 */
struct fpsimd_state {
	uint64_t v[64];		/* v0..v31, 128 bits each */
	uint64_t fpsr;
	uint64_t fpcr;
};

/* uts/aarch64/fpsimd_asm.S.  Offsets there match the struct above. */
void fpsimd_save(struct fpsimd_state *st);
void fpsimd_load(const struct fpsimd_state *st);

/* Make EL0 FP/SIMD trap on this CPU.  Once per CPU, before EL0 runs. */
void fpsimd_init_this_cpu(void);

/* Called by switch_to_next, IRQs masked, just before context_switch. */
void fpsimd_switch(struct kthread *prev, struct kthread *next);

/* EL0 FP access trap (ESR EC 0x07), IRQs masked.  0 = retry the
 * instruction, -1 = no memory, or not a first use. */
int fpsimd_first_use(void);

/* fork: a copy of curthread's live state.  *out is NULL when curthread
 * has none.  -1 on allocation failure. */
int fpsimd_dup_current(struct fpsimd_state **out);

/* Signal delivery: copy curthread's live state out to / back from the
 * user frame.  curthread must own a state. */
long fpsimd_copyout(void *udst);
long fpsimd_copyin(const void *usrc);

/* Zero curthread's live registers. */
void fpsimd_clear_current(void);

#endif /* KAPPARA_ARCH_FPSIMD_H */
