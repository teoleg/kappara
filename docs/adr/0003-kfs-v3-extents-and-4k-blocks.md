---
id: ADR-0003
title: kfs v3 stores files as extents of 4 KB blocks and never formats an unknown disk
status: accepted
date: 2026-12-26
paths:
  - "uts/os/fs/kfs.c"
  - "include/kappara/fs/kfs.h"
  - "uts/os/io/buf.c"
  - "include/kappara/fs/buf.h"
  - "uts/virt/nvme.c"
  - "uts/os/fs/ramdisk.c"
  - "uts/os/user/user.c"
---

# ADR-0003: kfs v3 stores files as extents of 4 KB blocks

## Context

A small language model is a 15-60 MB file.  kfs v2 cannot hold one:

- Every file gets exactly 64 blocks of 512 bytes, so 32 KB at most, and a
  one-byte file still costs 32 KB.
- The free-block bitmap is one 512-byte block, so only the first 4096
  blocks (2 MB) of any disk are usable.
- A directory is one block: 26 names of at most 10 characters.
- Every read is one 512-byte NVMe command, polled to completion.  A 60 MB
  file is about 120,000 round trips.

There is also a data-loss hazard.  When mounting `/home` fails for any
reason, `exec_space_init` formats the disk and tries again.  A disk holding
another filesystem, or a future kfs version, is erased at boot.

## Decision

1. **The block size is 4 KB**, for the filesystem and for buffer-cache
   slots.  One block is one page-aligned NVMe command (PRP1 only).
2. **Files have on-disk inodes** in a fixed table sized at format time.  An
   inode is 128 bytes: type, link count, 64-bit size and 12 extents of
   (start block, block count).
3. **Files grow by extent.**  A write past the end first tries to lengthen
   the last extent in place, and otherwise adds one.  When all 12 are used
   the write fails with "no space"; there are no indirect extents.
4. **The bitmap spans as many blocks as the disk needs** (one per 128 MB).
   The superblock records the block count, and where the bitmap, inode
   table and data begin.  kappara uses at most 64 GB of a disk (512 blocks of bitmap).
5. **Directories are ordinary files** of 32-byte entries: a 4-byte inode
   number and a name of up to 27 characters.  They grow like files.
   *2026-12-30: the highest bit of the number marks a name that goes, because the file gets another
   one (ADR-0035).*
6. **Boot formats only a blank disk**, meaning the first 64 KB of the
   `/home` area is all zeros.  A valid kfs is mounted.  Anything else is
   left untouched, `/home` falls back to the ramdisk, and the console says
   why.  Reusing such a disk takes an explicit `mkfs` command.
7. **A v2 disk is converted when it is mounted**, with all its files.  The new filesystem is built behind
   the 2 MB that v2 uses, and the superblock is written last, in one sector.  Until then the disk is
   still a v2 disk, so nothing is lost when kappara stops in between.
   *The first text said that v2 disks are not converted.  The owner asked that the files in `/home`
   survive a new version.*
8. **Metadata is written before it is referenced**: bitmap, then inode,
   then directory entry.  A crash can leak blocks but not share them
   between two files.  Mounting takes leaked blocks back.  There is no journal.
   *2026-12-30: a flush between the steps keeps this order on a disk that would change it (ADR-0035).*
9. **Mounting first checks and does not write.**  A disk that contradicts itself is refused and not changed.

## Consequences

- The largest file is limited by the disk and by fragmentation, not by the
  format.  A model copied onto a fresh disk is normally one extent.
- Reading 60 MB takes about 15,000 commands instead of 120,000.  Reads of
  several blocks per command fit this layout and can come later.
- Small files cost 4 KB instead of 32 KB, so the `/usr/bin` ramdisk shrinks.
- The buffer cache grows from 32 KB to 256 KB of RAM at 64 slots.
- FTP upload, `ls` and exec must be checked for 32-bit sizes and for the
  10-character name limit.
- `make check-kfs` runs `kfs.c` on the PC, with a disk that stops after any of its writes.
- Done means: a 64 MB file uploaded over FTP reads back identical after a
  reboot, and a disk with foreign contents survives a boot unchanged.

## Alternatives

- **UFS-style direct and indirect blocks.**  The classic SVR4 answer, but a
  60 MB file needs thousands of pointers to describe one contiguous run.
  Extents have SVR4 pedigree too: VxFS shipped on it.
- **Raise the per-file block count.**  A few lines of change, but every
  file would reserve the size of the largest.
- **ext2.**  Readable from Linux, which is useful, but far more code and
  not this project's design lineage.
- **Load the model from a raw partition, with no filesystem.**  Fastest to
  build, but every model needs hand partitioning, and nothing else gains.
