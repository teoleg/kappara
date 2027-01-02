---
id: ADR-0032
title: The scheduler writes down its steps when somebody looks
status: accepted
date: 2026-12-29
paths:
  - "uts/os/proc/sched.c"
  - "include/kappara/proc/sched.h"
  - "uts/os/fs/procfs.c"
  - "ios/app/runq.c"
  - "ios/app/runq.h"
  - "ios/app/SchedulerPage.m"
  - "ios/app/SchedulerView.m"
---

# ADR-0032: The scheduler writes down its steps when somebody looks

## Context

The owner wants a screen that shows threads moving through the run queues to the cores and back ("i
want to vizualize and animate runq").  It must not put weight on the kernel ("make sure careful not to
overwaight kernel").

Today kappara only tells how things are at one moment, in `/proc/ps` and `/proc/cpuload`.  The
scheduler makes 500 to 60,000 steps a second.  What happens between two looks is lost.

## Decision

1. A new file, `/proc/dispq`.  A look at it gives the scheduler's steps since the look before, and who
   runs and who waits now.  Then it begins a new record.
2. A record begins with who runs and who waits.  Then comes each step: *queue* (a thread goes to the
   end of the queue of its priority), *run* (a core takes it), *sleep*, *end*.  With each step stand the
   time in microseconds, the thread, its priority, the core, and how much of its 50 ms it has used.
3. A record ends by itself after 512 steps.  Until the next look the kernel writes nothing down.
4. The steps are written in the two functions that make them, `dispq_push_locked` and `switch_to_next`,
   under the lock that is held there already.  There is no new lock, no new thread and no timer.
5. The app looks only while the screen Scheduler is open, and once when Enter is pressed, so that the
   screen can show how a program began.

## Consequences

- Weight: 3 KB of code and 4 KB of memory.
- Time, measured in the app's emulator on a PC: a step costs 0.1 µs when it is written down and 0.007 µs
  when it is not.  A look costs at most 0.5 ms.  With the screen closed that is less than 1/2000 of one
  core, even under the hardest network load.
- 512 steps are 0.4 s with 8 busy threads, 0.7 s at rest, and 7 to 20 ms under network load.  So the
  screen shows short pieces in slow motion, not everything.  It plays a piece for at most a minute and
  then takes a new one.
- The screen leaves out what lasts less than 1/800 of a piece, which is half a millisecond with 8 busy
  threads.  Otherwise the kernel threads that wake with the clock would fill it.  `/proc/dispq` has them
  all.
- Who looks takes the record.  When the app and a `cat` in the shell look at the same time, each gets the
  steps since the look of the other.
- `cmd/test` gets a test that plays a record: each step must fit what was before it.

## Alternatives

- **Look at `/proc/ps` more often.**  That needs no new kernel code, but a look a second misses almost
  every step.
- **Write down always.**  Nothing is missed, but the kernel pays all the time, also when nobody looks.
- **`ftrace`.**  It needs a special, slower kernel.

*The owner decided on 2026-12-29 that the screen shows in four colours what a thread does ("Both
screens"), so the record says it too.  Each step has one more word: `user`, the thread is in its
program; `call`, it is in the kernel for its program; `kernel`, it is a thread of the kernel; `new`,
it was just made.  On the first core a thread goes into the kernel and comes back without a step.  The
clock looks there, 100 times a second, and when that has changed it writes one more `run`.  The first
line also says how many threads there were when the record began.  A step still takes 8 bytes.*

*The owner decided on 2026-12-29 that the screen shows where the threads are now, and records only
after a tap on Snapshot ("user can click snashot button and it records fixed interval for now and
then user may click play").  This replaces point 5, and the replay that went on by itself.  There is a
second file, `/proc/runq`, which says who runs and who waits now and begins no record.  The app looks
there once a second while the screen is open, and at `/proc/dispq` only for a snapshot: twice, a second
apart.  A record has room for 2,048 steps now, 16 KB, because 8 busy threads make about 1,250 in a
second.  Under network and disk load it can be full after 0.03 s, and the screen says how long its
snapshot is.  The second look begins one more record, which nobody takes.  It ends by itself after
2,048 steps, 0.2 ms of work in all.  A replay takes 26 s at most, and what it leaves out stands in
[`APP.md`](../APP.md).*

*Changed by [ADR-0034](0034-a-second-scheduler-eevdf-and-a-switch.md) on 2026-12-29: with the scheduler
EEVDF a step also says how much time the thread is owed.  A step takes 16 bytes now, a record 32 KB.*

*Changed by [ADR-0047](0047-kappara-writes-down-its-interrupts.md) on 2026-12-31: a record has the
interrupts too, each with what came of it.*

*Changed by [ADR-0074](0074-snapshot-records-everything.md) on 2027-01-01: a snapshot in the app comes from
ftrace, with all that happened in the second.  The app does not read `/proc/dispq` any more.*

Unix before: Solaris has these steps as probes of DTrace's provider `sched` (`enqueue`, `on-cpu`,
`off-cpu`), and they too cost nothing until somebody asks.  `sar -q` of System V shows only the average
length of the queue.
