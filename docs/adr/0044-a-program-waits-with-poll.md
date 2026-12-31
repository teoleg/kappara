---
id: ADR-0044
title: A program waits with poll, and what it waits for wakes it
status: accepted
date: 2026-12-31
paths:
  - "uts/os/io/poll.c"
  - "uts/os/io/streams.c"
  - "uts/os/io/stream_head.c"
  - "uts/os/proc/sched.c"
  - "uts/os/proc/signal.c"
  - "uts/aarch64/trap.c"
  - "uts/os/net/tcp.c"
  - "uts/virt/telnetd.c"
  - "lib/libc/src/poll.c"
---

# ADR-0044: A program waits with poll, and what it waits for wakes it

## Context

**What is wrong.** Who waits in a stream should sleep until somebody wakes it. In four places
kappara does something else:

| who | today | how to see it, in real QEMU |
|---|---|---|
| a module's service routine | runs at the next clock tick | a byte through the module `delay` needs 10.4 ms, without it 0.006 ms |
| a program that writes into a full TCP connection | looks at every clock tick | `load net send -j 1`: the first core works only a third of the time |
| the same, with a module on top of TCP | does not wait at all | 12 MB through the module `upper` to a PC that begins to read after 2 s: 2.8 MB arrive, and every write has said that all is well |
| a program that reads with a time limit: `ping`, `host`, `dhcpagent`, `ntpd` | looks at every clock tick | a byte there and back through two pipes needs 10.5 ms, without a limit 0.04 ms |

Only the third loses data. No program of kappara puts a module on top of TCP, so nobody has met it.
It was found while this was written. The other three cost time and nothing else.

**What is missing.** kappara has no `poll`. A program cannot wait for two files at once, and it has
no call to sleep. The only time limit is `I_SRDTMO`, an `ioctl` of kappara's own. It belongs to the
stream and not to the call, so two programs that share a stream share the limit.
[`DLPI.md`](../DLPI.md) says that it goes "when poll lands".

**System V's words,** from the manual pages of illumos:

- poll(2): it waits "at least timeout milliseconds for an event to occur on any of the selected file
  descriptors".
- srv(9E): a service routine is called "before any user level process are run".
- canput(9F) "searches through the stream (starting at q) until it finds a queue containing a
  service routine".
- getq(9F): "If an attempt was made to write to the queue while it was blocked by flow control,
  getq() back-enables (restarts) the service routine once it falls below the low water mark."

[ADR-0038](0038-streams-get-system-v-flow-control-in-small-steps.md) has three of the four repairs
as its steps 2, 3 and 4. They come here, and `poll` with them. What stays there: the limits for data
that nobody reads (step 1, `/dev/loop`) and the network card's driver (step 5).

## Decision

Four steps, each one commit with its own test in real QEMU, in this order, because each needs the
one before. After every step kappara is complete and can stay as it is. Nothing is built or tried so
far. If a step needs something else when it is built, that is shown first.

### Step 1: service routines run before a program goes on

`streams_run` runs them, today at the clock tick and in `sys_yield`. It learns to say whether
something ran, and is also called on the way back into a program:

```c
/* The thread goes back to its program, IRQs masked. */
void sched_leave_kernel(void)
{
	struct kthread *cur = curthread;

	do {
		if (curcpu()->cpu_runrun) {	/* as today: somebody else is more urgent */
			curcpu()->cpu_runrun = 0;
			cur->t_in_user = 1;
			kthread_preempt();
			cur->t_in_user = 0;
		}
	} while (streams_run());		/* new: it may have woken such a one */
}
```

A system call ends in this function already. The three other ways into a program get it too: after
an interrupt (`uts/aarch64/trap.c`), a program's first step (`uts/os/user/user.c`), and that of a
child of `fork` (`uts/aarch64/switch.S`). And before the first core rests:

```diff
  /* sched_idle_loop(), uts/os/proc/sched.c */
  kthread_preempt();
+ if (streams_run()) continue;
  __asm__ volatile ("dsb sy; wfi; msr daifclr, #2; isb" ::: "memory");
```

With nothing to do it is one look at an empty list.

**Test.** A byte through `delay` needs less than 1 ms. System calls and thread switches a second are
the same as before.

