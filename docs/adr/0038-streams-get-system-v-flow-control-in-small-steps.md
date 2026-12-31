---
id: ADR-0038
title: Streams get System V's flow control, in five small steps
status: proposed
date: 2026-12-30
paths:
  - "uts/os/io/streams.c"
  - "uts/os/io/stream_head.c"
  - "uts/os/io/ldterm.c"
  - "uts/os/net/udp.c"
  - "uts/os/net/icmp.c"
  - "uts/os/net/dl.c"
  - "uts/os/net/tcp.c"
  - "uts/os/proc/sched.c"
  - "uts/aarch64/trap.c"
  - "uts/virt/telnetd.c"
  - "uts/virt/virtio_net.c"
---

# ADR-0038: Streams get System V's flow control, in five small steps

## Context

**The issue.** In System V every queue has a limit. Who sends looks first whether there is room, and
who makes room wakes the one that waits. That is flow control. ADR-0037 gives it to pipes. The other
streams still do something else, in five places:

| step | what happens today | how to see it, in QEMU |
|---|---|---|
| 1 | UDP, ping, the raw network card and terminals take data without a limit, also when no program reads | 41 MB of UDP that nobody reads: free memory falls from 242,700 to 198,164 KB. 200 KB typed into a program that does not read: 964 KB |
| 2 | a message that a module keeps for its service routine goes on only at the next clock tick | a byte through the module `delay` needs 10.4 ms, without the module 0.006 ms |
| 3 | a program that writes into a full TCP connection looks at every clock tick whether there is room. `/dev/loop` has no limit | `load net send -j 1`: 9.0 MB/s, and the first core works only a third of the time. 100 MB into `/dev/loop`: free memory falls from 198,164 to 101,632 KB |
| 4 | a read with a time limit (`ping`, `host`, `dhcpagent`) looks at every clock tick whether data has come | a byte there and back through two pipes needs 10.5 ms, without a time limit 0.04 ms |
| 5 | when the network card's list of packets to send is full, its driver stands still with interrupts off, up to 10 ms, and then drops the packet | 20,000 packets as fast as possible: 2 found the list full, the longest stop was 1.2 ms, none was lost |

**Only step 1 protects the system:** without it, data that nobody reads can fill the memory, and
then no program can work. Steps 2 to 5 take away waiting. Nothing breaks without them.

**System V's words,** from the manual pages of illumos:

- canputnext(9F): "Drivers and modules should call these routines to ensure that room on the next
  queue exists before calling putnext(9F)."
- udp(4P): "Arriving datagrams which will not fit within its high-water capacity are silently
  discarded."
- termio(4I): "When the input limit is reached, all the characters saved in the buffer up to that
  point are thrown away without notice."
- srv(9E): a service routine "will happen before any user level process are run".
- getq(9F): "If an attempt was made to write to the queue while it was blocked by flow control,
  getq() back-enables (restarts) the service routine once it falls below the low water mark."

## Decision

*On 2026-12-31 [ADR-0044](0044-a-program-waits-with-poll.md) built steps 2, 3 and 4, and `poll` with
them. Steps 1 and 5 are open.*

Five steps, in this order. **Each one is built only after its own yes, as one commit, with its own
test in QEMU.** Nothing is built or tried so far. The lines below show what would change. If a step
needs something else when it is built, that is shown first.

### Step 1: a limit for what nobody reads

**Where.** Nobody who sends up to a program looks for room: `deliver_unitdata_ind` in
`uts/os/net/udp.c`, `icmp_rq_putp` in `icmp.c`, `dl_input` in `dl.c`, `ldterm_deliver_line` and the
raw mode in `uts/os/io/ldterm.c`. kappara has no `canputnext`.

**Change.** System V's function, in `uts/os/io/streams.c`:

```c
/* canputnext(9F): is there room in the next queue?  A queue without a service
 * routine keeps nothing, so the one behind it counts, as in canput(9F). */
int canputnext(queue_t *q)
{
	q = q->q_next;
	while (q->q_next && !q->q_qinfo->qi_srvp)
		q = q->q_next;
	return !(q->q_flag & QFULL);
}
```

