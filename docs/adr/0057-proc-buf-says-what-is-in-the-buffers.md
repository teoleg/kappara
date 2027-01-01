---
id: ADR-0057
title: /proc/buf says what is in the 64 buffers
status: accepted
date: 2027-01-01
paths:
  - "uts/os/io/buf.c"
  - "include/kappara/fs/buf.h"
  - "include/kappara/fs/vfs.h"
  - "uts/os/fs/kfs.c"
  - "uts/os/fs/procfs.c"
---

# ADR-0057: /proc/buf says what is in the 64 buffers

*Changed on 2027-01-01 by [ADR-0062](0062-calls-shows-one-read-from-top-to-bottom-and-back.md): the app does not draw
the 64 squares any more.  `/proc/buf` stays.  [ADR-0063](0063-snapshot-shows-one-file-and-its-blocks.md) brings
them back in the view Snapshot, without the counts.*

## Context

The owner: "i like 2 views steeams like view and then yur block relation but has to be generic", "did u
inclue your blocks view as well?".  This is part 4 of ADR-0054.

The kernel keeps the last 64 blocks of its disks in memory.  Nobody can see which blocks these are, whose they
are, and how often they save a way to the disk.

## Decision

### 1. A new file, /proc/buf

The numbers are an example.

```
LREAD   51234   blocks asked for
BREAD     412   of them came from a disk
BWRITE   1144   blocks written to a disk

KIND        BUFFERS
file             47
directory         6
inodes            5
bitmap            2
superblock        1
free              3
-                 0

BUF  DISK      BLOCK  USES  KIND
  0  vioblk0     310    17  file /home/notes.txt
  1  ramdisk0      2   143  inodes
```

`free`: the file is gone, its block is still in memory.  `-`: the disk is not mounted, or the buffer is still
empty.

### 2. Counting

```c
 struct buf *getblk(dev_t dev, uint64_t blkno)
+	bp->b_uses++;		/* of this buffer, since this block is in it */

 struct buf *bread(dev_t dev, uint64_t blkno)
+	lread++;		/* of all */
 	if (bp->b_flags & B_VALID) return bp;	/* it is here */
```

What comes from a disk and goes to it is counted today already.  I expect about 7 more machine instructions
for each block.  To copy that block to the program takes 768.

### 3. What is in a block

Nothing is noted while kappara works.  Only when somebody reads `/proc/buf`, the kernel asks the file system
two questions:

```c
 struct file_ops {	/* where on the disk is block lbn of this file, and how many follow in one piece? */
+	int (*bmap)(struct inode *, uint64_t lbn, uint64_t *bn, uint64_t *run);

 struct vfsops {	/* what is a block that is in no file? */
+	const char *const *vfs_areas;
+	const char *(*vfs_area)(struct vfs *, uint64_t bn);
```

kfs answers both from memory, without the disk.  The words `inodes`, `bitmap`, `superblock` and `free` are its
own.  Another type of file system would bring other words, and the app would show those.

### 4. The picture

- The tab Files gets a switch: Layers, Blocks.
- One square is one buffer.  Its colour is its kind, in the order of the table above.  The app knows none of
  the words.
- A white edge: used in the last second.
- "found here": 1 - BREAD / LREAD in the last second.
- A tap on a square shows its file, its disk, the number of the block, and how often it was asked for.
- The app asks once a second, only while Blocks is on the screen.

The maps of the disks follow in part 5, Play in part 6.

### 5. New words in the manual

`man phone`:

> The switch at the top leads to Blocks: one square for each of the 64 blocks that the kernel keeps in
> memory. The colour says what a block is for. A white edge: it was used in the last second. Tap on a square
> to see its file. cat /proc/buf prints the same.

`man filesystem`:

> cat /proc/buf shows which blocks these are. To see them work: load fs read reads files that are too big for
> the 64 blocks, so everything comes from the disk. load -j 1 -s 512 fs read reads a file that fits.

`man procfs`: `buf` comes into the list of files.

### 6. What differs from System V

- LREAD, BREAD and BWRITE are names of its command `sar -b`.  LWRITE is left out: kfs writes a block at once,
  so it would be the same as BWRITE.
