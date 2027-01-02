---
id: ADR-0063
title: Snapshot shows one file and its blocks
status: accepted
date: 2027-01-01
paths:
  - "include/kappara/fs/vfs.h"
  - "uts/os/fs/vfs.c"
  - "uts/os/fs/kfs.c"
  - "uts/os/fs/procfs.c"
  - "ios/app/FileView.h"
  - "ios/app/FileView.m"
  - "ios/app/FilesPage.m"
---

# ADR-0063: Snapshot shows one file and its blocks

## Context

The owner about 2.0.56: "ok better but i like blocks diagram too it just have to be adjust to align with defintions and
real connction bring back as additon tab in fliles?"  Then: "maybe not layer, but stack, then flow, then something", and
about the drawing: "what i see it snapshot view".

The old picture had two faults.  Above, a square was one block.  Below, on the disk of `/home`, it was 128, so nobody
could match them.  And superblock and bitmap vanished in the squares of the inodes.

## Decision

### 1. What one sees

- Files has three views: **Stack** (was Layers), **Flow** (was Calls) and **Snapshot** (new).  In the first two only
  the name changes.  One repair in Flow: "64 MB" lies on the edge of the disk there, so the disk gets a little higher.
- Snapshot shows one file, from its name to its blocks.  The boxes are those of Stack: VFS, kfs, buffers, driver, disk.
- kfs has three things on the disk for a file: **1** the directory with its name, **2** its inode, **3** its data.  The
  yellow number in a box leads to the next one: the directory says inode 6, the inode says block 263.
- The same 1, 2, 3 mark these blocks in the buffers and on the disk.  One square is one block, above and below.
- Bright: the block is in memory too.  A grey arrow: it is not.
- It is a still picture.  A tap on Snapshot takes a new one.  Nothing moves by the clock.
- Under it is the list of all files on disks.  A tap on a name or on a square chooses a file.  It stays chosen when the
  dashboard is closed and opened again.
- Superblock, bitmap, inodes and free blocks belong to no file.  After a tap on such a square a line says what it is:
  "Block 1 of vioblk0: bitmap. In buffer 52."

### 2. The words under the picture

| | Words |
|---|---|
| 1 | Directory /home has the name. It says: inode 6. |
| 2 | Inode 6 says: 11 bytes, and they are in block 263. |
| 3 | Block 263 has them. A copy is in buffer 4. |

- More blocks: "Inode 7 says: 9600 bytes, from block 15 on. Blocks 15 to 17 have them. All of them are in memory."
- Not in memory: "None of them is in memory."
- An empty file: "Inode 7 says: 0 bytes, so it has no block."
- The top directory of a disk: "VFS shows this directory of vioblk0 here."

All names and numbers come from the kernel.  The app has only the words of these sentences.

### 3. /proc/extents says it

It gets a fourth list, with a line for each file and directory on a disk.  Today nothing in kappara says which inode a
file has.

```
DISK     INODE  BLOCK    BYTES  FILE
vioblk0      1      2     4096  /home
vioblk0      6      2       11  /home/notes.txt
```

`BLOCK` is the block that has the inode.  V7's command `ncheck` prints such a list of numbers and names.

### 4. Two questions to the file system

```c
 struct file_ops {
-	long     (*size)    (struct inode *ino);
+	int      (*getattr) (struct inode *ino, struct vattr *vap);	/* System V: VOP_GETATTR */

+struct vattr {
+	uint64_t va_nodeid;		/* the number of the inode */
+	uint64_t va_size;		/* bytes */
+};

 struct vfsops {
+	uint64_t (*vfs_itod)(struct vfs *vfsp, uint64_t ino);	/* which block has this inode? */
```

kfs answers both from memory: `n->ino`, `n->d.size`, and its function `inode_block()`, which is there already.  `ls -l`
took the size from `size`.  Now it takes it from `getattr`, and prints the same as before.

### 5. What is different from System V and from the owner's book

| System V | kappara |
|---|---|
| `getattr` is told who asks and what is wanted, out of 15 things. | It is not told that, because kappara has no users.  It fills in the two things that somebody needs. |
| `itod` is inside the file system.  In V7 it is a macro, "inumber to disk address". | It is in the table of functions, so that `/proc` can ask.  That is our own, like `vfs_area`. |
| To open a file, directory and inode are read through the buffers, unless a cache has them. | kfs has read them all when it mounted the disk.  So the picture shows how the disk is put together, and not what `open()` does. |
| An inode of UFS has direct and indirect blocks. | One of kfs has up to 12 extents, and no indirect block. |

