---
id: ADR-0066
title: VFS stands over the streams
status: accepted
date: 2027-01-01
paths:
  - "ios/app/StreamsView.m"
  - "ios/app/StreamsPage.m"
  - "uts/os/io/stream_head.c"
---

# ADR-0066: VFS stands over the streams

## Context

The owner: "also add vfs bar to steams tab to show commonality with fs".

In Files, Stack, VFS stands over every kind of file.  A terminal, a pipe and `/proc` go through the same function,
`sys_read_impl`.  But the drawing in Streams begins one step later, at the stream head.

## Decision

### 1. What one sees

- In Streams, Open, the box VFS stands over the streams that programs have open, with `sys_read_impl` under its name.
  It looks as in Files, Stack.
- Under the name of their stream heads stands `stream_read`.  That is what VFS calls here.  For a file it calls
  `regfile_read`.
- Some streams the kernel built for itself, for the network and for telnet.  No `read()` comes to them.  Over them stands a
  box with a dashed edge and the word `kernel`.
- The streams of programs stand first.  Else the drawing stays as it is.

### 2. /proc/streams says it

It gets two lines more, and one sign:

```
a read and a write of a program:
  VFS       sys_read_impl     sys_write_impl
  strhead   stream_read       stream_write

open streams:
  tty        refs= 3 dev=14,0  stack: strhead -> ldterm -> tty
  ip_ctl     refs= 1  stack: strhead -> ip  [kernel]
```

```c
 /* stream_head.c, stream_build_kernel */
-	return stream_build(drv_st, name, minor);
+	struct stdata *sd = stream_build(drv_st, name, minor);
+	if (sd) sd->sd_flags |= SD_KERNEL;	/* no program has it open */
+	return sd;

 /* procfs.c, /proc/streams */
+	pb_layer(&stream_pb, "VFS", (uintptr_t)sys_read_impl, (uintptr_t)sys_write_impl);
+	pb_layer(&stream_pb, "strhead", (uintptr_t)stream_fops.read, (uintptr_t)stream_fops.write);
 	...
+	if (sd->sd_flags & SD_KERNEL) pb_str(&stream_pb, "  [kernel]");
```

The app gets every name from there.  It knows only the sign `[kernel]`.

### 3. What differs from System V

There a stream head points to its vnode, `sd_vnode`.  For a stream that the kernel built itself its header has no sign.  So
`[kernel]` is our own.
Source, read: [OpenSolaris, sys/strsubr.h](https://www.tuhs.org/cgi-bin/utree.pl?file=OpenSolaris_b135/uts/common/sys/strsubr.h).

### 4. New words in the manual, `man phone`

> VFS stands over the streams that programs have open, as it stands over the files on the screen Files: a read of a program
> comes to VFS first, and VFS calls the stream head. Over the streams that the kernel built for itself stands kernel: no
> program has them open.

## Files

| What | Files |
|---|---|
| kernel | `include/kappara/io/stream_head.h`, `uts/os/io/stream_head.c`, `uts/os/fs/procfs.c` |
| the app | `ios/app/StreamsView.m`, `StreamsPage.m`, `status.h`, `status.c`, `ios/release` (59) |
| checks | `tools/test-status.c`, `tools/check-screens.py` |
| texts | `docs/PROCFS.md`, `docs/APP.md`, `man/phone.txt`, `docs/ADR.md`, this ADR and its link |

## Tests

No new one is written.  The two existing checks learn the new lines.

Before the version is sent:

1. The changed files are compiled, and a kernel is linked with the AI part of 2.0.58.  Seconds.  It shows that kappara
   compiles.
2. A compiler reads the changed files of the app, 2 seconds.  It finds typing mistakes.  The app itself is only built at
   GitHub.
3. `make check-status` with that kernel, about 45 seconds.  The app's reader reads the list of the running kernel.  It shows
   that VFS stands over the right streams.

After the push GitHub's Mac compares each word on the screen with `/proc/streams`.  The phone does not wait for it.

The owner checks on the phone, in Streams:

1. VFS stands over `tty`, and `kernel` over `ip_ctl`.
2. `load -t 20 streams pipe &`: a pipe comes, and VFS stands over it.
3. `cat /proc/streams`: the same names.

## Consequences

- A read and a write get no slower.  One bit is set when the kernel builds a stream.
- Each row of the drawing gets one box higher.

## When it was built

- The words under the drawing are new too.  They are those of the drawing that the owner saw: "A read() or write() of a
  program comes in through VFS, as it does for a file.  There VFS calls the file system, here the stream head.  kernel:
  kappara built these streams for itself, and no program has them open."
- The first lines of `/proc/streams`, which explain the file, say what the two lines and the sign mean.
- TCP had one column in the drawing.  Now it has two, because a program has one of its streams open and the kernel has the
  others.
