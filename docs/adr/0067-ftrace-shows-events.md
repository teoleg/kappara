---
id: ADR-0067
title: ftrace shows events
status: accepted
date: 2027-01-01
paths:
  - "uts/os/core/ftrace.c"
  - "include/kappara/core/ftrace.h"
---

# ADR-0067: ftrace shows events

## Context

This is part 2 of 4 (ADR-0065).  Part 1 shows which functions run.  An event says what happened: an IRQ came, a program was
woken, a core went to another program, a program called the kernel, a disk was asked.

## Decision

### 1. What one types and sees

**What does an IRQ do to a program?**

```
ftrace set_event irq,sched ping
ping google.com 1
ftrace dump
```

In the middle of what comes:

```
ping-39 [000] 84.101210: sched_switch: prev_comm=ping prev_pid=39 prev_prio=30 prev_state=S ==> next_comm=<idle> next_pid=0 next_prio=-1
<idle>-0 [000] 84.120934: irq_handler_entry: irq=76 name=virtio_net_irq
<idle>-0 [000] 84.120961: sched_wakeup: comm=ping pid=39 prio=30
<idle>-0 [000] 84.120963: irq_handler_exit: irq=76 ret=handled
<idle>-0 [000] 84.120966: sched_switch: prev_comm=<idle> prev_pid=0 prev_prio=-1 prev_state=R ==> next_comm=ping next_pid=39 next_prio=30
```

`ping` sleeps.  IRQ 76 comes from the network and wakes it.  The core goes to `ping`.  The numbers are examples.

**What does a program ask the kernel?**  `ftrace set_event syscalls cat`, then `cat /etc/TIMEZONE`:

```
cat-41 [000] 90.400150: sys_read(3, 404000, 400)
cat-41 [000] 90.400190: sys_read -> 0x130
```

**Together with part 1.**  After `ftrace set_event block` and `ftrace function_graph sys_read_impl cat` the events stand
between the functions:

```
0)           |         /* block_rq_issue: vioblk0 R 5 + 1 */
0)           |         vioblk_strategy() {
```

| Group | Events | They say |
|---|---|---|
| `irq` | `irq_handler_entry`, `irq_handler_exit` | an IRQ came; its handler is done |
| `sched` | `sched_wakeup`, `sched_wakeup_new`, `sched_switch` | a thread was woken; is new; a core goes to another one |
| `ipi` | `ipi_send_cpu` | a core calls another core |
| `syscalls` | `sys_enter`, `sys_exit` | a program calls the kernel; what it gets |
| `block` | `block_rq_issue`, `block_rq_complete` | a disk is asked; it is done |

One may also name a single event.  Without a program one gets the events of all.  `ftrace set_event` alone: no events any
more.  `off`, `on`, `reset` and `dump` stay as they are.

### 2. How it works

While nobody asks, an event costs one look:

```c
#define trace(event, ...) \
	do { if (ftrace_events) ftrace_event(event, __VA_ARGS__); } while (0)
```

Each place where such a thing happens gets one line, for example:

```c
 static void woken(const struct kthread *t)      /* sched.c */
+	trace(SCHED_WAKEUP, t);

 long syscall_dispatch(...)                      /* syscall.c */
+	trace(SYS_ENTER, call, a0, a1, a2);

 static int strategy_and_wait(struct buf *bp)    /* buf.c */
+	trace(BLOCK_RQ_ISSUE, bp);
 	e->d_strategy(MINOR(bp->b_dev), bp);
```

They go into the buffer of part 1.

**Why one names a program.**  The clock comes 100 times a second and wakes two threads each time.  That alone fills the
buffer in about 3 seconds, before one has typed `ftrace dump`.  With `ping` behind, only what concerns `ping` is kept.  The
line of an IRQ waits until this IRQ does something to `ping`, and otherwise it is dropped.

### 3. What is different from Linux

