---
id: ADR-0074
title: Snapshot records everything, and Play plays all of it
status: accepted
date: 2027-01-01
paths:
  - "include/kappara/core/ftrace.h"
  - "uts/os/core/ftrace.c"
  - "uts/virt/virtio_console.c"
  - "ios/emu/dev/virtio_console.c"
  - "ios/app/runq.c"
  - "ios/app/runq.h"
  - "ios/app/Machine.m"
  - "ios/app/Parts.m"
  - "ios/app/SchedulerPage.m"
  - "ios/app/SchedulerView.m"
---

# ADR-0074: Snapshot records everything, and Play plays all of it

## Context

- Snapshot on the screen Scheduler stops after 2,048 steps, and system calls are not in it one by one.
- Play picks 20 to 30 moments of them so that it is over in time.  All the rest happens at once in between.
- The owner: "replay must play everythig from sampsnhot", "if snapshot has a lot of dietals then need to provide maybe
  slider i can control speed and wjat part of it to watch/play but no shortcuts", "also snapshot must capture
  everything!!!!", "part should be range not one control".

## Decision

### 1. Snapshot records everything

*Changed by [ADR-0076](0076-the-most-urgent-one-has-the-core.md) on 2027-01-02: it ends after one second or about 10,000
steps, whichever comes first.  Until then it records everything, as here.*

For one second it does what one can type too:

```
ftrace buffer_size_kb 48000
ftrace set_event irq,sched,ipi,syscalls
ftrace off
```