**Risk.** Every system call and every interrupt passes here, on AWS too. It has to be started once
on a real AWS machine before anybody relies on it there. The self-test `push` closes streams while a
message waits in `delay` for the clock tick. After this step nothing waits there any more. Step 2
gives the test that case back: there a message waits because the next queue is full.

*Built on 2026-12-31. What is different from the text above, or was found:*

- *The resting loop looks again in a small loop of its own. Written as above, the iPhone app froze at its
  first prompt: its emulator looks for an interrupt only at branches, and the compiler had left none
  there. In QEMU it was fine. The emulator is not repaired here, because nothing in `ios/` changes.*
- *It has not run on a real AWS machine yet.*

### Step 2: a writer sleeps until there is room

**Who asks.** System V's function. It finds the queue that counts, also below other modules, and
notes that somebody found it full:

```c
/* canputnext(9F): is there room in the next queue?  A queue without a service routine
 * keeps nothing, so the one behind it counts. */
int canputnext(queue_t *q)
{
	if (!(q = q->q_next)) return 1;		/* nobody there: putnext frees the message */
	while (q->q_next && !q->q_qinfo->qi_srvp)
		q = q->q_next;
	if (!(q->q_flag & QFULL)) return 1;
	q->q_flag |= QWANTW;
	return 0;
}
```

**Who answers.** `getq`, and TCP, which says itself when it is full:

```diff
  /* getq() */
- 	if ((long)q->q_count <= q->q_lowat)
+ 	if ((long)q->q_count <= q->q_lowat) {
  		q->q_flag &= ~QFULL;
+ 		if (q->q_flag & QWANTW) backenable(q);
+ 	}

  /* tcp_flow() */
- else if (n <= TCP_SND_LOWAT) wq->q_flag &= ~QFULL;
+ else if (n <= TCP_SND_LOWAT && (wq->q_flag & QFULL)) {
+ 	wq->q_flag &= ~QFULL;
+ 	if (wq->q_flag & QWANTW) backenable(wq);
+ }
```

```c
/* There is room in q: run the nearest service routine behind it. */
void backenable(queue_t *q)
{
	q->q_flag &= ~QWANTW;
	while ((q = backq(q)) && !q->q_qinfo->qi_srvp)
		;
	qenable(q);
}
```

**Who waits.** The stream head gets a service routine, `sh_wq_srvp`, that wakes its writers. A pipe,
a driver and TCP then wait in one loop, in place of `wait_for_driver` and `wait_for_reader`:

```c
for (;;) {
	if (!sd->sd_drv_wq && !sd->sd_peer)     no = -EPIPE;	/* a pipe that nobody reads */
	else if (canputnext(sd->sd_wq))         break;
	else if (f->f_flags & O_NONBLOCK)       no = -EAGAIN;
	else if (signal_interrupts(curthread))  no = -EINTR;
	if (no) break;
	kthread_sleep_sig(&sd->sd_writewait, flags);
	flags = spin_lock_irq_save(&sd->sd_writewait.sq_lock);
}
```

- `made_room` of ADR-0037 goes, because `getq` does its work.
- TCP and the module `model` get a service routine for what goes down, because `canput` asks only
  such queues. TCP's has nothing to do. `model` has the function already, `model_next`.
- `delay` looks for room too, and puts the message back when there is none.
- `tty_to_tcp` in `uts/virt/telnetd.c` waits in the same way. When the session ends, its writers are
  woken before the stream goes.
- A module that is popped, and a connection that ends, wake who waits for them.

**Test.** The self-test `tcpbig` sends 1 MB to a reader that begins late: TCP alone, with `upper`
and with `delay` on top. The 12 MB of the table arrive. A sleeping writer goes on when there is
room, when the connection is closed, reset or lost, when the module is popped, and at a signal.
`O_NONBLOCK` says EAGAIN. `load net send` with 1 and 25 connections and `load streams pipe`, before
and after.

**Risk.** The largest of the four. Today a forgotten wake-up costs 10 ms, afterwards the program
hangs. TCP's timer goes on looking at every connection at each tick, so there it stays 10 ms.

*Built on 2026-12-31. What is different from the text above, or was found:*