| Linux | kappara |
|---|---|
| one program by its number, and only what happens while it runs | by its name, and with the IRQs that wake it |
| `sched_wakeup` names a core | left out: all threads wait in one queue |
| a disk is two numbers, and its place counts pieces of 512 bytes | its name, and the block as in `/proc/extents` and in Files |
| two events for each system call, with a name for each value | two for all of them, with the first three values |
| `>>` adds an event, `!` takes one away, filters by a condition, triggers | not there: each command says all that one wants |

The names and words of the events are from Linux's headers
[sched.h](https://raw.githubusercontent.com/torvalds/linux/master/include/trace/events/sched.h),
[irq.h](https://raw.githubusercontent.com/torvalds/linux/master/include/trace/events/irq.h),
[ipi.h](https://raw.githubusercontent.com/torvalds/linux/master/include/trace/events/ipi.h) and
[block.h](https://raw.githubusercontent.com/torvalds/linux/master/include/trace/events/block.h), `set_event` from
[events.rst](https://raw.githubusercontent.com/torvalds/linux/master/Documentation/trace/events.rst).  From memory: that the
name of a group is enough, and how events stand between the functions.

### 4. New words in `man ftrace`

> An event says what happened: an interrupt (irq), a thread was woken or a CPU went to another one (sched), a CPU called
> another (ipi), a program called the kernel (syscalls), a disk was asked (block). ftrace set_event irq,sched ping shows
> those of ping, and the interrupts that woke it. Without ping: those of every thread. ftrace set_event alone: no events.

The example with `ping` follows there.

### 5. One more number when `test turn` fails

On GitHub's Mac, in QEMU, `test turn` failed in 2.0.59.  A program that computes waited 8 seconds for the kernel.  After 2
seconds at most the clock's interrupt has to lift it.  Did that interrupt not come?  The log does not say it.  So the test
says it from now on:

```c
+	printf("turn: in these 8 s the clock came %ld times to CPU 0, and has to come about 800 times\n", ...);
```

## Files

| What | Files |
|---|---|
| kernel | `uts/os/core/ftrace.c`, `include/kappara/core/ftrace.h`, `uts/os/proc/sched.c`, `uts/os/proc/syscall.c`, `uts/os/io/buf.c` |
| the test | `cmd/test.c` |
| the app | `ios/release` (61) |
| texts | `docs/FTRACE.md`, `docs/PROCFS.md`, `docs/SHELL.md`, `man/ftrace.txt`, `docs/ADR.md`, this ADR and its link |

`uts/virt/gic.c` and `uts/virt/timer.c` are not touched.

## Tests

Before the version is sent:

1. The changed files are compiled, and a kernel is linked with the AI part of 2.0.60.  Seconds.  It shows that kappara
   compiles, and tests 2 and 3 use it.
2. One start in the app's machine, about 2 minutes: the three examples, with `ping 10.0.2.2 1`, then all events on and
   `test all`.  It shows that the lines are right, and that nothing breaks.
3. `load sched switch` and `load streams pipe` with 2.0.60 and the new kernel at the same moment, 20 times a second each,
   about a minute.  It shows what the look costs.  If it is more than 1 percent, the owner hears it before anything is
   pushed.

GitHub's usual tests run after the push.  The phone does not wait for them.

The owner checks on the phone, in the terminal:

1. The three lines with `ping`: IRQ 76 wakes it.
2. `ftrace reset`, `ping 192.0.2.1 1`, `ftrace dump`.  Nobody has this address.  After 3 seconds IRQ 30, the clock, wakes
   `ping`.
3. `ftrace set_event syscalls cat`, `cat /etc/TIMEZONE`, `ftrace dump`: what `cat` asks the kernel.  Then `ftrace off`.

## Consequences

- The buffer takes 96 KB, today 64.
- The app does not change.  Parts 3 and 4 let it draw these events, and then `/proc/dispq` and `/proc/bio` go.
- What the page Scheduler needs beyond Linux's events, for example the numbers of EEVDF, comes with part 3.

## Alternatives

- **One program by its number, as in Linux.**  Then the IRQ that wakes `ping` is not seen: at that moment `ping` does not run.
