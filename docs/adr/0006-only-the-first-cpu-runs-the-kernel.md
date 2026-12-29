---
id: ADR-0006
title: Only the first CPU runs the kernel, the others run programs
status: accepted
date: 2026-12-25
paths:
  - "uts/os/proc/sched.c"
  - "include/kappara/proc/sched.h"
  - "uts/aarch64/trap.c"
  - "uts/aarch64/mmu.c"
  - "uts/virt/timer.c"
  - "uts/virt/ipi.c"
  - "uts/virt/telnetd.c"
  - "uts/os/io/*.c"
  - "uts/os/net/*.c"
  - "uts/os/fs/*.c"
---

# ADR-0006: Only the first CPU runs the kernel

## Context

The model of ADR-0005 needs several CPUs: about 104 s for an answer on one, 46 s on four.
Its work is calculation in user mode.  It asks the kernel for almost nothing meanwhile.

The kernel was written with four CPUs in mind, but only the scheduler, the memory allocators
and the wait queues have locks.  STREAMS queues, files, kfs, the buffers, TCP, `/proc` and
the terminals have none, and nothing had ever tested them on several CPUs.  With one CPU
there was a bug of this kind already: a system call could be interrupted by another one, and
two `mmap` calls got the same addresses.

## Decision

1. The first CPU runs the kernel.  The others run programs in user mode and nothing else.
2. A thread that makes a system call or faults on another CPU moves to the first one.
   A thread that an interrupt stopped in user mode may go on on any CPU.
3. A thread in the kernel is not interrupted by another thread.  It runs until it sleeps,
   yields or returns to user mode.
4. All ready threads wait in one queue.

This is how Unix first used a second processor (master and slave).  SVR4/MP and Solaris went
on to a lock for each structure, and that is what kappara leaves out here on purpose.

## Consequences

- Kernel code that does not sleep needs a lock only against interrupt handlers.
- A kernel thread must yield or sleep.  A loop that waits for another thread hangs the kernel.
- Programs that mostly make system calls get no faster with more CPUs.
- Each system call on another CPU costs a move: an interrupt and two switches.  A program
  that wants speed calculates for long and calls rarely.
- A page or code that goes away must go away on all CPUs (`tlbi ...is`, `ic ialluis`).

## Alternatives

- **A lock for each data structure**, all CPUs equal.  Months of work and bugs that are hard to
  find, and the model would not be faster for it.
- **One big lock around the kernel.**  Equal CPUs, but they wait for the lock by spinning, and
  it has to be released and taken again around each sleep.  The same speed for calculations.
