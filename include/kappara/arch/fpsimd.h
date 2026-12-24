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

/*
 * SVE state (ADR-0004), from a thread's first SVE instruction on.  v0..v31
 * are the low 128 bits of z0..z31, so a thread that has this also has a
 * struct fpsimd_state, which holds fpsr and fpcr.
 */
#define SVE_VL_MAX	256			/* bytes in a z register */
#define SVE_Z_BYTES	(16 * SVE_VL_MAX)	/* 16 of them: one page */
#define SVE_P_BYTES	(17 * SVE_VL_MAX / 8)	/* p0..p15 and ffr */

struct sve_state {
	void   *z[2];			/* pages: z0..z15, z16..z31 */
	uint8_t p[SVE_P_BYTES];
};

/* What a signal frame holds of it, after the struct fpsimd_state. */
#define SVE_FRAME_BYTES	(2 * SVE_Z_BYTES + SVE_P_BYTES)

/* IRQs masked: saving uses p0 for a moment. */
void sve_save(struct sve_state *st);
void sve_load(const struct sve_state *st);
unsigned sve_rdvl(void);

/* 1 if this CPU has SVE. */
int sve_present(void);

/* Bytes in the widest vector register programs can use: 16 without SVE. */
unsigned sve_vector_bytes(void);

/* EL0 SVE access trap (ESR EC 0x19), IRQs masked.  Like fpsimd_first_use. */
int sve_first_use(void);

int  sve_dup_current(struct sve_state **out);
void sve_free(struct sve_state *st);
long sve_copyout(void *udst);
long sve_copyin(const void *usrc);

/* Zero what curthread has beyond v0..v31. */
void sve_clear_current(void);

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
