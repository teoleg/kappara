---
id: ADR-0076
title: The most urgent one has the core, and a snapshot ends by itself
status: accepted
date: 2027-01-02
paths:
  - "include/kappara/proc/sched.h"
  - "uts/os/proc/sched.c"
  - "uts/os/proc/syscall.c"
  - "uts/aarch64/trap.c"
  - "include/kappara/core/ftrace.h"
  - "uts/os/core/ftrace.c"
  - "ios/app/runq.c"
  - "ios/app/Machine.m"
  - "tools/test-app.sh"
---

# ADR-0076: The most urgent one has the core, and a snapshot ends by itself

## Context

- A woken thread waits up to 10 ms for the clock, even if it is more urgent than the one on the core.  In the owner's video,
  3 (priority 60) waited while priority 0 computed.
- A process that loses its core goes to the end of its queue, even if its turn isn't over.
- Since 2.0.65 a process in a system call stays blue until Core 0 takes it.
- A snapshot can have over a million steps, and the app's own questions are in it.
- 61 and 63 waited while Cores 1 and 2 rested, because only Core 0 may run kernel code (ADR-0006).

What the manual says:

- **ts_dptbl(5):** "The dispatcher always selects for execution the process with the highest global scheduling priority in
  the system."
- **priocntl(2), real-time class:** who is preempted "remains at the front of the queue (with whatever time is remaining in
  its time quantum)".
- **Not in the manual, from Claude's memory:** normal processes go to the front too, and the kernel sets a flag, `runrun`, so
  the core changes on the way back to user code.

## Decision

**1. A woken thread that is more urgent gets Core 0 at once.**  It no longer waits for the clock.

```diff
 dispq_push():  a thread was woken
+ if (t->t_pri > MASTER->cpu_thread->t_pri)
+     MASTER->cpu_runrun = 1;

 intr_end():  the interrupt is over
+ if (c->cpu_runrun && c->cpu_thread->t_in_user)
+     kthread_preempt();
```

**2. The same on Cores 1 to 3.**  Until now a more urgent process waits there until a turn ends, up to 50 ms.

```diff
 dispq_notify():  no core rests
+ least = core with the least urgent process
+ if (first waiting process is more urgent)
+     call_core(least);
```

**3. A displaced process goes to the front of its queue** and keeps the rest of its turn.  If its turn is used up, it goes to
the end, as before.

```diff
 switch_to_next():  prev makes room for next
+ prev->t_front = prev->t_in_user && !turn_over
+              && next->t_pri > prev->t_pri;
```

ftrace writes `prev_state=R+` for it, as Linux does, and Play puts the ball at the front.

**4. Green from the call on.**  The kernel writes `sys_enter` where the process makes the call.  The ball stays green in the
queue and turns blue when its user code goes on.

```diff
 trap_dispatch():  a program enters the kernel
+ if (events_asked()) syscall_begins(tf);
  sched_enter_kernel();   /* to Core 0 */
```

Limit: a process that needs a new page of memory is green while it waits for Core 0.  The short work on that page stays blue,
because ftrace has no event for its end.

**5. A snapshot ends after one second or 10,000 steps**, whichever comes first.  Nothing before that is left out, and the card
says how long it was.

```diff
-ftrace buffer_size_kb 48000
+ftrace buffer_size_kb 480
+ftrace trace_options nooverwrite
```

| Load | Steps a second | 10,000 steps last |
|---|---|---|
| at rest | 700 | the whole second |
| 4 write files, Claude's computer | 220,000 | 45 ms |
| the owner's iPhone | over 1,000,000 | under 10 ms |

Playing all 10,000 takes about 3 minutes at the fastest speed.

**6. The app asks nothing while it records.**  Only its own "on" and "off" are still in the snapshot.

## Still not System V after this

- Only Core 0 runs kernel code (A below).
- Equal priorities take turns every 10 ms on Core 0, but every 50 ms on the others.  That goes with A.
- With EEVDF all processes have one priority, so points 2 and 3 don't apply there.

## Next, each with its own text and the owner's yes

- **A. Kernel code on all four cores: the main repair.**  Each part of the kernel gets its own lock, as in SVR4/MP and Solaris.
  With one big lock, still only one core at a time would be in the kernel, and the picture would look the same.  Six steps:
  simple calls; files; pipes and signals; memory; STREAMS and TCP; fork and exec.
