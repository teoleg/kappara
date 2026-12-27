---
id: ADR-0021
title: "A program can take again what it gave back: addresses of mmap, stacks of threads"
status: accepted
date: 2026-12-27
built: no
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

## Consequences

- A program can run as long as it likes and take memory for each piece of work.
- 4 KB more for a program that uses `mmap`.
- An address that was given back names new memory soon. A program that still uses the old one gets
  other data and no fault. Unix has the same.
- `fork` copies the note with the program.
- Not in this decision:
  - a page without access between two stacks, which would catch a stack that grows too far
  - more than 31 threads at one time
  - that every program takes its 2 MB of stack at the start, used or not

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
