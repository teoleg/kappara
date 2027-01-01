---
id: ADR-0062
title: Calls shows one read() from top to bottom and back
status: accepted
date: 2027-01-01
supersedes: ADR-0061
paths:
  - "uts/os/io/buf.c"
  - "include/kappara/fs/buf.h"
  - "uts/os/fs/vfs.c"
  - "uts/os/fs/procfs.c"
  - "ios/app/CallView.h"
  - "ios/app/CallView.m"
  - "ios/app/FilesPage.m"
---

# ADR-0062: Calls shows one read() from top to bottom and back

*Changed on 2027-01-01 by [ADR-0063](0063-snapshot-shows-one-file-and-its-blocks.md): the view is called Flow,
and Layers is called Stack.*

## Context

The owner about Play in 2.0.55: "sorry i cant understand what i see i know vfs very well".  Then: "lets rework it
again now with some clear logic going from up to bottom and back. layers is ok. blocks not."

Play began at the block.  VFS was missing in it, and so was the way back.

This is part 1: `read()` and `write()`.  `open()` and `unlink()` can follow, each with its own text.

## Decision

### 1. What one sees

- The view Blocks becomes the view Calls.  It shows one system call.
- On top is the program.  Under it are the boxes of Layers.
- On the left the calls go down.  On the right the answers come back up.
- On each arrow stands what is handed over.  In each box stands what it does.
- The yellow box is the one at work.  Each tap is one step, forward or back.  Nothing moves by the clock.
- When the block is in memory, the way turns back at the buffers.  Driver and disk stay dark.
- A call that needs several blocks goes down once for each.
- Record works as today.  After it, the first tap on the right arrow ends the record and shows step 1.
- Under the picture is the list of all calls in the record.  A tap chooses one.

### 2. The words under the picture

The numbers are those of a test of 2.0.55, `cat /home/notes.txt`.

| Step | Box | Words |
|---|---|---|
| 1 | VFS | File 3 of cat is /home/notes.txt. It is a file of kfs. |
| 2 | kfs | cat is at byte 0 of the file. That byte is in block 263 of the disk. |
| 3 | buffers | Block 263 is in none of the 64 buffers. It gets buffer 24. |
| 4 | vioblk | vioblk reads block 263 from vioblk0 into buffer 24. That took 25 µs. |
| 5 | buffers | Now block 263 is in memory. |
| 6 | kfs | kfs copies 11 bytes from buffer 24 to buf, in the memory of cat. |
| 7 | VFS | VFS passes the number on. |
| 8 | cat | read() gives 11 to cat. |

- In memory, at step 3: "Block 263 is in memory already, in buffer 24. The disk is not needed."
- At the end of a file, at step 2: "The file ends here. There is nothing more to read."
- A `write()` of a new file goes down for the bitmap, then the data, then the inode.  Before the inode, kfs waits until
  the disk has the data.  That is shown too.

All names and numbers come from the kernel.

### 3. /proc/bio says the same

Each numbered arrow is one line of this file:

```
cat 39  /home/notes.txt
=> sys_read_impl       VFS      3, 1024
 -> regfile_read       kfs      byte 0
  -> bread             buffers  block 263
   -> vioblk_strategy  vioblk   vioblk0
   <- vioblk_strategy           25 us
  <- bread                      buffer 24
 <- regfile_read                11
<= sys_read_impl                11
```

The signs are those of Solaris: `dtrace -F` marks calls and returns this way.  After 32 calls or 64 blocks the record is
full.

### 4. Where the kernel writes it down

```c
 /* vfs.c, sys_read_impl.  sys_write_impl likewise. */
-	return f->f_ops->read(f, buf, len);
+	if (!bio.on) return f->f_ops->read(f, buf, len);
+	bio_call(f, fd, len);		/* who, which file, from which byte */
+	return bio_return(f->f_ops->read(f, buf, len));

 /* buf.c, bio_note, which bread and bwrite call today, and now bflush too */
+	struct bio_call *c = bio_call_of(curthread);
+	if (!c) return;			/* no read() or write() asked for this block */
```

### 5. What goes

- The 64 squares, the maps of the disks, and Play.  The app gets about 1100 lines shorter.
- `/proc/buf` and `/proc/extents` stay in the kernel, and so does their check.

### 6. What is different from the owner's book

| The book, Solaris | kappara |
|---|---|
| The page cache is asked first.  UFS works out the block only when the bytes are not there. | kfs works out the block first.  Then the buffers are asked for that number. |
| The open file keeps the position. | kfs keeps it. |

Both ask the cache before the disk.  kfs has the list of a file's blocks in memory, so it needs no disk to work out the
block.

Older Unix had the first order too: in Bach's book on System V, `read` calls `bmap`, then `bread`, then copies.  The
second is different from System V.  This ADR only shows both, and changes neither.

