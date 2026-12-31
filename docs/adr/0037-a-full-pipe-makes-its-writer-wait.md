---
id: ADR-0037
title: A full pipe makes its writer wait, or says EAGAIN
status: accepted
date: 2026-12-30
paths:
  - "uts/os/io/stream_head.c"
  - "uts/os/fs/vfs.c"
  - "include/kappara/abi/syscall.h"
  - "include/kappara/io/stream_head.h"
  - "lib/libc/src/io.c"
  - "lib/libc/include/fcntl.h"
  - "user/init.c"
---

# ADR-0037: A full pipe makes its writer wait, or says EAGAIN

## Context

**What is wrong.** A pipe takes everything that a program writes into it, also when nobody reads.
The data stays in the kernel's memory. When that is full, no program can work.

**How to see it.** A program makes a pipe and writes 100 MB into it, and nobody reads. Measured with
the code of 2.0.34 in QEMU:

| written | memory free |
|---|---|
| nothing | 242,640 KB |
| 25 MB | 208,504 KB |
| 50 MB | 174,372 KB |
| 100 MB | 106,104 KB |

**Where.** `wait_for_room` in `uts/os/io/stream_head.c` makes a writer wait when a driver is full. A
pipe has no driver (`sd_drv_wq` is empty), so it never waits:

```c
while (sd->sd_drv_wq && (*(volatile unsigned *)&sd->sd_wq->q_next->q_flag & QFULL)) {
```

**Four more faults in the same functions.** The wait does not work without their repair:

- A write into a pipe that nobody can read any more says -1 and nothing else. In Unix the program
  gets SIGPIPE, or the error EPIPE.
- `execve` gives a new program all open files of its starter. In `a | b` the program `a` also has
  the end that `b` reads. When `b` has ended, `a` would wait for ever.
- `pipe()` without a free descriptor loses two streams. Their memory never comes back.
- `read` and `write` of the C library do not set `errno`, so a program cannot know why a call
  failed.

**What System V says** (write(2), read(2), pipe(2), fcntl(2), getq(9F), read in the text of
illumos):

- A write into a full pipe waits. When it returns, all bytes are written.
- With `O_NONBLOCK` it does not wait. Up to 4096 bytes (`PIPE_BUF`) go whole or not at all, and the
  error is EAGAIN. Of more bytes, those go for which there is room.
- Up to 4096 bytes never have bytes of another writer between them.
- A signal ends the wait. The answer is EINTR, or how many bytes went before it.
- When nobody can read any more: EPIPE and the signal SIGPIPE.

The owner, 2026-12-30: "both options must be supported block and non block calls controlled by api
callers not hidden wait", and about this fault: "issue with pipe fix it".

## Decision

kappara does what these pages say, all of it but what stands under "Left out".

**1. The writer waits, and the reader wakes it.** A pipe is full with 16 KB, and the writer goes on
when 8 KB are left. Both marks were there before, in the read queue of every stream. No clock is
used.

```diff
+ /* the writer: wait_for_reader() */
+ while (sd->sd_peer && (sd->sd_peer->sd_rq->q_flag & QFULL)) {
+ 	no = f->f_flags & O_NONBLOCK ? -EAGAIN
+ 	   : signal_interrupts(curthread) ? -EINTR : 0;
+ 	if (no)
+ 		break;
+ 	sd->sd_peer->sd_rq->q_flag |= QWANTW;
+ 	kthread_sleep_sig(&sd->sd_writewait, flags);

+ /* the reader, when it has taken something: made_room() */
+ if ((sd->sd_rq->q_flag & (QWANTW | QFULL)) != QWANTW)
+ 	return;
+ sd->sd_rq->q_flag &= ~QWANTW;
+ if (sd->sd_peer)
+ 	kthread_wake_all(&sd->sd_peer->sd_writewait);
```

**2. The program decides whether a call waits.** `open` takes `O_NONBLOCK`. For a file that is open
there is a new system call, `fcntl`, number 50:

```c
fcntl(fd, F_SETFL, O_NONBLOCK);     /* never wait */
fcntl(fd, F_SETFL, 0);              /* wait again */
```

