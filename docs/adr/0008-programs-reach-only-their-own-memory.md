---
id: ADR-0008
title: A program reaches only its own memory, and a bad address never stops the kernel
status: accepted
date: 2026-12-26
paths:
  - "uts/os/core/uaccess.c"
  - "include/kappara/core/uaccess.h"
  - "uts/aarch64/trap.c"
  - "uts/aarch64/mmu.c"
  - "uts/os/proc/syscall.c"
  - "uts/os/fs/vfs.c"
  - "uts/os/io/stream_head.c"
---

# ADR-0008: A program reaches only its own memory

## Context

Checking the manual against the code on 2026-12-26 found three holes:

- `putmsg`, `getmsg` and Linux's `writev` use the addresses that a program gives them without a
  check.  A program can so read and overwrite the kernel.
- The check that the other calls make, `user_ptr_ok`, only compares an address with fixed ranges.
  An address in a range, but without memory behind it, faults in the kernel, and the kernel panics.
  Any program can stop the system that way by mistake.
- Each program's page table is a copy of the kernel's, with the 2 MB of the shells in it.  Every
  program can read and change the shells' memory.

## Decision

1. **All copies between a program and the kernel go through `copy_from_user`, `copy_to_user` and
   `strncpy_from_user`.**  No other kernel code follows a program's pointer.  That includes the
   structures inside a message (`strbuf`, `iovec`) and the buffers they point to.
2. **These functions survive a fault.**  Before the copy they note in the thread where to go on when
   it faults.  `trap_dispatch` looks there before it panics, and the system call returns -1.  This is
   `t_lofault` with `copyin` and `copyout` in SVR4.
3. **Only these functions may set that note**, and only around the copy itself, without a lock held.
   A fault anywhere else in the kernel is a bug in the kernel and still panics.
4. **A program's page table has no entry for the shells' memory.**  Only the shells, which run on the
   boot table, have it.
5. **A test in `cmd/test` gives each system call bad addresses**: of the kernel, of the shells, and in a
   hole.  Each has to return -1, and the system has to go on.

## Consequences

- A mistake in a program ends at most that program.  `man syscalls`, `man memory` and `man crash` say so
  again.
- New system calls have one rule to follow.
- The shells still share their memory with each other.  They are one program from us.
- The copy in `read` and `write` changes in about ten places (streams, kfs, disks, files in the kernel).
  Its speed has to be measured before and after.
  *Measured when it was built, in QEMU: reading 16 KB takes 5.6 instead of 9.6 microseconds, because the new
  copy moves 64 bytes at a time.  The smallest calls take 1 to 3% longer.*
- All windows for programs start empty in their page table, not only the one of the shells.  Else the kernel's copy
  would find the kernel's own mapping of a device in a hole, and not fault.

## Alternatives

- **Look into the page table before each call.**  Simple, but another thread of the program can give the
  memory back while the call sleeps, and then the kernel faults after all.
- **End the program instead of returning -1.**  Easier for the kernel, but SVR4 and POSIX return an
  error (EFAULT), and a library may rely on it.
- **A page table for each shell.**  Cleaner, but the shells start before there is a file system to load
  programs from.  Worth its own ADR if the shell becomes a program like the others.