Sources: [notes on Bach's book](https://github.com/suvratapte/Maurice-Bach-Notes/blob/master/5-System-Calls-for-the-File-System.md)
(read), [`dtrace -F`](https://man.freebsd.org/dtrace/1) (only from a web search, the page cannot be opened from here).

### 7. New words in the manual

`man phone`, in place of what it says about Blocks, the maps and Play:

> The switch at the top leads to Calls: one read or write of a program, from top to bottom and back. Tap Record, close
> the dashboard, type a command that reads a file, for example cat /etc/TIMEZONE, and come back. Then each tap on the
> arrow to the right is one step. On the left the calls go down, on the right the answers come back, and the yellow
> box is the one at work. When the block is in memory already, the way turns back at the buffers. cat /proc/bio prints
> the same.

`man filesystem`:

> cat /proc/bio, then a command, then cat /proc/bio again: it shows each read and write of the command, with the
> functions of the kernel that were called, and what each gave back.

### 8. Left out

- `open`, `creat`, `unlink`, and the loading of a program.  Their blocks are not in the record any more.
- Streams.  They have their own tab.

## Files

| What | Files |
|---|---|
| kernel | `include/kappara/fs/buf.h`, `uts/os/io/buf.c`, `uts/os/fs/vfs.c`, `uts/os/fs/procfs.c` |
| the app, new | `ios/app/CallView.h`, `CallView.m` |
| the app, changed | `ios/app/FilesPage.m`, `Parts.h`, `Parts.m`, `Machine.h`, `Machine.m`, `status.h`, `status.c`, `ios/release` (56) |
| the app, gone | `ios/app/PlayView.h`, `PlayView.m`, `BlocksView.h`, `BlocksView.m`, `MapView.h`, `MapView.m` |
| checks | `tools/test-status.c`, `tools/check-screens.py`, `tools/test-app.sh` |
| texts | `docs/PROCFS.md`, `docs/ARCHITECTURE.md`, `docs/APP.md`, `man/phone.txt`, `man/filesystem.txt`, `docs/ADR.md`, this ADR and its link.  It replaces ADR-0061.  ADR-0057 and ADR-0059 get a note that their pictures are gone |

## Tests

No new one is written.  The existing ones learn the new text.

Before the version is sent:

1. `make MODEL=none`, about 15 seconds.  It shows that kappara compiles.
2. The machine instructions of `sys_read_impl` and `sys_write_impl` are counted before and after, 1 second.  It shows the
   price while nobody records.
3. `make MODEL=none check-status`, about 40 seconds.  The app's reader reads a record of the running kernel.  It shows
   that Calls gets the right steps.
4. Two starts in the app's machine, the version before and this one, about a minute and a half together.  `load fs read`
   in both shows the speed before and after.  In the new one: `cat` of a file twice, then `echo` into a file, each
   between two looks at `/proc/bio`.  It shows the way to the disk, the short way, and a write.

After the push GitHub's Mac presses Record and the arrow, compares each word with `/proc/bio`, and takes a picture.  The
phone does not wait for it.

The owner checks on the phone, in Files, Calls:

1. `load -t 3 fs read`, then Record, Done, `cat /etc/TIMEZONE`, back, and the right arrow: 8 steps, down to `vioblk0` and
   back.
2. The same without `load`: 6 steps, and the way turns back at the buffers.
3. `touch /home/new`, then Record, Done, `echo /home/new hello`, back: the write goes down for the bitmap, the data and
   the inode.

## Consequences

- While nobody records, I expect each `read()` and `write()` to cost about 3 more machine instructions.  A block costs
  nothing more.
- A record takes about 7 KB of memory instead of 5.

## When it was built

- While nobody records, each `read()` and `write()` costs 4 more machine instructions, not 3.  `load fs read` had 108.1
  and 108.6 MB/s before, and 105.1 and 108.5 after: two runs of the same kernel differ by as much.
- `/proc/bio` begins with one more line, `record of 2003 ms, 64 buffers of 4096 bytes`.  Step 3 needs the number of
  buffers.  The last line is `full` when the record is full.
- `bwrite` gives back `0, buffer 24`, so that one sees which buffer the block is in.
- A block that the driver could not read or write is not in the record.
- A pipe has no inode.  The first version of `bio_call` did not look for that, and `cat file | wc` would have crashed
  kappara while a record runs.  It was repaired before the push, and `make check-status` has such a pipe in its record.
- Three files that the list does not have: `ios/app/LayersView.h` and `LayersView.m`, so that both views draw the same
  disk, and a comment in `ios/app/main.m`.
- Before there is a record, a card says: "Tap Record, then Done, and type a command that reads or writes a file.  Back
  here, each tap on the arrow to the right is one step."
