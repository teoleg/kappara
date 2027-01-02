---
id: ADR-0025
title: "A thread that has waited a second for a CPU gets the priority of one that slept"
status: accepted
date: 2026-12-27
paths:
  - "uts/os/proc/sched.c"
  - "include/kappara/proc/sched.h"
---

# ADR-0025: A thread that has waited a second for a CPU gets the priority of one that slept

## Context

- How a program's thread gets its turn today (`uts/os/proc/sched.c`, the class TS):
  - It starts with priority 30. Each time it has run for 50 ms it loses 5, down to 0.
  - A thread that slept comes back with 30.
  - The next to run is the first thread of the highest priority that has any.
  - That is the time-sharing class of System V Release 4, with two of its numbers (`ts_tqexp`,
    `ts_slpret`).
- **Nothing raises a thread that waits.** System V has two more numbers for that (`ts_maxwait`,
  `ts_lwait`). The comment in `sched.c` says that kappara does not have them yet.
- Only the first CPU runs the kernel (ADR-0006). A thread on another CPU that makes a system call
  goes into the first CPU's queue with the priority it has, and only the first CPU can take it
  from there.
- So a thread that has computed, and is below 30, waits for the kernel as long as threads that
  sleep often keep the first CPU busy. Those stay at 30, because every sleep gives it back.
- **Measured** in QEMU with 4 CPUs, with a test on copies outside the repository (`turn`): 8
  threads pass 4 bytes round through two pipes, 115000 times a second. The thread that started
  them computes for 9 ms, asks the kernel for the time, computes, asks again, for 8 seconds.
  - With the first CPU free (nobody passes bytes) it gets its answer 911 times and never waits
    longer than 11 ms.
  - On `8908f19`, 5 runs: it gets its answer 14 to 53 times. Its longest wait is 3.1 to 7.8
    seconds.
  - With ADR-0022, 4 runs (3 of them with the trial of ADR-0026 as well): 16 to 54 times,
    longest wait 2.8 to 6.3 seconds.
- **Seen in `load net -j 13 -t 8`** with ADR-0022: 2 runs of 37 did not end. `ps` showed the first
  thread of `load` ready at priority 0, with the same 1.99 s of CPU time in every look for more
  than a minute. It never told the others to stop, and 10 connections went on carrying data. Two
  more threads stood ready at priority 20 in the same way.
  - On `8908f19` 44 runs of 44 ended. TCP was half as fast there.
  - With 4 connections, as `make test` runs it, 110 runs of 110 ended.
- A thread that only computes is better off: another CPU takes it when that CPU has nothing above
  it to run. Read in the code, not measured: it waits without limit too when threads at 30 keep
  all CPUs busy.
- Where the answer comes from:
  - Research Unix computed every process's priority again once a second from the CPU time it had
    used, and forgot a part of that time each second. A process that waits gets better by itself.
    4.3BSD kept this.
  - System V Release 4 replaced it with a table for the class TS. Its routine `ts_update` runs
    once a second: a thread that has waited longer than `ts_maxwait` of its row gets the priority
    `ts_lwait` of its row.

## Decision

1. **Once a second the first CPU looks through its queue** (`ts_update`, from the clock).
2. **A program's thread that waits there below priority 30, and already waited there at the look
   before, gets priority 30 and a new 50 ms.** It goes behind the threads that have 30.
3. In System V's words `ts_maxwait` is 1 second and `ts_lwait` is 30, for every priority below
   30. kappara has them as two constants, not as a table.
4. Kernel threads (the class SYS) are not touched.

Done means, measured:

- A new self-test, `test turn`, as above: the longest wait of the thread that computes is under 3
  seconds. Today 2.8 to 7.8, and 8 runs of 9 are over 3.
- `load net -j 13 -t 8` ends 100 times in a row. Today about 1 run in 20 does not.
- `load net` is not slower than today, 10 to 12 MB/s, and `load all` passes.
- `make test` passes whole, with the new self-test.

