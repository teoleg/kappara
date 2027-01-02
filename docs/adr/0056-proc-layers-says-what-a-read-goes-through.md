---
id: ADR-0056
title: /proc/layers says what a read goes through
status: accepted
date: 2027-01-01
paths:
  - "uts/os/fs/vfs.c"
  - "uts/os/fs/kfs.c"
  - "uts/os/fs/procfs.c"
  - "include/kappara/fs/vfs.h"
  - "ios/app/FilesPage.m"
  - "ios/app/LayersView.*"
  - "ios/app/StreamsView.*"
---

# ADR-0056: /proc/layers says what a read goes through

*Changed on 2027-01-01 by [ADR-0063](0063-snapshot-shows-one-file-and-its-blocks.md): the view with this
picture is called Stack.*

## Context

The owner: "whwre is vfs to kfs link and driver ?", "i like 2 views steeams like view", "has to be generic".
This is part 3 of ADR-0054.

The kernel knows every step from `read()` down to the disk.  No file in `/proc` says them.  So kappara says
them first, and the app draws only what it reads there.

## Decision

### 1. A new file, /proc/layers

```
9 files in /home /etc
VFS       sys_read_impl     sys_write_impl
kfs       regfile_read      regfile_write
buffers   bread             bwrite
vioblk    vioblk_strategy   vioblk_strategy
vioblk0   65536 KB

616 files in /bin /etc /lib /usr
VFS       sys_read_impl     sys_write_impl
kernel    blob_read         -
```

It has such a part for each kind of file, five today.  Files of one kind have the same functions and the same
disk.  The second word of a line is the function that reads, the third the one that writes.  A disk without
any file has no part there.

The names come from the tables that the kernel itself works with:

```c
layer("VFS", sys_read_impl, sys_write_impl);
layer(v ? vfssw[v->vfs_fstype].vsw_name : ops->name, ops->read, ops->write);
if (v || i->i_type == INODE_BLOCKDEV)	/* every disk is behind the buffers */
	layer("buffers", bread, bwrite);
if (v) {
	struct bdev_entry *e = bdev_lookup(MAJOR(v->vfs_bdev->bd_dev));
	layer(e->name, e->d_strategy, e->d_strategy);
}
```

### 2. Each file knows its file system

This is System V's `v_vfsp`.

```c
 struct inode {
+	struct vfs *i_vfsp;	/* the file system it is in, or NULL */

 /* vfs.c: a new file is where its directory is */
+	inode->i_vfsp = parent ? parent->d_inode->i_vfsp : NULL;
 /* vfs.c, vfs_mount, before the files of the disk are shown; NULL again if that fails */
+	dir->d_inode->i_vfsp = v;
 /* kfs.c, kfs_show_as: /etc is on the disk of /home */
+	place->d_inode->i_vfsp = top->i_vfsp;
```

### 3. Files in no file system get a name too

```c
 struct file_ops {
+	const char *name;
```

| Name | Which files |
|---|---|
| `blkdev` | the disks in `/dev` |
| `kernel` | files inside the kernel: `/bin`, `/lib`, `/usr/src`, the manual |
| `STREAMS` | all other devices, and `/proc` |

### 4. The picture

- It stands on top of the tab Files and is drawn like Streams.  The disks stay under it.
- Kinds that share a layer share its box.
- Where the kernel has no function that writes, no arrow goes down.
- The disks in `/dev` have different drivers, so their way ends at the buffers.
- The app asks once a second, only while Files is on the screen.
- It has room for 7 kinds.  If kappara has more one day, it says how many are missing.

### 5. New words in the manual

`man phone`:

> At the top it draws what a read goes through, for each kind of file: VFS, the file system, the buffers,
> the driver and the disk. Under each name stands the function of the kernel that reads there. cat
> /proc/layers prints the same.

`man filesystem`:

> cat /proc/layers shows for each kind of file what a read and a write go through.

`man procfs`: `layers` comes into the list of files.

### 6. What differs from System V

- System V has no such file.  The layout is our own.
- There, `/proc` and the device files are file systems of their own.  Here they are not.  So their name
  stands in their table of functions.  That field is our own.

Source, so far only from a web search:
[struct vnode with v_vfsp](https://www.fsl.cs.stonybrook.edu/docs/zadok-thesis-proposal/node80.html).

*When it was built: that page could not be read from here.  BSD's manual page `vnode(9)` was read.  It has the
same field as `v_mount`, "the file system which owns the vnode".*

*The kinds stand in `/proc/layers` in the order in which the kernel finds them, so a new file can change that
order.  The app sorts them, and its picture stays as it is.*

*2.0.50 never went out.  A function in `LayersView.m` was called `wide`, and Apple's headers have a type with
that name, so the app did not compile.  The first version with this picture is 2.0.51.*

## Files

| What | Files |
|---|---|
| kernel | `include/kappara/fs/vfs.h`, `uts/os/fs/vfs.c`, `uts/os/fs/kfs.c`, `uts/os/fs/procfs.c`, `uts/os/user/user.c`, `uts/os/io/stream_head.c`, `include/kappara/io/cdevsw.h` (number 38) |
| the app | `ios/app/LayersView.h`, `LayersView.m` (new), `StreamsView.h`, `StreamsView.m` (both use its boxes and arrows), `FilesPage.m`, `Machine.h`, `Machine.m`, `status.h`, `status.c`, `ios/release` (50) |
| checks | `tools/test-status.c`, `tools/check-screens.py` |
| texts | `docs/PROCFS.md`, `docs/ARCHITECTURE.md`, `docs/APP.md`, `man/phone.txt`, `man/filesystem.txt`, `man/procfs.txt`, `docs/ADR.md`, this ADR and its link |

## Tests

No new one is written.  The two existing checks learn the new file.

Before the version is sent:

1. `make MODEL=none`, about 15 seconds.  It shows that kappara compiles.
2. `make MODEL=none check-status`, about 40 seconds.  The app's own reader reads the text from the running
   kernel.  It shows that the phone will draw the right boxes.
3. One start in the app's machine with a new disk, under a minute: `cat /proc/layers`, `touch /home/new`, and
   the file again.  It shows the five kinds, and one file more in `/home`.

GitHub's usual tests run after the push.  The phone does not wait for them.

The owner checks on the phone:

1. Files has the picture, and `cat /proc/layers` the same names.
2. `touch /home/new`: a second later `/home` has one file more.
3. `grep regfile_read /usr/src/uts/os/fs/kfs.c`: the name in the box is a real function.

## Consequences

- A read and a write go the same way as today and get no slower.  Only when somebody reads the new file, the
  kernel walks over its tree of names, about 700 files.
- AWS shows its own driver there, without another change.
- The words "in memory" under a disk are still the app's own.  They go in part 5.
