---
id: ADR-0052
title: the replay shows one IRQ at a time
status: accepted
date: 2027-01-01
paths:
  - "uts/os/proc/sched.c"
  - "uts/os/fs/procfs.c"
  - "include/kappara/proc/sched.h"
  - "ios/app/runq.*"
  - "ios/app/SchedulerView.*"
  - "ios/app/SchedulerPage.m"
  - "tools/test-status.c"
  - "tools/check-screens.py"
---

# ADR-0052: the replay shows one IRQ at a time

## Context

In GitHub's test of 2.0.45, one second had 1,066 steps and 435 IRQs, and the replay squeezed them into 17
pictures.  In each picture, every core marks the first IRQ that did something there, and then all threads
move at once.  So the yellow and the movement often have nothing to do with each other.

This is the fourth of the small parts about interrupts, after the page CPU (ADR-0051).

## Decision

### 1. What one sees

1. Everything before the IRQ moves, without yellow.
2. Then only this IRQ.  Its box, the line and the core turn yellow.  The threads it woke get a yellow ring
   and go to Ready.
3. If the core changes its thread because of it, that comes next.  Then the yellow goes out.

- **While it is yellow,** nothing else moves, except that a queue closes up.
- **When the clock ends a turn,** the core turns yellow, its thread goes to Ready and the next one comes.
  There is no ring, because nobody was woken.
- **The boxes** get the IRQ number, so that one can compare them with `cat /proc/intr`.

**Which IRQs:** each one that did something is shown at least once, with every process it woke.  After that,
the replay stops where it stops today.  If an IRQ made that change, it is shown alone.  The boxes still
count all of them.

*Changed by [ADR-0074](0074-snapshot-records-everything.md) on 2027-01-01: Play shows every step of the snapshot, one
after the other, and takes them from ftrace.  An IRQ that changed nothing is yellow too, and what another core does
meanwhile comes in between.*

### 2. The kernel says which IRQ put a thread into its queue

`sched.c` already counts how many threads an IRQ put into a queue.  One new line writes down which IRQ it
was:

```c
if (what == DISP_QUEUE) {
	i->ds_owed++;
	s->ds_cpu = i->ds_pri + 1;	/* new */
}
```

`cat /proc/dispq` then has it at the end of the line (example):

```
13978 intr  29  - 0 29 clock 2
13985 queue  1 60 -  0 kernel clock
13987 queue  9 60 -  0 kernel clock
```

This layout is kappara's own.  [FreeBSD's scheduler
record](https://lists.freebsd.org/pipermail/svn-src-all/2009-January/003693.html) and [Solaris's
DTrace](https://docs.oracle.com/cd/E23824_01/html/E22973/sched-provider.html) also record wake-ups.  Both
are known only from a web search.

### 3. The app takes only the steps of this IRQ

In `runq.c` the rule "first IRQ in the picture" goes.  The replay stops before an IRQ and then takes only
the steps that this IRQ made:

```c
while (is->step + n < r->steps
    && r->step[is->step + n].by == i)
	n++;
```

## Files

| What | Files |
|---|---|
| kernel | `uts/os/proc/sched.c`, `uts/os/fs/procfs.c`, `include/kappara/proc/sched.h` |
| the app | `ios/app/runq.h`, `ios/app/runq.c`, `ios/app/SchedulerView.h`, `ios/app/SchedulerView.m`, `ios/app/SchedulerPage.m`, `ios/release` (46) |
| checks | `tools/test-status.c`, `tools/check-screens.py` |
| texts | `docs/PROCFS.md`, `docs/ARCHITECTURE.md`, `docs/APP.md`, a line in ADR-0047, `docs/ADR.md`, this ADR and its link |

`uts/virt/gic.c` and `uts/virt/timer.c` are not touched.

## Tests

No new one is written.  Two existing checks change:

- `tools/test-status.c` demands today's yellow.  Its new rule: while it is yellow, only the threads move
  that kappara wrote down for this IRQ.
- `tools/check-screens.py` expects the numbers in the boxes.

Before the version is sent:

1. kappara is built, up to 4 minutes.  That shows that it compiles.
2. It is started once in the app's machine, under a minute, with `cat /proc/dispq` and `test dispq`.  That
   shows that the new word is there, and that kappara's own test can still read the record.
3. `make check-status` once, under a minute.  It plays real snapshots and looks at every picture.  That
   finds a crash or a wrong yellow before the owner gets it.

GitHub's usual tests run after the push.  The phone does not wait for them.

The owner checks on the phone:

1. Open the dashboard once, then `cat /proc/intr`: the numbers of `uart_rx` and `tcp_rtx` at 30, and of
   `monitor` at 77.
2. Scheduler, Snapshot, Play.  At `30 clock`, `uart_rx` and `tcp_rtx` light up.  At `77 console`, `monitor`
   does.
3. `load -t 60 cpu &`, then Snapshot and Play again: now the clock ends a turn too.

## Consequences

- Between two IRQs, many steps still move at once, without yellow.
- If another core did something in the same few microseconds, that IRQ is only counted.
- With very many threads, 26 seconds are not enough.  (Since [ADR-0073](0073-the-app-fills-the-ipad.md) it is 39
  seconds, and every moment takes half as long again.)  Then each IRQ is shown once, or in the worst case
  none.  *Found when it was built: with the System V scheduler, nine busy threads were enough for that in
  one of six snapshots.*
- Once a second the clock also lifts waiting threads into a higher queue.  They get the ring too.
- Yellow is only in the replay, not in the live picture.