- *`canputnext`, `backenable` and `delay` keep interrupts out, with `splstr` and `splx` as in System V.
  Else a change of `q_flag` can get lost, and a writer sleeps for ever.*
- *`putbq` marks the queue full again at its high mark, as putbq(9F) says.*
- *A push wakes the writers too, because the new module stands in front of the queue they wait for.*
- *`telnetd`, a writer inside the kernel, sleeps in `stream_wait_room`. In a service routine it still
  waits for the clock tick: there it must not sleep until another such routine wakes it. That happens
  only with `delay` on a telnet terminal.*
- *What step 1 says about the self-test `push` does not hold. It does not find a closed queue that stays
  on the kernel's list, because the list is worked off before the program goes on.*
- *A connection that is lost was not tried: TCP gives up only after 63 s.*

### Step 3: poll and select, and a sleep with an end

**The sleep.** As cv_timedwait_sig(9F), in `uts/os/proc/signal.c`:

```c
/* Sleep until somebody wakes wq (1), a signal comes (0), or it is `until` (-1). */
int kthread_sleep_sig_until(struct wait_queue *wq, unsigned long flags, int64_t until);
```

Threads with an end stand in one list, the earliest first, and the clock tick looks at the first:

```diff
  /* sched_tick() */
+ while (timed && timed->t_until <= clock_up()) time_over(timed);
```

When nobody waits for a time, that is one comparison. `time_over` takes the thread off its queue, as
`kthread_signal` does today in two places. The three get one function.

**`poll` is a system call, number 53.** `poll(fds, n, ms)` asks every file, and puts the thread on
the list of each that has nothing. Then it sleeps until `pollwakeup(9F)` wakes it or the time is
over, and asks again. What comes between the asking and the sleep is not missed: `pollwakeup` leaves
a mark, and with the mark the thread does not sleep. The file operations get System V's entry for
the asking, with the arguments of chpoll(9E). This is the stream head's:

```c
static int stream_poll(struct file *f, short events, int any, short *revents, struct pollhead **php)
{
	struct stdata *sd = f->f_private;
	short now = 0;

	if (stream_linked_under(sd)) return -EINVAL;
	if (sd->sd_rq->q_first)     now |= POLLIN | POLLRDNORM;
	if (sd->sd_flags & SD_EOF)  now |= POLLHUP;
	else if ((events & POLLOUT) && canputnext(sd->sd_wq)) now |= POLLOUT;
	*revents = now & (events | POLLHUP);
	if (!*revents && !any) *php = &sd->sd_pollist;
	return 0;
}
```

`pollwakeup` is called where data comes, at a hangup, when a pipe's other end is closed, and in
`sh_wq_srvp` when there is room.

| case | answer, as poll(2) says |
|---|---|
| a disk file, a directory, a disk | ready at once |
| a pipe whose other end is closed | POLLHUP, and POLLIN while data is left |
| a TCP connection that has ended | POLLIN: the message that says so is there to read |
| `fd` is not open | POLLNVAL |
| `fd` is negative | left out |
| more than 16 files, as many as a thread can have open | EINVAL |
| a stream linked below a multiplexer | EINVAL |
| a bad address | EFAULT |
| a signal | EINTR |
| `ms` is 0 | it does not wait |
| `ms` is -1 | it waits without an end |
| `ms` is more | at least so long, up to the next clock tick of 10 ms |

`poll(NULL, 0, ms)` is a sleep. What the call has to remember stands on the thread's own kernel
stack, 16 files at most, so memory cannot be missing.

**`select` is a function of the C library,** as in Solaris, select(3C). It makes one array of the
three sets, calls `poll`, and puts the answers back into the sets. A file that is not open is EBADF
there.

**Test.** A new self-test `poll`: each line of the table; a pipe that has data, is full, has room
again, is closed; a TCP connection that is full, has room again, is closed, is reset; two files at
once; 100 ms last at least 100 and at most 120 ms; `select` with its three sets, with a file that is
not open, and when the time is over. Thread switches a second, before and after.

**Risk.** Small. The clock tick gets the one comparison.

*Built on 2026-12-31. What is different from the text above, or was found:*

- *A file on a disk also says POLLRDBAND and POLLWRBAND to whoever asks for them. select(3C) says that
  such a file is always ready in all three sets, and the third set asks for POLLRDBAND.*
