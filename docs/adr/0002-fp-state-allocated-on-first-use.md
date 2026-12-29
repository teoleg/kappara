---
id: ADR-0002
title: User FP/SIMD state is allocated on first use and switched per thread
status: accepted
date: 2026-12-24
paths:
  - "uts/aarch64/fpsimd.c"
  - "uts/aarch64/fpsimd_asm.S"
  - "include/kappara/arch/fpsimd.h"
  - "uts/aarch64/switch.S"
  - "uts/aarch64/trap.c"
  - "uts/aarch64/thread.c"
  - "uts/aarch64/vectors.S"
  - "uts/virt/boot.S"
  - "uts/os/proc/signal.c"
  - "lib/libc/aarch64/setjmp.S"
---

# ADR-0002: User FP/SIMD state is allocated on first use

## Context

Running a model needs floating point and NEON in user programs.  Today
nothing can use them: kernel, libc and commands are all compiled with
`-mgeneral-regs-only`, `context_switch` saves only integer registers, and
the kernel never writes `CPACR_EL1` or `CPTR_EL2`.  Their reset values are
not something to rely on, and UEFI may hand them over in a different state
than `-kernel` boot does.

If FP were simply switched on, two programs using it would corrupt each
other's registers at the first context switch.

The state is 32 128-bit registers plus FPSR and FPCR: 520 bytes, 528 with
alignment.  Most kappara threads will never use it.

## Decision

1. **The kernel stays integer-only.**  It keeps `-mgeneral-regs-only`, so
   traps, IRQs and syscalls never disturb a user's FP registers and
   `KERNEL_ENTRY` / `KERNEL_EXIT` do not change.
2. **Boot sets the controls explicitly**: FP access from EL0 traps
   (`CPACR_EL1.FPEN`), and EL2 does not trap it (`CPTR_EL2.TFP` clear) when
   the kernel was entered at EL2.
3. **First use allocates.**  An FP instruction from EL0 traps with exception
   class 0x07.  The kernel allocates a zeroed 528-byte save area on the
   kthread, enables access, and returns to the same instruction.  If the
   allocation fails, the thread gets a signal; the kernel does not panic.
4. **The switch saves eagerly for threads that have a save area.**  At the
   one `context_switch` call site: save the outgoing thread's registers if
   it has an area; then either load the incoming thread's and enable
   access, or disable access if it has none.
5. **State follows the thread.**  `fork` copies the area, a newly exec'd
   program starts with none, and thread reaping frees it.
6. **Signals preserve it.**  When the thread has an area, `sendsig` stores
   it in the user signal frame and `sigreturn` restores it.
7. **`setjmp` saves d8..d15** (slots 13..20 of `jmp_buf` are already
   reserved for this) before any FP-using program links against it.
8. FP is opted into per program.  Passing a `double` through varargs needs
   a libc `printf` built with FP, so `%f` is separate work.

## Consequences

- Threads that never touch FP pay one pointer test per switch.  FP threads
  pay a 528-byte save and load.
- State is in memory whenever a thread is not running, so a second core can
  pick the thread up without asking the first one for its registers.
- `struct kthread` gains a pointer.  Both places that allocate one zero it.
- Done means a new `cmd/test` case: two processes hold different values in
  all 32 registers across forced switches and across a signal handler, and
  both read back what they wrote.

## Alternatives

- **Save FP on every switch for every thread.**  Simplest code, but every
  shell, daemon and kernel thread pays for registers it never uses.
- **Fully lazy: leave the last user's registers live and swap on the next
  trap.**  Fewest saves on one core.  On two cores it needs cross-CPU
  flushes, exactly what the SMP work should not have to untangle.
- **Let the kernel use FP too.**  Every trap would then have to save it.
  No kernel code needs it.
