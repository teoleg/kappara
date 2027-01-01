---
id: ADR-0061
title: Play shows the way of each block, from /proc/bio
status: superseded
date: 2027-01-01
paths:
  - "uts/os/io/buf.c"
  - "include/kappara/fs/buf.h"
  - "uts/os/fs/procfs.c"
  - "ios/app/PlayView.h"
  - "ios/app/PlayView.m"
  - "ios/app/FilesPage.m"
---

# ADR-0061: Play shows the way of each block, from /proc/bio

*Superseded on 2027-01-01 by [ADR-0062](0062-calls-shows-one-read-from-top-to-bottom-and-back.md).  The owner
on Play: "sorry i cant understand what i see i know vfs very well".*

## Context

The owner: "i like 2 views steeams like view and then yur block relation but has to be generic".  This is the last
part of ADR-0054, part 6.

`/proc/buf` and `/proc/extents` say how things are now.  No file says which program asked for a block, and
whether it came from memory or from the disk.

## Decision

### 1. A new file, /proc/bio

The name is short for block I/O, as in `biodone`.  The numbers are an example.

```
record, begun 3204 ms ago

BUF  DISK      BLOCK  KIND
  0  vioblk0     258  directory /home
  1  ramdisk0     40  file /usr/bin/cat
...

   US  STEP   PROGRAM  TID  BUF  DISK      BLOCK  TOOK  KIND
   12  found  cat       31    1  ramdisk0     40     -  file /usr/bin/cat
  140  read   cat       31   36  vioblk0    3010    95  file /home/notes.txt
 2900  write  cp        32    3  vioblk0       1    88  bitmap
```

- A look ends the record and begins a new one, as with `/proc/dispq`.
- It begins with what is in the 64 buffers.  Then comes each step.
- `found`: the block was in memory.  `read`: it came from the disk.  `write`: it went to the disk.
- TOOK: so many microseconds the driver needed.
- After 64 steps the record is full.  Until the next look nothing is written down.

### 2. Where a step is written down

```c
 struct buf *bread(dev_t dev, uint64_t blkno)
-	if (bp->b_flags & B_VALID) return bp;	/* cache hit */
+	if (bp->b_flags & B_VALID) {		/* cache hit */
+		if (bio.on) bio_note(BIO_FOUND, bp, 0);
+		return bp;
+	}

 static int strategy_and_wait(struct buf *bp)	/* bread and bwrite call the driver here */
+	const int64_t since = bio.on ? clock_up() : 0;
 	e->d_strategy(MINOR(bp->b_dev), bp);
 	(void)biowait(bp);
 	...
+	if (since) bio_note(bp->b_flags & B_READ ? BIO_READ : BIO_WRITE, bp, since);
```

Whose block it is, the kernel finds out when somebody looks, as for `/proc/buf`.

### 3. The keys

- Record begins a record.  Then one can close the dashboard and type a command.
- Play ends the record and shows it: about two seconds for each block, a minute at most for all.  One more tap
  holds it.
- They look like the keys of Scheduler.  There the first is called Snapshot, because it takes one second.

### 4. The picture

While it plays, one picture takes the place of the two cards.

- The yellow line is the way of one block: from the program through the file system to the buffer.  When the block
  is not in memory, the line goes on to the driver and the disk.
- The block moves up when it is read, and down when it is written.
- The buffers are as they were when the record began, and change with each step.
- Nothing moves that is not in the record.
- The names of the functions and of the file system come from `/proc/layers`.

### 5. New words in the manual

`man phone`:

> Record writes down the next 64 blocks that programs read or write. Close the dashboard, type a command, come
> back and tap Play: it shows them one after the other, slowly. The yellow line is the way of a block, from the
> program to the buffer, and to the disk when it was not in memory. cat /proc/bio prints the same.

`man filesystem`:

> cat /proc/bio, then a command, then cat /proc/bio again: it shows each block that the command read or wrote.

`man procfs`: `bio` comes into the list of files.

### 6. What differs from System V