UDP, ping and the raw card discard what does not fit:

```diff
+ if (!canputnext(q)) {		/* udp(4P): silently discarded */
+ 	freemsg(body);
+ 	return;
+ }
```

A terminal throws away what was typed and not read:

```diff
+ if (!canputnext(q))		/* termio(4I): the limit is reached */
+ 	send_up_flush(q);	/* M_FLUSH with FLUSHR, which the stream head knows */
  putnext(q, up);
```

**Limit.** 16 KB, the stream head's own, as for a pipe.

**Test.** The two measurements of the table end with the memory as before. A datagram that fits
still arrives. Ctrl-C still ends a program that does not read.

**Risk.** Small: nobody waits, so nobody can hang.

### Step 2: service routines run at once

**Where.** `streams_run` runs the waiting service routines. It is called at the clock tick in
`uts/os/proc/sched.c` and in `sys_yield`, nowhere else.

**Change.** It is also called before a program goes on, and before the core rests. In
`trap_dispatch`, `uts/aarch64/trap.c`:

```diff
  /* after an interrupt that came out of a program */
+ if (vec_id == VEC_IRQ_LO64) streams_run();

  /* after a system call */
  __asm__ volatile ("msr daifset, #2" ::: "memory");
+ streams_run();
  sched_leave_kernel();
```

In `sched_idle_loop`, `uts/os/proc/sched.c`:

```diff
  __asm__ volatile ("msr daifset, #2; dmb ish" ::: "memory");
+ streams_run();
  kthread_preempt();
```

With nothing to do it costs one look at an empty list.

**Test.** A byte through `delay` needs less than 1 ms. System calls per second (`load proc signal`,
`load proc fork`) and thread switches (`load sched switch`) stay the same, three rounds before and
after.

**Risk.** Every system call and every interrupt ends in this function, on AWS too. A start on a real
AWS machine is needed before a version with it is relied on there.

### Step 3: a writer is woken when there is room

**Where.** `wait_for_driver` in `uts/os/io/stream_head.c` and `tty_to_tcp` in `uts/virt/telnetd.c`
sleep until the next clock tick and look again. `loop_wq_putp` never looks.

**Change.** Three parts. `canputnext` remembers that somebody found the queue full, and `getq` runs
that one's service routine:

