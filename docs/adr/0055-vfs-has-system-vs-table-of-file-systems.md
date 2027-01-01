---
id: ADR-0055
title: VFS has System V's table of file systems
status: accepted
date: 2027-01-01
paths:
  - "uts/os/fs/vfs.c"
  - "uts/os/fs/kfs.c"
  - "uts/os/fs/procfs.c"
  - "include/kappara/fs/vfs.h"
  - "include/kappara/fs/kfs.h"
  - "tools/test-kfs.c"
---

# ADR-0055: VFS has System V's table of file systems

## Context

The owner about the tab Files: "it has to be generic".  The app shows only names that kappara says.  But
kappara does not know its own file systems:

- the word `kfs` is fixed in the text of `/proc/mounts`
- the start calls `kfs_mount()` by its name
- only kfs knows what is mounted

System V has a table for this, `vfssw[]`, with a row for each type of file system, and a list of what is
mounted.  This is the second of the six parts of ADR-0054.  Only the kernel changes.

## Decision

### 1. The table

It is in `uts/os/fs/vfs.c`.  A new type of file system gets one line here:

```c
struct vfssw vfssw[] = {
	{ "kfs", kfs_init },
};
```

The structures have System V's names (`vfs.h`):

```c
struct vfssw {			/* a type of file system */
	const char    *vsw_name;
	int          (*vsw_init)(struct vfssw *, int);
	struct vfsops *vsw_vfsops;
};
struct vfsops {			/* what it can do */
	int (*vfs_mount)(struct vfs *, struct dentry *,
	                 struct block_device *);
	int (*vfs_statvfs)(struct vfs *, struct statvfs *);
};
struct vfs {			/* one that is mounted */
	struct vfs          *vfs_next;
	struct vfsops       *vfs_op;
	struct dentry       *vfs_vnodecovered;	/* where */
	int                  vfs_fstype;	/* its row */
	struct block_device *vfs_bdev;
	void                *vfs_data;
};
```

### 2. A disk is mounted through the table

```c
-	if (kfs_mount(ramdisk_get(), usrbin) < 0)
+	if (vfs_mount("kfs", ramdisk_get(), usrbin) < 0)
```

`vfs_mount` is new.  It looks for the name in the table and calls the function of that row.  `kfs_mount`
then does what it does today.  What is on a disk does not change.

### 3. /proc/mounts takes the name from the table

```c
-	pb_str(b, "  type kfs  ");
+	pb_str(b, "  type ");
+	pb_str(b, vfssw[v->vfs_fstype].vsw_name);
```

Its text stays the same.

### 4. A new file, /proc/vfssw

```
TYPE  MOUNTED  INIT      MOUNT      STATVFS
kfs         2  kfs_init  kfs_mount  kfs_statvfs
```

The functions have their names from the kernel's own symbol table, as in `/proc/intr`.  In System V one
sees this table with the function `vfssw` of the debugger `crash`.  How `crash` prints it is not known
here, so this layout is our own.

### 5. New words in the manual

`man filesystem`:

> The kernel has a table of the types of file systems, with the functions of each. It mounts a disk by the
> name of its type. Here there is one type, kfs: cat /proc/vfssw shows the table. SunOS and System V have
> this table too.

`man procfs`: `vfssw` comes into the list of files.

### 6. What differs from System V

- Its row also has flags.  Nothing in kappara would set one.
- It has more functions, for example to unmount and to sync.  Nobody would call them here yet: kappara
  mounts only when it starts, and writes at once.
- `struct statvfs` has more members.  kappara fills three: how big a block is, how many there are, how many
  are free.
- There, `/proc` and the device files are types of their own, and each file knows where it is mounted.  Here
  the files of `/proc` are devices, and VFS itself has the rest.  So the table has one row.  Part 3 shows
  those other kinds of files.

Sources, so far only from web searches: [the structures](https://www.tuhs.org/pipermail/tuhs/2017-January/009565.html),
[struct vfs](https://www.fsl.cs.stonybrook.edu/docs/zadok-thesis-proposal/node78.html),
[crash](http://uw714doc.xinuos.com/en/man/html.1M/crash.1M.html).

*When it was built: POSIX's manual page of `<sys/statvfs.h>` was read, and the three names and what they mean
are as it says.  System V's own pages could still not be read, although the owner opened the two sites: one
sends an incomplete certificate, and the other ends the connection.*

## Files

| What | Files |
|---|---|
| kernel | `uts/os/fs/vfs.c`, `uts/os/fs/kfs.c`, `uts/os/fs/procfs.c`, `uts/os/user/user.c`, `include/kappara/fs/vfs.h`, `include/kappara/fs/kfs.h`, `include/kappara/io/cdevsw.h` (number 37) |
| check | `tools/test-kfs.c` |
| the app | `ios/release` (49) |
| texts | `docs/PROCFS.md`, `docs/ARCHITECTURE.md`, `man/filesystem.txt`, `man/procfs.txt`, a comment in `cmd/mount.c`, `docs/ADR.md`, this ADR and its link |

## Tests

No new one is written.  `tools/test-kfs.c` calls `kfs_mount` and `kfs_space` in four places.  They get the
new form.

Before the version is sent:

1. `make MODEL=none`, about 15 seconds.  It shows that kappara compiles.
2. `make check-kfs`, about 15 seconds.  It runs `kfs.c` on the PC with disks that stop at any moment.  It
   shows that a good disk is still mounted and a damaged one refused.
3. One start in the app's machine with a new disk, under a minute, with `mount`, `cat /proc/vfssw` and
   `ll /home`.  It shows that both disks are mounted through the table.

GitHub's usual tests run after the push, also that of AWS.  The phone does not wait for them.

The owner checks on the phone:

1. `cat /proc/vfssw`: one row, kfs, 2 mounted.
2. `mount` and the tab Files: the same two disks as before.
3. `ll /home`: your files are all there.

## Consequences

- Reading and writing files goes the same way as today.  The table is used only at the start and for the two
  files in `/proc`, so nothing gets slower.
- AWS mounts its disk through the same table.  `uts/virt/nvme.c` is not touched.
- The tab Streams lists one driver more, because each file in `/proc` is one.