- That is every interrupt, every wake-up, every switch, every call from core to core and every system call.
- There is room for a million lines.  The busiest second in the test needs about 200,000.
- `ftrace dump` then shows the same lines that Play shows.
- New in ftrace: `buffer_size_kb`, as in
  [Linux](https://raw.githubusercontent.com/torvalds/linux/master/Documentation/trace/ftrace.rst); a line when a waiting
  thread gets another priority, as Solaris has it in DTrace; first lines that say who runs and who waits.

### 2. Play plays all of it, one after the other

Nothing is chosen or skipped.  An interrupt that changed nothing lights up too.  A system call turns the ball green until it
is over.

```c
-#define LONGEST  39.0   /* seconds that a replay may take */
-static int chosen(const struct runq *f, int step)
+void runq_goto(struct runq *f, int step);	/* Part */
+	double speed;				/* Speed */
```

### 3. Part is a range

- There are two handles: where the part begins and where it ends.  Play plays only what is between them, every step of it.
- The white line shows where it is now.
- While one holds a handle, the drawing shows that moment.  When the first one is let go, it plays from there.  When the
  second one is let go, it goes on where it was.
- In a busy second, a tiny move on the line is hundreds of steps.  So the further the finger is below the line, the finer
  the handle moves.
- Both sliders appear with Play, and Pause holds the picture, as before.
- At the end the live picture comes back, as before.  Part and Speed stay for the next Play.  A new snapshot starts with the
  whole second.

```c
/* Part: it plays only these */
void runq_part(struct runq *f, int from, int to);
```

### 4. Speed

It starts with every step twice as long as in 2.0.63.  Left is slower still, right goes up to 60 steps a second.  Even then
each step gets a picture of its own.  A quiet second has about 700 steps: about a quarter of an hour at the start speed and
12 seconds at the fastest (worked out, not measured).

### 5. The phone stays awake while it plays

*Added on 2027-01-01, the owner: "yes keep the phone awake while it plays".*  A replay can take longer than the phone waits
before it locks itself.  So it does not lock itself while Play goes on.  On Pause, at the end, and when one leaves the
screen, it may again.

```objc
-	idleTimerDisabled = machine.guests || MemoryTest.shared.works;
+	idleTimerDisabled = machine.guests || machine.replays || MemoryTest.shared.works;
```

### What stays

The drawing, the colours, the keys, and how an interrupt is shown.  While it plays, the sliders take the place of the bars
"Core time".

## Files

| What | Files |
|---|---|
| kernel | `uts/os/core/ftrace.c`, `include/kappara/core/ftrace.h`, `uts/os/proc/sched.c`, `include/kappara/proc/sched.h`, `uts/virt/virtio_console.c`, `user/init.c` |
| the app | `ios/app/runq.c`, `runq.h`, `SchedulerPage.m`, `SchedulerView.m`, `SchedulerView.h`, `Parts.m`, `Parts.h`, `Machine.m`, `Machine.h`, for point 5 `Dashboard.m` and `Dashboard.h`, `ios/emu/dev/virtio_console.c`, `ios/emu/emu.h`, `ios/release` (65, then 66) |
| checks | `tools/test-status.c`, `tools/check-screens.py`, `tools/test-app.sh`, `tools/check-border.py` |
| texts | `docs/FTRACE.md`, `docs/APP.md`, `docs/SHELL.md`, `docs/PROCFS.md`, `docs/ARCHITECTURE.md`, `man/ftrace.txt`, `man/phone.txt`, `docs/ADR.md`, notes in ADR-0052, 0067 and 0073, this ADR and its link |

## Tests

1. Compile and link here: seconds.
2. One start in the app's machine, about a minute: the three lines above, then `ftrace dump`.  It shows that the lines are
   right.
3. `make check-status`, about 2 minutes (a guess).  ftrace and the scheduler's own record of the same second must say the
   same.  Every line must be seen once, in order.  A jump with Part must show the same as playing up to there.  Play shows
   exactly the steps between the handles.
4. GitHub's usual tests, with a picture of the sliders.  The version does not wait for them.
5. The owner: Snapshot, Play, both sliders.
6. The owner, for point 5: Play goes on for longer than the phone waits before it locks itself, and the phone stays on.

## Consequences

- If ftrace is on in the terminal, Snapshot ends it, as every new command of ftrace does.
- Disk requests are not in it, because this drawing has no place for them.  They are in Files.
- A queue with more than ten threads still shows eight and a number.
- `/proc/dispq` stays for now, because kappara's own tests read it.

## Alternatives

- **Make `/proc/dispq` bigger.**  Less work, but a second recorder beside ftrace.

## When it was built

**The kernel half**, pushed first:

- **Test 2** passed.  The lines come in the right order, from who has a CPU at the beginning to the end.
- **Test 3** passed for what the kernel writes down: in six snapshots, with both schedulers, ftrace and `/proc/dispq` have
  the same steps of each thread and the same interrupts of each core, as long as `/proc/dispq` has room.  The second with
  four threads that write files has 219,678 lines.
- It found one fault: a CPU at rest was `<idle>` with a number of its own.  Now each is `<idle>-0`, as in Linux.
- The drawing needs more than the names, so the lines of `sched` say it at their end: how much of its turn a thread has
  used, and with EEVDF what it is owed and when its deadline is.  Linux has no such words.
- The first lines have those that sleep, too.
- A thread that waits for the end of another one now has its line `sched_wakeup` too.  It was missing.
- While somebody reads `/proc/ftrace`, nothing is written down, as in Linux (`pause-on-trace`).
- In Linux each CPU has a buffer of this size.  kappara has one for all, so the order is exact.
- One file that is not in the list above: `uts/os/fs/procfs.c`.  The text of a million lines is made while it is read, and
  not all at once.

**The app half**, version 2.0.65:

- **Test 3** passed for the app too.  The six seconds have from 700 steps, at rest, to 219,678.  Each step was seen once and
  in order, 24 jumps showed the same as playing up to there, and a part began and ended exactly at its handles.
- At the start speed 220 steps took 163 to 313 seconds of the test's clock.  So a second at rest takes up to 16 minutes.
- Yellow and pink can be on at the same core together.  Each has its own line to a box now.
- When more than a million lines were needed, or somebody else used ftrace at that moment, there is nothing to play, and the
  card says why.
- A page of memory that a program gets is no system call: the ball stays blue.
- While a long part plays, the iPhone can lock itself.  After that it goes on where it was.  *Not since 2.0.66: point 5.*
- Files that are not in the list above: `tools/ci-changed.sh`, so that a change of `ftrace.h` builds the app again;
  `ios/app/main.m`, a comment; a note in ADR-0032.

**Version 2.0.66** has point 5, and repairs what test 4 found in 2.0.65:

- On the simulated iPhone five snapshots passed.  On the iPad mini, which GitHub's Mac had only just started, Snapshot said
  "no answer".  kappara needed more than two seconds for `buffer_size_kb`, and the app waits no longer for an answer: behind
  that question "Switch off" waits, and kappara may have crashed.  A command of ftrace that kappara has got may take a minute
  now.
- The app then left the 48 MB taken.  When a snapshot fails, it sends `ftrace off` now.
- The lines Part and Speed were hidden in a way that `ios/app/Parts.h` forbids, because iOS may then leave their place empty.
  In the picture of the iPad it did not.