- *Every time below 0 means "without an end", not only -1.*
- *A directory cannot be opened in kappara, so that case could not be tried. A disk was tried by hand,
  with `/dev/vioblk0`: the machine in which the self-tests run has none.*
- *Nothing in kappara sends a hangup message (`M_HANGUP`) while a program waits. When a telnet connection
  is cut, its programs get SIGHUP as before, and the terminal's stream goes on for the next caller.*
- *Thread switches a second in QEMU: 392 at rest, 391 while a program waits in `poll`, 487 while one reads
  with a time limit.*

### Step 4: the programs use poll, and I_SRDTMO goes

For example `dhcpagent`, which asks again after two seconds:

```diff
  /* main() */
- 	ioctl(fd, I_SRDTMO, 2000);

  /* exchange() */
+ 	struct pollfd in = { .fd = fd, .events = POLLIN };
  	for (;;) {
- 		ssize_t r = read(fd, rbuf, sizeof(rbuf));
+ 		ssize_t r = poll(&in, 1, 2000) > 0 ? read(fd, rbuf, sizeof(rbuf)) : 0;
  		if (r <= 0) break;	/* timeout -> resend */
```

So do `ping`, `ntpd`, the name lookup of the C library, `do_close` in `cmd/tpi.h`, `load` and the
self-tests. `ntpd` and `load` sleep with `poll(NULL, 0, ms)`, not on a file that nobody writes to.

`read` and `getmsg` then wait in one function without a time limit. `getmsg` answers a signal with
EINTR, as `read` does and getmsg(2) says. Today it says only -1.

**Test.** `ping`, `host`, `dhcpagent` and `ntpd` with a network that answers, one that does not and
none. Thread switches a second while `ntpd` waits: today 97 more than without it. The clock against
the PC's: today 0.005 s behind.

**Risk.** Small, but many places. A program of somebody's own that uses `I_SRDTMO` gets -1 from it
and then waits without an end. It has to be changed to `poll`.

*Built on 2026-12-31. What is different from the text above, or was found:*

- *`load` calls `poll` only when a read with `O_NONBLOCK` has found nothing. With a `poll` before every
  read `load streams push` counted 25 % less, and that would look like a slower kernel.*
- *`telnetd` is a thread of the kernel. A signal to such a thread stays there for ever, and the sleep of
  step 3 would then end at once, again and again. So `telnetd` sleeps without looking at signals, as
  with cv_timedwait(9F).*
- *One file more than the list below has: `man/ntpd.txt` said that kappara notices an answer up to 0.01
  seconds late.*
- *`ping`, `host`, `ntpdate` and `dhcpagent` say the same as before and need as long for it, with each of
  the three networks.*
- *While `ntpd` waits there are 3 thread switches a second more than without it. After a start the clock
  is 0.3 ms behind the time server's, before 4.7 ms (eight starts each).*

## What stays different from System V

- POLLPRI, POLLRDBAND and POLLWRBAND are taken but never come: kappara's messages have no priority.
  POLLERR never comes: the stream head does not know `M_ERROR`.
- There is no `ppoll`, `pselect`, `/dev/poll` or `I_SETSIG`.
- A read of `/dev/null` never comes back, where Unix says end of file at once. So `poll` does not
  call it ready to read. That is an old fault of the driver, found while this was written.
- `telnetd` rests 200 ms by the clock before it closes, and `do_close` 100 ms, because `close` does
  not wait for data. That and the rest of the list in ADR-0038 stay.

## Files

**Files, 49 in all:**

- Kernel: `uts/os/io/poll.c`, `include/kappara/io/poll.h` (new), `uts/aarch64/trap.c`,
  `uts/aarch64/switch.S`, `uts/os/proc/sched.c`, `include/kappara/proc/sched.h`,
  `uts/os/proc/signal.c`, `include/kappara/proc/signal.h`, `uts/os/user/user.c`,
  `uts/os/io/streams.c`, `include/kappara/io/streams.h`, `uts/os/io/stream_head.c`,
  `include/kappara/io/stream_head.h`, `uts/os/io/modeldev.c`, `uts/os/net/tcp.c`,
  `uts/virt/telnetd.c`, `include/kappara/fs/vfs.h`, `uts/os/proc/syscall.c`,
  `include/kappara/abi/syscall.h`