```diff
  /* canputnext() */
- return !(q->q_flag & QFULL);
+ if (!(q->q_flag & QFULL)) return 1;
+ q->q_flag |= QWANTW;
+ return 0;

  /* getq() */
  if ((long)q->q_count <= q->q_lowat) {
  	q->q_flag &= ~QFULL;
+ 	if (q->q_flag & QWANTW) backenable(q);
  }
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

The stream head gets a service routine for its write side, which wakes the writers:

```c
static int sh_wq_srvp(queue_t *q)
{
	kthread_wake_all(&((struct stdata *)q->q_ptr)->sd_writewait);
	return 0;
}
```

TCP says when there is room, in `tcp_flow`, `uts/os/net/tcp.c`:

```diff
- else if (n <= TCP_SND_LOWAT) wq->q_flag &= ~QFULL;
+ else if (n <= TCP_SND_LOWAT && (wq->q_flag & QFULL)) {
+ 	wq->q_flag &= ~QFULL;
+ 	backenable(wq);
+ }
```

Then a pipe, a driver and TCP wait in one and the same function, and `made_room` of ADR-0037 goes
away. TCP's write side gets a service routine too, because `canput(9F)` asks only queues that have
one. `loop` keeps a message in its own queue while there is no room above.

**Test.** `load net send` with 1 and with 25 connections, before and after. A connection that ends
wakes its writer, in each of its ways: closed by the other side, reset, nobody answers. `O_NONBLOCK`
says EAGAIN. `/dev/loop` stops after its limit and loses nothing.

**Risk.** The largest of the five. Today a forgotten wake costs 10 ms, afterwards the program would
hang. The start's own test of `I_LINK` uses `loop` and expects its answer at once, so it changes
too.

### Step 4: a read with a time limit hears its data at once

**Where.** `stream_read` and `stream_getmsg` in `uts/os/io/stream_head.c`, `wait_next_mblk` in
`uts/virt/telnetd.c`. With a time limit the thread sleeps on the clock's list and not on its
stream's.

**Change.** It sleeps on its stream, and the clock wakes it only when its time is over, as
cv_timedwait_sig(9F) does. In `uts/os/proc/sched.c`:

```c
/* Until somebody wakes wq, a signal comes, or it is `when`. */
void kthread_sleep_until(struct wait_queue *wq, unsigned long flags, uint64_t when);
```

The clock takes such a thread off its list in the way `kthread_signal` does it today. When no thread
has a time limit, that costs one comparison.

**Test.** There and back needs less than 1 ms. A limit of 1 second ends after 1 second. `ping`,
`host` and `dhcpagent` work with a network that answers and with one that does not.

**Risk.** Small. It touches the clock tick, so switches per second are measured before and after.

### Step 5: the network card's driver keeps what the card cannot take

**Where.** `virtio_net_tx_bytes` in `uts/virt/virtio_net.c`, the loop with `TX_WAIT_US`.

**Change.** The message stays in the driver's queue, and the card's interrupt "sent" runs the
service routine:

```c
static int eth0_wq_srvp(queue_t *q)
{
	mblk_t *mp;
	while (!tx_full() && (mp = getq(q)))
		eth0_send(mp);
	return 0;
}
```

When the driver's queue is full too, the packet is dropped, as on every network, and TCP sends it
again. ARP and raw frames do not wait: they are dropped at once.

**Test.** 20,000 packets as fast as possible, `make smoke-ftp`, `make smoke-loss`.

**Risk.** Small. Amazon's driver, `uts/virt/ena.c`, is not touched: it does not look at all whether
its list is full, and a repair of that needs tests on AWS.

**No step touches** the disk, the two schedulers' rules, or anything under `ios/`.

Done means, for each step:

- Its fault from the table is gone, measured in the same way.
- Its test passes in QEMU with one core and with four, and `make test` passes.
- `load net send`, `load streams pipe`, `load sched switch` and `load proc signal` are not slower,
  three rounds before and after.

## What stays different from System V

Not part of this decision. Each point needs the owner's word and an ADR of its own.

- **getmsg, putmsg:** `RS_HIPRI` is ignored, `MORECTL` and `MOREDATA` are not told, and after a
  hangup `getmsg` says -1 where System V says 0.
- **poll:** a program cannot wait for two streams at once.
- **ioctl:** `I_STR`, `I_FLUSH`, `I_SRDOPT`, `I_LOOK`, `I_FIND` and `I_NREAD` are missing, and
  `I_PUSH` to `I_UNLINK` have numbers of kappara's own.
- **close:** System V waits up to 15 seconds for each module until its data has gone. kappara does
  not wait. `telnetd` therefore rests 200 ms by the clock before it closes.
- **The limit of UDP** is 56 KB in Solaris, set with a message `M_SETOPTS` that kappara's stream
  head does not know.
- **The serial console** is asked every 10 ms, and TCP's timer thread wakes at every clock tick.
- **IP** is no real multiplexor: the drivers call IP and TCP out of the interrupt.
- **TCP and RFC 9293** differ in a list of points of their own.

## Consequences

- A program that reads UDP too slowly loses datagrams after 16 KB, about 11 large ones.
- Typing that no program reads is thrown away after 16 KB. In raw mode every key is a message of its
  own, so a full terminal can hold about 5 MB of memory. Today there is no end.
- After step 3 a mistake shows as a program that hangs, no longer as one that is 10 ms late. That is
  why every step is a commit of its own and can be taken back alone.

## Alternatives

- **All at once.** A rewrite was begun on a copy on 2026-12-30, and the owner stopped it. Nobody can
  check so much at once.
- **Only step 1.** It takes away the one danger. The rest stays slower than it could be.
- **Leave it.** No program of kappara fills the memory this way today. A program with a mistake can.

Unix before: streams with queues and flow control are from Dennis Ritchie's work for the Eighth
Edition of Research Unix. System V Release 3 made STREAMS of them, with `canput` and service
routines.