- **B. No useless wake-ups.**  The clock wakes 1 and 9 a hundred times a second for nothing.  In one record at rest, that was
  343 of 347 steps.

## Files

| Part | Files |
|---|---|
| kernel | `uts/os/proc/sched.c`, `include/kappara/proc/sched.h`, `uts/aarch64/trap.c`, `include/kappara/arch/trap.h`, `uts/os/proc/syscall.c`, `uts/os/core/ftrace.c`, `uts/os/fs/procfs.c` |
| the app | `ios/app/runq.c`, `runq.h`, `SchedulerPage.m`, `Machine.m`, `ios/release` (67) |
| tests | `cmd/test.c`, `tools/test-status.c` |
| texts | `docs/ARCHITECTURE.md`, `docs/FTRACE.md`, `docs/PROCFS.md`, `docs/APP.md`, `docs/ADR.md`, `man/ftrace.txt`, `man/scheduler.txt`, a note in ADR-0074, this ADR and its link |

`uts/virt/gic.c` and `uts/virt/timer.c` are not touched.

## Tests

| Test | What it shows | Time |
|---|---|---|
| `make check-status`, here | Play and kernel agree.  New in it: the front of the queue, and a snapshot of four writers that stops at its limit without a gap | 45 s |
| `test dispq`, here | New in it: a displaced process goes to the front | seconds |
| `test queues`, `turn`, `eevdf`, here | unchanged, still pass | about 30 s (a guess) |
| `load sched switch`, `net send`, `fs write`, here, before and after | what the extra switches cost; the owner gets both numbers | about 1 min |
| One run at GitHub | the list in ADR-0075 | about 15 min |
| The owner: `load -t 60 -j 4 fs write &`, Snapshot, Play | green from the call on, and the snapshot ends by itself | |

## Consequences

- Core 0 switches more often.
- What happens after the limit is not in the snapshot.

## Alternatives

- **2,000 steps:** about half a minute at the fastest speed, but only 9 ms with four writers.
- **Only point 1:** then each wake-up would cost the displaced process its turn.

## When it was built

**The tests here** passed:

- `check-status`, 44 seconds.  Ten thousand steps of four writers lasted 50 to 80 ms.
- `test dispq`: 24 to 30 times in 0.3 seconds a process went to the front.  `queues`, `turn` and `eevdf` are as before.
- The loads, before and after: `sched switch` 161,454 and 163,732 wake-ups a second, `net send` 9.5 and 12.4 MB/s, `fs write`
  84.0 and 83.6 MB/s.

**What is different from the text above, or was not in it:**

- To the front goes everybody who has to leave before his turn is over, not only when the next one is more urgent.  Core 0
  gives way to a process that needs the kernel also when that one is less urgent, as before: no other core can run it.
- A process that nobody equals goes on when its turn is over.  Until now it had to leave even for a less urgent one.
- Once a second the busy processes go up to 25 (ADR-0033).  Those that have a core do so at the same moment now as those
  that wait, and not at their next tick.  Else those that waited displaced them, and the core time of eight equal processes
  beside one that naps was less even: 272 to 504 ms in a second.  Now it is 363 to 438, and before this ADR it was 365 to
  454.
- `sys_exit` is always on Core 0, and is also there for a call that had begun before the snapshot.  `fork` and the return
  from a signal have both lines now.
- A new process, after `fork` or `exec`, is like one that needs a page: green while it waits for Core 0, and blue as soon as
  it has it.
- In Linux `R+` only says that a thread was displaced.  Here it says too that it goes to the front of its queue.
- The buffer has room for 10,293 lines, and the first ones, which say where everybody is, are among them.
- While it records, the other screens stand still, for the whole second also when the buffer is full before that.
- The app sets `overwrite` again at the end.  As in Linux that leaves the buffer as it is, so `ftrace dump` shows the lines
  of the snapshot as before.
- Files that are not in the list above: `include/kappara/core/ftrace.h`, one byte that says "this one went to the front";
  and `tools/test-app.sh` with a note in ADR-0075, which the owner allowed together with this ADR ("yes to both").
- The limit above speaks of a new page of memory.  That was wrong: in kappara a program gets its pages when it asks for
  them.  What stops it in that way is its first calculation with decimals, when the kernel gives it the registers for them.

**At GitHub**, version 2.0.67: everything passed but `poll` on the Mac, which ADR-0077 repairs.  The app was at Apple 15
minutes after the push.  Gemma needed 11 of them for the texts that had changed.