*Measured when it was built, in QEMU.  `test turn` with 4 CPUs: the longest wait of the thread
that computes was 1.5 to 2.0 seconds in 4 runs, and it got its answer 39 to 85 times.  On the
tree before, with only the self-test added, the longest wait was 1.7 to 6.9 seconds in 9 runs,
and 7 of the 9 were over 3 seconds.  With one CPU: 2.0 seconds in 3 runs; before, the thread
waited the whole 8 seconds in 2 runs of 2.  `load net -j 13 -t 8` ended 100 times of 100 in one
start, with 9.5 to 10.9 MB/s.  `load net` with 4 connections carried 10.8 to 11.0 MB/s in 3
runs, and 10.3 to 10.9 before.  `load all` and the whole `make test`, with 29 self-tests, pass.*

*Trial on a copy outside the repository, with this change:* in 5 runs the thread of `turn` got
its answer 89 to 148 times in 8 seconds, and its longest wait was 1.8 to 2.0 seconds. The 8
threads passed their bytes on 800000 to 930000 times; without the change 880000 to 960000.
`load net -j 13 -t 8` ended 44 times of 44, with 10.7 to 12.6 MB/s. The whole `make test` was
not run on the copy.

## Consequences

- No thread waits longer than about 2 seconds for its turn, however busy the first CPU is. Today
  there is no limit.
- A thread that was raised is still slow while the others go on: in the trial 89 to 148 answers
  in 8 seconds, against 911 with the first CPU free. Threads that sleep often come first, as in
  System V.
- Once a second the first CPU walks the part of its queue below 30 with interrupts masked. With
  some dozens of threads that takes microseconds.
- `ps` shows the priority of a thread that waits go back to 30.
- Different from System V Release 4, and it stays: two numbers instead of a row for each
  priority, and the wait counts from the moment the thread came into the queue, not from the start
  of its 50 ms.
  *Changed by the owner on 2026-12-29: the wait counts from the start of its 50 ms, as in System V.
  So a thread that gets only short turns still waits. ADR-0033 says what showed the need.*
- *Found when it was built:* on the tree of today the wait without the change is shorter than
  the 2.8 to 7.8 seconds of the Context, which were measured on older trees: 2 runs of 9 stayed
  under 3 seconds.  With one CPU a thread that computes got no turn at all while the others
  went on, as the Context reads it in the code.
- *Found when it was built:* the threads of `test turn` read their pipe without a time limit.  A
  read with a time limit (`I_SRDTMO`) looks for data only at the clock tick, 100 times a second.
  Such readers do not keep the first CPU busy, and the self-test passed without the change.
- *Found when it was built:* kappara has no table of timed calls, System V's callout table.  So
  `sched_tick` counts 100 ticks itself and then calls `ts_update`.
  *Changed by ADR-0069 on 2027-01-01: it looks at the clock instead, because ticks can come late.*
- *Added on 2026-12-29 by ADR-0033:* the same look gives every other thread of a program below 25
  the priority 25.
- Not in this decision:
  - that a thread which comes to the first CPU for a system call waits there with the priority
    of its computing (the first alternative)
  - that a thread which leaves the kernel on the first CPU computes on there until the clock
    moves it, up to 10 ms, while others wait for the kernel (read in the code)
  - priorities that a program sets itself (`nice`, `priocntl`)
  - more than one CPU that runs the kernel (ADR-0006)

## Alternatives

- **A thread that comes to the first CPU for the kernel waits there with 30**, like one that
  slept. Two lines. Its wait would be milliseconds, not up to 2 seconds. But a thread could keep 30
  for ever with one system call every 50 ms, and a thread that waits for another reason would
  still wait without limit. It can be added on top of this later. Not tried.
- **Compute every priority again once a second from the CPU time used**, as Research Unix and
  4.3BSD do. The oldest answer. It replaces the class TS, which follows System V.
- **The whole table of System V** (`ts_dptbl`: 60 rows, set with `dispadmin`). Exact. kappara's
  threads have 7 priorities today (30, 25 ... 0), and nothing needs the table yet.
- **Leave it and write it down.** `load net -j 13` hangs 1 time in 20. A program that computes can
  lose the kernel for as long as others are busy.
