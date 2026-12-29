---
id: ADR-0033
title: Once a second, busy programs go back up to 25
status: accepted
date: 2026-12-29
paths:
  - "uts/os/proc/sched.c"
  - "include/kappara/proc/sched.h"
  - "uts/os/user/user.c"
---

# ADR-0033: Once a second, busy programs go back up to 25

## Context

- A program's thread starts in queue 30. After each 50 ms of work it comes back one queue lower:
  25, 20, down to 0. Queue 60 is for the kernel's threads. The highest queue goes first.
- Under `load -j 8 cpu` all 8 threads are in queue 0 after 0.6 seconds and stay there for as long
  as the load runs. Only a sleep brings a thread back to 30, or a whole second without a core
  (ADR-0025).
- The owner about the Scheduler screen (2026-12-29): a program's threads have to move through the
  queues, from higher to lower priority, and then reach a core. And a program never gets the
  kernel's place.
- Solaris works like that. In its default table (`ts_dptbl`) `ts_maxwait` is 0, so once a second
  `ts_update` puts a program's threads back up, to 50 or more, and the busy ones walk down again.
- Found on the way: a thread made with `spawn`, and the login shells, wait in the kernel's queue
  60 until their first turn, because they are queued before they get the class of programs.
  `fork` and `exec` do it right.

## Decision

1. Once a second (`ts_update`) every thread of a program that is below 25 gets 25 and a new 50 ms:
   one that waits at once, one on a core at its next clock tick.
2. It is 25 and not 30, so that a thread that slept, which comes back with 30, still goes first.
3. A thread that waited a whole second for a core still gets 30 (ADR-0025). Kernel threads are not
   touched.
4. A new thread gets its class before it is queued, everywhere. So no program is ever in queue 60.

Done means, measured:

- Under `load -j 8 cpu` a second of the scheduler's record (`/proc/dispq`) has threads in 25, 20,
  15, 10, 5 and 0.
- A program that sleeps 20 ms again and again gets a core as soon as today, also beside 28 busy
  threads.
- `test turn`, the speeds of `load` and the whole `make test` are as today. A new self-test checks
  the way down and up, and that no program is in queue 60.

*Tried on a copy outside the repository.* The program that sleeps waited at most 7 ms, before and
after, beside 8 and beside 28 busy threads. `test turn`: longest wait 2.0 seconds, before and
after. `load cpu` 980 million steps a second, before 990; `load net` 10.4 MB/s, before 10.5. One
run each. The whole `make test` was not run on the copy.

*Built on 2026-12-29 and measured in the app's emulator on a PC, with four cores.* The program that
sleeps got a core after 6.8 ms at most beside 8 busy threads and after 7.5 ms beside 28; with the
rule before that was 6.6 and 7.7 ms. `load cpu` 989 million steps a second, before 990. The walk
through the queue once a second takes 5 µs with 8 busy threads and 10 µs with 28, 22 µs at most. The
new self-test is `test queues`.

*Then the whole `make test` found a fault, and the owner decided on its repair the same day.* Two
`load net` at once start 25 connections. With the rule before, all of them stood after 3.1 to 3.3
seconds, in 6 runs of 6. With the new rule that took 3.3 to 5.3 seconds in 4 runs of 10, and in the
other 6 they never all stood while the loads ran, which is 6 seconds. The first thread of `load`
starts the others. At 25 it got its turn now and then, but only for a moment, and with each of them
its wait began anew. So it never got the 30 of ADR-0025. Now the wait counts from the start of a
thread's 50 ms, as in System V: 3.2 to 3.4 seconds, in 8 runs of 8. The other numbers are as before,
and the whole `make test` passes.

## Consequences

- `ps` shows the priority of a busy thread go up and down as well.
- Once a second the first CPU walks through the queue, as today, and now also moves what waits
  there. How long that takes is not measured yet. *It is now, see above.*
- Different from Solaris: there a busy thread comes back as high as one that slept. Here it stays
  one queue below.

## Alternatives

- **30 for all, as near to Solaris as possible.** Tried: beside 28 busy threads the program that
  sleeps waited up to 0.3 seconds for a core.
- **Turn the numbers round**, so that a small one goes first, as in V7 and 4.3BSD. kappara follows
  System V Release 4, where the large one goes first.
- **Leave it as it is.** Then the Scheduler screen shows busy threads in queue 0, because that is
  where they are, and the way down only in the first 0.6 seconds of a load.
