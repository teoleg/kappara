---
id: ADR-0004
title: SVE state is allocated on a thread's first SVE instruction, beside its FP state
status: proposed
date: 2026-12-24
paths:
  - "uts/aarch64/fpsimd.c"
  - "uts/aarch64/fpsimd_asm.S"
  - "include/kappara/arch/fpsimd.h"
  - "uts/aarch64/trap.c"
  - "uts/virt/boot.S"
  - "uts/os/proc/signal.c"
  - "cmd/maths.h"
  - "tools/make-utm.py"
---

# ADR-0004: SVE state is allocated on first use

## Context

The next model has 360 million weights, 16 times as many as the one in
`tellme`, and has to run on a phone.  UTM SE interprets every instruction, so
time goes by the number of instructions, not by the work each one does.
kappara's inner loop multiplies 16 weights per instruction (NEON SDOT).

SVE vectors can be up to 2048 bits wide, 256 weights per instruction, and QEMU's
`max` CPU has them.  A prototype, in a QEMU that interprets like UTM SE does, on
a PC, with the matrix shapes of the 360M model:

| Matrix | NEON | SVE |
|--------|------|-----|
| 2560 x 960 | 47 M weights/s | 234 M weights/s |
| 960 x 2560 | 46 | 263 |
| 960 x 960 | 45 | 280 |
| 320 x 960 | 43 | 151 |

The results were identical.  `tellme` gained only about a fifth, because its
matrices are small.

ADR-0002 says how FP state is kept, and that no feature with registers of its
own may be offered to programs before the kernel saves them.  SVE state is
8752 bytes at 2048 bits, 16 times the FP state: z0..z31 (whose low 128 bits are
v0..v31), p0..p15 and FFR.

## Decision

ADR-0002 stays as it is.  SVE is a second step on top of it:

1. **The first SVE instruction allocates.**  SVE access from EL0 traps
   (`CPACR_EL1.ZEN`, exception class 0x19) until then.  The kernel allocates two
   pages for z0..z31 and a small block for p0..p15 and FFR, keeps the thread's
   v0..v31, zeroes the rest, and returns to the same instruction.  If memory
   is short, the thread gets a signal.
2. **A thread with SVE state also has FP state**, which holds FPSR and FPCR.
   The switch saves and loads both, for threads that have them.
3. **Fork copies it, exec starts without it, reaping frees it, signals
   preserve it**, as with FP state.  The signal frame grows by 8736 bytes for
   these threads only.
4. **Every thread gets the widest vectors the CPU has, up to 2048 bits.**
   There is no call to choose a length.
5. **Programs learn of SVE from `AT_HWCAP`**, Linux's bit 22, and keep a NEON
   path.  EL2 stops trapping SVE when the kernel was entered there.
6. **The iPhone bundle asks for the `max` CPU** instead of `cortex-a76`.

## Consequences

- Threads without SVE pay one more pointer test per switch.  A thread with it
  pays about 9 KB of saving and loading, 100 times per second at most
  when something else wants the CPU.
- Without SVE, on Graviton2 or another QEMU CPU, everything runs as today.
- Whether UTM SE on an iPhone gains as much has to be measured there.
  If `max` does not start there, the bundle goes back to `cortex-a76`.
- Linux-ABI programs that look for SVE will find it.  Linux's `prctl` calls for
  the vector length are not there.
- Done means a new `cmd/test` case: two processes hold different values in all z
  and p registers across forced switches, fork and a signal handler.

## Alternatives

- **512 or 1024 bits.**  Less state, but 3.6 and 5.9 times NEON in a bare
  loop, where 2048 bits gave 8.5.
- **SME**, whose one instruction multiplies whole blocks.  It helps only with
  many inputs at once, which is reading the question and not writing the answer,
  and its state is 64 KB more.
- **Let the kernel multiply matrices for programs.**  No state to switch, but
  the kernel would run a model's inner loop, and ADR-0002 keeps it integer-only.
- **More cores.**  Useful as well, and independent of this.  UTM SE would have
  to run them in parallel, which it does not promise.
