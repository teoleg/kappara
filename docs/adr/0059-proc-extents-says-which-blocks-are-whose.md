---
id: ADR-0059
title: /proc/extents says which blocks of a disk are whose
status: accepted
date: 2027-01-01
paths:
  - "include/kappara/fs/vfs.h"
  - "uts/os/fs/kfs.c"
  - "uts/os/fs/procfs.c"
---

# ADR-0059: /proc/extents says which blocks of a disk are whose

*Changed on 2027-01-01 by [ADR-0062](0062-calls-shows-one-read-from-top-to-bottom-and-back.md): the app does not draw
the maps of the disks any more.  `/proc/extents` stays.  [ADR-0063](0063-snapshot-shows-one-file-and-its-blocks.md)
gives it a fourth list, with the inode of each file, and draws the blocks around one file.*

## Context

The owner: "i like 2 views steeams like view and then yur block relation but has to be generic".  This is
part 5 of ADR-0054, the map of each disk.

`/proc/buf` says what is in the 64 buffers.  No file says what the other blocks of a disk are for.

## Decision

### 1. A new file, /proc/extents

An extent is a run of blocks side by side.  The numbers are an example.

```
DISK       BLOCKS  DRIVER
vioblk0     16384  5 vioblk
ramdisk0      128  3 ramdisk

DISK        BLOCK  COUNT  KIND
vioblk0         0      1  superblock
vioblk0         1      1  bitmap
vioblk0         2    256  inodes
vioblk0       258     14  file
vioblk0       272  16112  free

DISK        BLOCK  COUNT  KIND
vioblk0       258      1  directory /home
vioblk0       263      1  file /home/notes.txt
```

- The second list has every block of each disk, in order.
- The third list says whose the blocks in use are.
- Nothing is noted while kappara works.  The kernel asks the file systems when somebody reads the file, and
  they answer from memory.

### 2. One answer for a whole run

`vfs_area` from ADR-0057 answers for one block.  A disk of 64 MB has 16384.  Now it also says how many more of
the same kind follow, as `bmap` does for a file:

```c
 struct vfsops {
-	const char *(*vfs_area)(struct vfs *, uint64_t bn);
+	const char *(*vfs_area)(struct vfs *, uint64_t bn, uint64_t *run);
```

### 3. Its number is 40

The table of drivers ends at 39, so it grows:

```c
-#define CDEV_MAX		40
+#define CDEV_MAX		48
```

### 4. The picture

- Blocks gets a second card, Disks: for each mounted disk its driver, how full it is, and a map.
- The map has 128 fields of the same size: 128 blocks each on a disk of 64 MB, one block each on the ramdisk.
- The colour says what most of the blocks in use there are for.  An empty field: all of them are free.
- Bright: one of its blocks is also in a buffer.
- A tap on a buffer puts a ring around its field on the map.
- Left out: a tap on the map.  A field is 8 points wide, too small for a finger.
- The app asks once a second, only while Blocks is on the screen.

### 5. The app's last own words about disks go

```objc
-BOOL disk_in_memory(const struct status_disk *d) { return !strncmp(d->device, "ram", 3); }
```

It wrote "in memory" beside a disk whose name begins with `ram`.  The driver's name, `ramdisk`, says that now,
and it comes from the kernel.

### 6. New words in the manual

`man phone`:

> Under the buffers is a map of each disk, in 128 parts. The colour says what most of the blocks in use there
> are for. Bright: one of them is also in memory. cat /proc/extents prints where each file is.

`man filesystem`:

> cat /proc/extents shows which blocks each file has, and which are free.

`man procfs`: `extents` comes into the list of files.

### 7. What differs from System V

- It has no such file.  The layout is our own.
- Other Unix systems have a command for it.  AIX has `fileplace`, for one file.  The file system VxFS has
  `fsmap`, which lists the extents of files, and `fsvmap`, which lists the files on a volume.

Sources, so far only from web searches:
[fileplace](https://infania.net/misc/rs6000-tl1/manuals/adoclib/cmds/aixcmds2/fileplac.html),
[fsmap](https://sort.veritas.com/public/documents/sf/5.0/aix/manpages/vxfs/fsmap_1m.html),
[fsvmap](https://sort.veritas.com/public/documents/sf/5.0/aix/manpages/vxfs/fsvmap_1m.html).

*When it was built:*

- *These three pages could not be read from here.  What stands above about the three commands is only what the web
  searches said.*
- *The disks stand in the order in which they were mounted, so `ramdisk0` comes first.  The files stand in the order
  of the kernel's tree of names.*
- *In the second list the blocks of a directory are `file`.  The third list says which are of a directory, and on the
  map they have the colour of one, as in the buffers.*
- *2.0.53 did not reach Apple, because its server did not answer in time.  So 2.0.54 brings ADR-0058 too.*

## Files

| What | Files |
|---|---|
| kernel | `include/kappara/fs/vfs.h`, `uts/os/fs/kfs.c`, `uts/os/fs/procfs.c`, `include/kappara/io/cdevsw.h`, a comment in `uts/os/io/cdevsw.c` |
| the app | `ios/app/MapView.h`, `MapView.m` (new), `BlocksView.h`, `BlocksView.m`, `FilesPage.m`, `OverviewPage.m`, `Pages.h`, `Pages.m`, `Machine.h`, `Machine.m`, `status.h`, `status.c`, `ios/release` (54) |
| checks | `tools/test-status.c`, `tools/check-screens.py` |
| texts | `docs/PROCFS.md`, `docs/ARCHITECTURE.md`, `docs/APP.md`, `man/phone.txt`, `man/filesystem.txt`, `man/procfs.txt`, `docs/ADR.md`, this ADR and its link |

## Tests

No new one is written.  The two existing checks learn the new file.

Before the version is sent:

1. `make MODEL=none`, about 15 seconds.  It shows that kappara compiles.
2. `make MODEL=none check-kfs`, about 15 seconds.  It runs `kfs.c` on the PC with disks that stop at any
   moment.  It shows that kfs still works.
3. `make MODEL=none check-status`, about 40 seconds.  The list has each block of a disk once, and as many are
   free as `/proc/mounts` says.  It shows that the map is right.
4. One start in the app's machine with a new disk, under a minute: a file is made and removed, with
   `cat /proc/extents` before, between and after.  It shows that its block comes and goes.  Then `test mknod`,
   because a new number is taken.

GitHub's usual tests run after the push.  The phone does not wait for them.

The owner checks on the phone, in Files, Blocks:

1. `load -t 30 fs write &` writes four files of 1 MB.  About eight fields of vioblk0 get the colour of files.
   After half a minute they are empty again.
2. A tap on a buffer whose file is in `/home`: the ring on the map.
3. `grep home /proc/extents`: your files, each with its block.

## Consequences

- Reading and writing files costs nothing more than today.
- While somebody looks, the kernel goes over the files and the bitmap of each disk once a second.
- The text has a line for each file, so with 1000 files it takes about 50 KB of memory while it is read.
- The row "Programs" of the first drawing comes with part 6, Play.  kappara does not note yet who asked for a
  block.