- Its debugger `crash` shows the buffers with BUF, MAJ, MIN, BLOCK and FLAGS.  Here the disk's name stands
  there.  FLAGS is left out: when the file is read, no buffer is at work.
- `bmap` is from BSD.  Left out: the disk, which we know already, and the blocks before this one.
- `vfs_area` is our own.  I found no Unix that has it.

Sources, so far only from web searches: [sar -b](https://docs.oracle.com/cd/E19683-01/817-1758/spmonitor-9/index.html),
[crash](https://typewritten.org/Manual/Atari/SystemV/ue12/man1m/crash.html),
[its columns](https://infania.net/misc/rs6000-tl1/manuals/adoclib/aixprggd/kernextc/crashcmd.html),
[bmap](https://manpages.ubuntu.com/manpages/jammy/man9/VOP_BMAP.9freebsd.html).

*When it was built:*

- *FreeBSD's manual page `VOP_BMAP(9)` was read.  `bn` and `run` are its `bnp` and `runp`.*
- *Counting takes 8 more machine instructions for each block, not 7.  Reading files is as fast as before, in the
  app's machine on a PC: `load fs read` 104 MB/s before and 114 after, with `-j 1 -s 512` 61 and 61.*
- *Of a disk that is not mounted, `/proc/buf` shows the name of its driver.*
- *Three files more than in the list have the numbers of the app's screens, and there is one screen more now:
  `ios/app/Dashboard.m`, `ios/app/Dashboard.h` and `tools/test-app.sh`.*
- *The version is 2.0.52, because Layers went out as 2.0.51 (ADR-0056).*
- *`test all` failed in 2.0.52: the self-test `mknod` took 39 as its example of a number that no driver has, and
  `/proc/buf` has that number.  The owner said yes to taking that line out of `cmd/test.c`, in 2.0.53.  The line
  before it checks the same with the number 0.*

## Files

| What | Files |
|---|---|
| kernel | `include/kappara/fs/buf.h`, `uts/os/io/buf.c`, `include/kappara/fs/vfs.h`, `uts/os/fs/kfs.c`, `uts/os/fs/procfs.c`, `include/kappara/io/cdevsw.h` (number 39) |
| the app | `ios/app/BlocksView.h`, `BlocksView.m` (new), `FilesPage.m`, `Machine.h`, `Machine.m`, `status.h`, `status.c`, `ios/release` (51) |
| checks | `tools/test-status.c`, `tools/check-screens.py` |
| texts | `docs/PROCFS.md`, `docs/ARCHITECTURE.md`, `docs/APP.md`, `man/phone.txt`, `man/filesystem.txt`, `man/procfs.txt`, `docs/ADR.md`, this ADR and its link |

## Tests

No new one is written.  The two existing checks learn the new file.

Before the version is sent:

1. `make MODEL=none`, about 15 seconds.  It shows that kappara compiles.
2. The machine instructions of `getblk` and `bread` are counted before and after, 1 second.  It shows the
   price of counting.
3. `make MODEL=none check-kfs`, about 15 seconds.  It runs `kfs.c` on the PC with disks that stop at any
   moment.  It shows that kfs still works.
4. `make MODEL=none check-status`, about 40 seconds.  It shows that the app reads the new file right.
5. Two starts in the app's machine, the version before and this one, about a minute and a half together.
   `load fs read` in both shows the speed before and after.  In the new one a file in `/home` is read twice:
   `/proc/buf` has its name, and the second time nothing comes from the disk.

GitHub's usual tests run after the push.  The phone does not wait for them.

The owner checks on the phone, in Files, Blocks:

1. `load -t 60 fs read &`: its files have 1024 blocks.  Almost nothing is found in 64 buffers, and the disk
   works all the time.
2. `load -t 60 -j 1 -s 512 fs read &`: this file has 32 blocks.  Almost everything is found, and the disk
   rests.
3. A tap on a square, and `cat /proc/buf`: the same file and the same block.

## Consequences

- It needs `i_vfsp` from ADR-0056, so that one is built first.
- While somebody looks, the kernel walks once a second over the files that are on a disk.  Else it does not.
- Part 5, the map of each disk, can ask the same two questions.
