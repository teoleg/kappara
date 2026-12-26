---
id: ADR-0009
title: A signal reaches a program at the next clock interrupt
status: accepted
date: 2026-12-26
built: no
paths:
  - "uts/os/proc/signal.c"
  - "uts/aarch64/trap.c"
  - "uts/os/proc/sched.c"
---

# ADR-0009: A signal reaches a program at the next clock interrupt

## Context

The kernel looks for signals only when a program comes back from a system call or a fault.  A program
that only computes makes neither.  Ctrl-C and even `kill 12 9` do nothing to it, and the only way
out is to restart kappara.

With ADR-0006 such a program can run on any CPU, while only the first one may run the code that
delivers a signal.

## Decision

1. **Going back to user mode after an interrupt is a place where signals are delivered**, as after a
   system call.  SVR4 does the same.
2. **Without a signal nothing changes**: one look at `sig_pending`, on whichever CPU it is.
3. **With one, the thread first moves to the first CPU** (`sched_enter_kernel`), as for a system
   call.  There `check_signals` runs.  Then it may go on anywhere (`sched_leave_kernel`).
4. **Only an interrupt that came from user mode counts.**  A thread interrupted in the kernel gets its
   signal when it leaves the kernel, as today.

## Consequences

- Ctrl-C and `kill` work within about 10 ms, the time between two clock interrupts, plus the wait
  for the first CPU.
- A handler can now start between any two instructions of a program.  The signal frame already saves all
  registers, also those for floating point and SVE.
- `man signals` and `man kill` lose their warning.
- `kill` still means one thread.  Ctrl-C reaches all threads of the program in front.

## Alternatives

- **Only SIGKILL.**  Smaller, but Ctrl-C is what people press.
- **Send an interrupt to the CPU at once** (Solaris does).  Faster than 10 ms, which nobody would notice.
