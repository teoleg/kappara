---
id: ADR-0021
title: "A program can take again what it gave back: addresses of mmap, stacks of threads"
status: accepted
date: 2026-12-27
paths:
  - "uts/os/user/user.c"
  - "include/kappara/proc/process.h"
---

# ADR-0021: A program can take again what it gave back: addresses of `mmap`, stacks of threads

## Context

- **`mmap`.** A program has 128 MB of addresses for memory from `mmap`. Every `mmap` takes the next
  ones, and the counter only goes up (`anon_next`, `uts/os/user/user.c`). `munmap` gives the pages
  back to kappara, but not the addresses. When a program has taken 128 MB in sum, `mmap` fails,
  however much it gave back. The kernel prints "mmap: ANON window exhausted".
  - Measured: `load mem` takes and gives back blocks of 256 KB. It has to start a new program for
    every 96 MB.
  - Who meets it: a program that runs long and takes memory for each piece of work. A Linux program
    is one: its `malloc` takes big blocks with `mmap`.
- **Threads.** A program has 31 places of 64 KB for the stacks of its threads, inside its 2 MB of
  stack. Their counter only goes up as well (`spawn_next`). So a program can start 31 threads in its
  life, not 31 at a time. Read in the code; `load cpu -j 31` passes, a 32nd was not tried.
  - The shell has the same counter: its command `spawn` works 24 times after a start, for all eight
    shells together.
- Read in the code while looking: a program's first thread has the top 64 KB of those 2 MB, and the
  next thread's stack begins right below. `docs/DEVELOP.md` says "The stack: 2 MB". That holds only
  for a program without threads, and nothing stands between two stacks.
- Where the answer comes from: `mmap` and `munmap` as kappara has them are from SunOS 4 (planned in
  4.2BSD), and System V Release 4 took them over. There the kernel picks free addresses, `munmap`
  can give back any part, and what is given back is free again.

## Decision

1. **kappara notes for each program which pages of the 128 MB are taken**: one bit for a page, 4 KB
   for a program, taken at its first `mmap`.
2. **`mmap` takes the lowest free stretch that is long enough. `munmap` makes the addresses free
   again**, also for a part of what was taken.
3. **When the memory itself is not there, `mmap` fails and the addresses stay free.** Today they are
   lost.
4. **A stack place is free again when its thread has ended.** 31 threads at one time, any number in
   a program's life. The same for the shell.
5. **The documents say the limits as they are**: 128 MB from `mmap` at one time; 31 threads at one
   time; a stack of 64 KB for every thread, also the first, once a program has threads.
6. `load mem` stays in one program.

Done means, measured:

- One program takes 256 KB with `mmap`, writes it and gives it back, 10000 times: 2.5 GB in sum.
  Each one succeeds, and the free memory is the same before and after.
- A program holds three blocks and gives back the middle one. The next `mmap` of that size gets the
  middle addresses.
- One program starts and ends 1000 threads one after the other. With 31 alive the 32nd answers -1;
  after one ended, a start works again.
- `load mem -t 30` passes in one program.
- `make test` passes whole, with new self-tests.

*Measured when it was built, in QEMU with 4 CPUs.  Two new self-tests, `test munmap` and
`test threads`, have these points and more.  On the kernel before (`c64223c`) both fail at their
first point: the block after the one that was given back is not at its addresses, and the 32nd
thread in a program's life is not started.  On the kernel with this change: 256 KB are taken,
written and given back 10000 times, each time at the same addresses, with 217852 KB free before
and 217852 after; the middle of three blocks comes back, in a child of `fork` too, and so do 16
pages out of a block of 64, while the rest keeps its bytes.  1000 threads start and end one
after the other, and as much memory is free after as before; 31 run at one time, each on a place
of its own; the 32nd answers -1; after one has ended, the next thread has its place.
`load mem -t 30` stays in one program: 517 blocks of 256 KB a second, 3.8 GB in sum, 216 MB free
before and after.  The shell's `spawn` works 30 times one after the other.  `make test` passes
whole, with 27 self-tests.*

## Consequences

- A program can run as long as it likes and take memory for each piece of work.
- 4 KB more for a program that uses `mmap`.
- An address that was given back names new memory soon. A program that still uses the old one gets
  other data and no fault. Unix has the same.
- `fork` copies the note with the program.
- *Found when it was built:* `munmap` refuses an address that is not the start of a page, as
  System V does (EINVAL there).  kappara took such an address before.  Now that an address is
  given out again, it has to be clear which pages a call means.
- *Found when it was built:* an `mmap` that asks for more memory than is free is refused before
  it takes a page.  One that runs out of memory on the way gives back what it took, and so does
  an `mmap` of a file that cannot be opened.
- *Found when it was built:* the child of a `fork` has one thread, on the stack of the thread
  that forked.  So a child of a program's first thread has all 31 places, and the child of
  another thread has 30.
- Not in this decision:
  - a page without access between two stacks, which would catch a stack that grows too far
  - more than 31 threads at one time
  - that every program takes its 2 MB of stack at the start, used or not
  - *Found when it was built, and not changed:* kappara makes the kernel stack of a thread only
    from memory that was never used (`pmm_alloc_run`).  After programs have once taken all the
    memory, it runs no more threads at one time than it had until then.  Seen with a first form
    of `test munmap` that took all memory once: after it, `test threads` could not start a
    second thread beside the first.  That is why the `mmap` above is refused early.
  - *Found when it was built, and not changed:* `mmap` of a file can sleep while it reads the
    file.  When another thread of the program gives the same addresses back with `munmap`
    meanwhile, the kernel goes on writing into pages that are free.  Read in the code, not
    tried.  It was so before this change.

## Alternatives

- **A bigger window.** One line. The fault comes later.
- **A list of free stretches**, as Research Unix kept free memory (`malloc` and `mfree` on the core
  map). Less memory for the note. Such a list has a fixed length, and when memory comes back in many
  small pieces it runs over; 4BSD then printed "rmap ovflo, lost".
- **The address space as a list of segments** (SunOS 4, System V Release 4). It is what shared
  memory and really mapped files need. kappara copies a file into the memory, so it would be much
  code without use today.
- **Stacks of threads from `mmap`, with a page without access below** (the thread library of SunOS
  5). No limit of 31, and a stack that grows too far is caught. More work, and no program needs it
  today.