- System V has no such record.  `sar -b` only counts, and `sadp` looks once a second where each disk is.
- BSD has one: `bread` and `bwrite` write down TR_BREADHIT, TR_BREADMISS and TR_BWRITE while the system call
  `vtrace` has switched it on.  Here a look switches it on, so there is no new system call.
- Left out: what goes through no buffer.  That is `/bin` and the other files inside the kernel, `/proc`, and the
  model.

Sources, so far only from web searches: [BSD's trace.h](https://retro11.de/ouxr/43bsd/usr/src/sys/h/trace.h.html),
[sadp](https://www.typewritten.org/Manual/SGI/4D1/2.0/man1m/sadp.html).  Both pages cannot be opened from here.

*When it was built:*

- *The shell reads a program before it starts it.  So the blocks of `cat` itself stand under the name of the shell,
  `user-init-0`, and only those of the file under `cat`.  The column PROGRAM is 11 letters wide because of that name.*
- *KIND says what a block is for when somebody looks, not when the step was.*
- *While nobody records, a block that is found in memory costs 3 more machine instructions.  In the app's machine on a
  PC `load fs read` reads as fast as before: 121.3 and 121.4 MB/s before, 122.0 and 122.8 after.*
- *The keys stand between the two cards, and under the picture while it plays.  A record goes on when the dashboard is
  closed.  A replay can be seen again until then.*
- *One file more than in the list has changed, `ios/app/Pages.m`: what all screens have in common stands there, and now
  these are the two keys as well.*

## Files

| What | Files |
|---|---|
| kernel | `include/kappara/fs/buf.h`, `uts/os/io/buf.c`, `uts/os/fs/procfs.c`, `include/kappara/io/cdevsw.h` (number 41) |
| the app | `ios/app/PlayView.h`, `PlayView.m` (new), `FilesPage.m`, `BlocksView.h`, `BlocksView.m`, `MapView.h`, `MapView.m`, `Machine.h`, `Machine.m`, `status.h`, `status.c`, `ios/release` (55) |
| the two keys, shared with Scheduler | `ios/app/Parts.h`, `Parts.m`, `SchedulerPage.m`, `Pages.h`, `Dashboard.h`, `Dashboard.m`, `main.m` |
| checks | `tools/test-status.c`, `tools/check-screens.py`, `tools/test-app.sh` |
| texts | `docs/PROCFS.md`, `docs/ARCHITECTURE.md`, `docs/APP.md`, `man/phone.txt`, `man/filesystem.txt`, `man/procfs.txt`, `docs/ADR.md`, this ADR and its link |

## Tests

The two existing checks learn the new file.  One thing is new: GitHub's Mac starts the app once more, presses
Record and Play, and takes a picture.  That runs after the push, and the phone does not wait for it.

Before the version is sent:

1. `make MODEL=none`, about 15 seconds.  It shows that kappara compiles.
2. The machine instructions of `bread` and `strategy_and_wait` are counted before and after, 1 second.  It shows the
   price while nobody records.
3. `make MODEL=none check-status`, about 40 seconds.  The app's reader reads a record of the running kernel.  It
   shows that Play gets the right steps.
4. Two starts in the app's machine, the version before and this one, about a minute and a half together.
   `load fs read` in both shows the speed before and after.  In the new one: `cat` of a file in `/home` twice,
   then `touch /home/new`, each between two looks at `/proc/bio`.  Then `test mknod`, because a new number is taken.

The owner checks on the phone, in Files, Blocks:

1. Record, Done, `cat` a file of `/home`, back to Blocks, Play: first the blocks of `cat` itself, then those of the
   file.
2. The same again: now all are found in memory, and no line goes down to a disk.
3. Record, `touch /home/new`, Play: blocks that go down to the disk.

## Consequences

- While nobody records, I expect a block to cost about 3 more machine instructions.  To copy it to the program
  takes 768.
- A record takes 5 KB of memory.
- The app and `cat /proc/bio` share one record.  Who looks takes it.
- The six parts of ADR-0054 are done then.