`read`, `write`, `getmsg` and `putmsg` then say EAGAIN where they would wait. This holds for every
stream, so for a terminal and for TCP too.

**3. A pipe without a reader says so.**

```diff
+ if (!sd->sd_peer)
+ 	no = -EPIPE;
+ if (no == -EPIPE && curthread->t_proc)
+ 	(void)kthread_signal(curthread, SIGPIPE);
```

**4. A long write goes in pieces of 4096 bytes.** Each piece needs room, and each stays whole.

```diff
+ #define PIPE_BUF	4096
+ const size_t most = is_pipe ? PIPE_BUF : len;
```

**5. The programs of a pipe get only their own end.** `fcntl(fd, F_SETFD, FD_CLOEXEC)` marks a
descriptor, and `execve` does not hand it on. The shell marks both ends:

```diff
+ (void)sys_fcntl(fds[0], F_SETFD, FD_CLOEXEC);
+ (void)sys_fcntl(fds[1], F_SETFD, FD_CLOEXEC);
```

**6. `pipe()` gives back what it took** when it cannot finish. It says EMFILE when only descriptors
were missing.

**7. `errno` says why:** EAGAIN, EINTR, EPIPE, EMFILE, EBADF or EINVAL, with System V's numbers.

**Files:** `uts/os/io/stream_head.c` (points 1 to 4 and 6), `uts/os/fs/vfs.c`, `uts/os/user/user.c`,
`uts/os/proc/syscall.c`, `include/kappara/abi/syscall.h` (`fcntl`, `FD_CLOEXEC`),
`lib/libc/src/io.c`, `lib/libc/include/fcntl.h` (new), `user/init.c` (the shell), `cmd/test.c`.

**Not changed:** TCP, UDP, IP, the drivers, the scheduler, the disk, and everything under `ios/`. A
pipe is still a stream, and modules can be pushed on it.

**Left out:**

- The other commands of `fcntl`, for example `F_DUPFD` and locks. They say EINVAL. `F_GETFL` tells
  `O_NONBLOCK` only: kappara opens every file for reading and writing.
- `O_NDELAY`, the older flag of System V.
- `poll`. A program still cannot wait for two files at once.
- A module on a pipe that keeps messages itself is not asked for room. Only `delay` does that, a
  module for tests, and it hands everything on at the next clock tick.
- A writer of TCP or of a terminal still looks for room at every clock tick. ADR-0038 is about that.
  *Changed by [ADR-0044](0044-a-program-waits-with-poll.md) on 2026-12-31: a pipe, a
  driver and TCP wait in one function, `wait_for_room`, and nobody looks at the clock tick.
  `made_room` is gone: `getq` calls the stream head, which wakes its writers.*

Done means, all in QEMU:

- `test pipefull`, new, passes with one core and with four. It checks each sentence of System V
  above, the three marks, and that nothing is lost when `pipe()` fails.
- The test finds a fault: with pieces of 1024 bytes it says "pieces of two writers are mixed".
- The program from the top waits after 16 KB, 240 MB stay free, and Ctrl-C ends it.
- Nothing got slower. MB/s, three runs each:

| | before | now |
|---|---|---|
| `load streams pipe` | 32.1, 33.2, 31.1 | 39.1, 40.4, 39.3 |
| `load net send` | 13.8, 14.3, 13.5 | 13.8, 14.0, 13.6 |

- `make test` passes.

## Consequences

- A program that writes more than 16 KB into a pipe that only it reads waits for ever, as in every
  Unix. Ctrl-C ends it. No program of kappara does that.
- A program that writes for nobody ends now, unless it ignores SIGPIPE. In kappara every thread has
  to say that for itself. The self-test `push` did not, and was changed.
- A program that calls the kernel without the C library gets -4, -11 or -32 where it got -1. No
  program of kappara compares with -1.

## Alternatives

- Only wait, without `O_NONBLOCK`: then the kernel decides, not the program.
- Never wait and always say "full": every program would have to try again and again, and `a | b`
  would lose data.
- A buffer of its own in place of a stream, as before System V Release 4: no modules on a pipe, and
  a second way to move data.

Unix before: a full pipe has made its writer wait since Research Unix. System V Release 4 made the
pipe a stream. `O_NONBLOCK` is from POSIX.