- C library: `lib/libc/src/poll.c`, `lib/libc/include/poll.h`, `lib/libc/include/sys/select.h`
  (new), `lib/libc/include/sys/time.h`, `lib/libc/include/stropts.h`, `lib/libc/aarch64/internal.h`,
  `lib/libc/src/resolv.c`
- Programs: `cmd/dhcpagent.c`, `cmd/ntpd.c`, `cmd/ping.c`, `cmd/load.c`, `cmd/tpi.h`, `cmd/test.c`
- Build: `Makefile`
- Manual: `man/poll.txt`, `man/select.txt` (new), `man/syscalls.txt`, `man/develop.txt`
- Documents: `docs/ARCHITECTURE.md`, `docs/DLPI.md`, `docs/PROCFS.md`, `docs/DEVELOP.md`,
  `docs/SHELL.md`, `docs/APP.md`, and in `CLAUDE.md` the number of self-tests, 39
- A line on the change: `docs/adr/0037-a-full-pipe-makes-its-writer-wait.md`,
  `docs/adr/0038-streams-get-system-v-flow-control-in-small-steps.md`
- This ADR, its link in `.claude/rules/`, its line in `docs/ADR.md`

**Not changed:** anything in `ios/`, the disk, both schedulers' rules, the network cards' drivers,
what Linux programs can call.

**Done means,** after the last step, with one core and with four:

| check | what has to come out |
|---|---|
| the four rows of the first table, measured in the same way | less than 1 ms, and all 12 MB |
| `load net send` (1 and 25 connections), `load streams pipe`, `load sched switch`, `load proc signal`, three rounds each | not slower than before; the numbers are told |
| `make test`, `make smoke-ami`, `make smoke-emu` | pass |

*Measured on 2026-12-31 in QEMU. The first number is that of the kernel before this ADR:*

| | 4 cores | 1 core |
|---|---|---|
| a byte through `delay` and back | 10.3 ms, 0.009 ms | 10.3 ms, 0.008 ms |
| there and back through two pipes, with a time limit | 10.2 ms, 0.05 ms | 10.3 ms, 0.05 ms |
| 12 MB through `upper` to a PC that begins late | 2.8 MB arrive, all arrive | the same |
| `load net send -j 1` | 8.9 MB/s, 22.5 MB/s | 9.0 MB/s, 26.6 MB/s |

- *With one core nothing is slower: 25 connections, pipes, thread switches, signals.*
- ***In QEMU with four cores two loads are slower: 25 connections by 19 %, and signals by 5 %, give or take 3
  and 4.*** *The kernel does not do more: counted in instructions, steps 3 and 4 change no load by more than
  2 %. But the programs change their core more often: for each signal there are 6 % more thread switches. When
  they do that is a rule of the scheduler, and this ADR changes none. Tried with three other lines in
  `sched.c`, signals are 40 % faster and pipes twice as fast. That needs an ADR of its own.*
- *Pipes are as fast as before, with four cores too: 2 % less, give or take 4.*
- *In the app's emulator with four cores pipes and signals are as fast as after step 2.*
- *`load` itself has changed. On one and the same kernel, with four cores, it shows 11 % less for pipes than the
  old one. So its older numbers do not compare with new ones.*

## Consequences

- The planned recording can wait between two records without waking 100 times a second and counting
  itself.
- A program can wait for the keyboard and the network at the same time.
- Three numbers for calls of kappara's own are left, 54 to 56. From 57 on Linux's numbers are in
  use.

## Alternatives

- **Only the read with a time limit,** step 4 of ADR-0038. Smaller, but it keeps a call that no Unix
  has, and the data that a module on TCP loses.
- **A poll that looks at every clock tick.** That is the fault again.
- **Waking the writer straight out of `getq`,** as `made_room` does since ADR-0037. Step 1 would not
  be needed. But it is not System V's way, and a module with a service routine would still wait for
  the tick.
- **`select` as the system call.** That is BSD's way. In System V and Solaris the system call is
  `poll`, and `select` stands in the library on top of it.

Unix before: `select` came with 4.2BSD, `poll` with System V Release 3.