Sources, all three read: [Solaris, sys/vnode.h](https://www.tuhs.org/cgi-bin/utree.pl?file=OpenSolaris_b135/uts/common/sys/vnode.h),
[V7, param.h](https://www.tuhs.org/cgi-bin/utree.pl?file=V7/usr/sys/h/param.h),
[V7, ncheck](https://www.tuhs.org/cgi-bin/utree.pl?file=V7/usr/man/man1/ncheck.1m).

### 6. Limits, and what does not come back

- Of a disk at most 8 rows of 16 blocks are drawn: so `ramdisk0` is seen whole.  Of a bigger one the rows with a marked
  block are drawn, and `· · ·` stands for the others.
- The list has room for 128 files, and says how many more there are.
- `/etc` is a directory of `vioblk0` that VFS shows at another place.  The picture says that, but not where its name is
  on the disk.
- The white edge "used in the last second" and the counts of the last second do not come back.  `/proc/buf` has the
  counts, and Stack shows what each disk reads and writes.

### 7. New words in the manual

`man phone`, where it says "Calls" it says "Flow", and then:

> Snapshot, the third view, shows one file and its blocks. 1 is the directory that has its name, 2 its inode, 3 its
> data. The same number marks the block in the buffers and on the disk. Bright: it is in memory too. Tap on a name in
> the list or on a square to see another file, and on Snapshot to look again. cat /proc/buf and cat /proc/extents print
> the same.

`man filesystem`:

> cat /proc/extents shows the inode of each file, the blocks it has, and which blocks are free.

## Files

| What | Files |
|---|---|
| kernel | `include/kappara/fs/vfs.h`, `uts/os/fs/kfs.c`, `uts/os/fs/vfs.c`, `uts/os/fs/procfs.c` |
| the app, new | `ios/app/FileView.h`, `FileView.m` |
| the app, changed | `ios/app/FilesPage.m`, `Machine.h`, `Machine.m`, `status.h`, `status.c`, `Parts.h`, `Parts.m`, `CallView.h`, `CallView.m`, `Dashboard.h`, `Dashboard.m`, a comment in `main.m`, `ios/release` (57) |
| checks | `tools/test-status.c`, `tools/check-screens.py`, `tools/test-app.sh` |
| texts | `docs/PROCFS.md`, `docs/ARCHITECTURE.md`, `docs/APP.md`, `man/phone.txt`, `man/filesystem.txt`, `docs/ADR.md`, this ADR and its link, and one line each in ADR-0056, 0057, 0059 and 0062 |

## Tests

No new one is written.  The existing ones learn the new list and the new view.

Before the version is sent:

1. The changed files are compiled, and a kernel is linked with the AI part of 2.0.56.  Seconds.  It shows that kappara
   compiles, and the next three use it.  Gemma reads the new texts at GitHub, where the version is built, and not here too:
   the owner, 2027-01-01, "what i asked stop bulding same thing twice".
2. `make check-kfs`, about 15 seconds.  It runs `kfs.c` on the PC with disks that stop at any moment.  It shows that kfs
   still works.
3. `make check-status`, with that kernel, about 45 seconds.  The app's reader reads the lists of the running kernel.  It shows that each
   file has as many blocks as its bytes need, and that 1, 2 and 3 are on the blocks that the kernel named.
4. One start in the app's machine, under a minute: `ls -l /home`, `touch /home/new`, `cat /proc/extents`,
   `echo /home/new hello`, `cat /proc/extents`.  It shows an inode without a block, then 6 bytes and one block, and that
   `ls -l` prints what it printed before.

After the push GitHub's Mac opens the view, compares each word with `/proc/buf` and `/proc/extents`, and takes a
picture.  The phone does not wait for it.

The owner checks on the phone, in Files, Snapshot:

1. Right after a start: `cat /etc/TIMEZONE`, then a tap on that name in the list.  1, 2 and 3 are bright.
2. `load -t 5 fs read`, then again: 1 and 3 are dark.  Other blocks have taken their buffers.
3. `cat /etc/TIMEZONE`, then again: 3 is bright, and 1 stays dark.  kappara has the names in memory and does not read the
   directory a second time.
4. `touch /home/new`, then a tap on it: an inode, and no block.  `echo /home/new hello`, then again: 6 bytes, one block.

## Consequences

- Reading and writing files costs nothing more.  kappara is asked when somebody taps, and not once a second.
- `/proc/extents` gets longer by a line for each file.

## When it was built

- Two files that the list does not have asked for the old `size` too: `uts/os/user/user.c`, for the files inside the
  kernel, and `tools/test-kfs.c`.  And a comment in `ios/app/Pages.h` said that a screen has two views at most.
- kappara's command for a long list is `ll`.  This text calls it `ls -l`.
- What the drawing did not have:
  - `· · ·` stands at the end too when the disk goes on there.
  - A tap on a square without a file puts a white edge around this block, above and below, and the line about it has the
    same edge.
  - After a tap on a name in the list the page goes back to its top, where the picture is.
  - When the lists of kappara cannot be read, a card says so, and what one can do.
- Words for what section 2 does not name:
  - "Block 264 has it. It is not in memory." and "Blocks 4 and 5 have them. 1 of them is in memory."
  - "Inode 8 says: 9000 bytes, in 2 pieces. The first one begins at block 260." and "3 blocks have them."
  - After a tap: "Buffer 11 is still empty." and "Buffer 0 has block 55 of ram. That disk is not mounted."
- `/proc/layers` does not list a disk that has only directories.  Its boxes get the names of another disk, and the driver
  is the one that `/proc/extents` says.
