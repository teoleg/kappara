---
id: ADR-0034
title: A second scheduler, EEVDF, and a switch between the two
status: accepted
date: 2026-12-29
paths:
  - "uts/os/proc/sched.c"
  - "uts/os/proc/eevdf.c"
  - "include/kappara/proc/sched.h"
  - "cmd/dispadmin.c"
  - "ios/app/runq.c"
  - "ios/app/Dashboard.m"
  - "ios/app/SchedulerPage.m"
  - "ios/app/SchedulerView.m"
---

# ADR-0034: A second scheduler, EEVDF, and a switch between the two

*The owner accepted this on 2026-12-29 with one change: "dont call it fair call it EEVDF". Until then
the text said FAIR, `load fair` and `test fair`.*

## Context

- The owner (2026-12-29) wants a switch of the scheduler, so that users see the difference on the
  Scheduler screen: without a restart, real in the kernel, and kappara's own code.
- Today every program follows System V's class TS. Who slept goes before all who are busy. So a
  program that works 40 ms, naps and works again gets twice as much time as its busy neighbours.
- System V allows several scheduling classes. kappara has two, SYS and TS. Solaris has more, one of
  them for fair shares (FSS).
- Fair shares are old in Unix: AT&T in 1984, the University of Sydney in 1988. In 1995 Stoica and
  Abdel-Wahab wrote down a rule with an account for each program, "earliest eligible virtual
  deadline first", in short EEVDF. Linux has used that idea since 2023.

## Decision

1. **A third class, EEVDF.** Every thread has an account of the core time it got while others waited.
   Who had no more than the average may go. Of those, the one goes whose turn has to be over first.
   A turn is as long as the thread usually needs, 20 ms at most.
2. No core is idle while a thread waits that could run there. Who slept is owed 20 ms at most.
3. **All programs are in one class at a time.** kappara starts with TS. The kernel's threads stay in
   SYS and go first, as today.
4. **The switch works at once.** Nothing restarts, running programs carry on.
5. **Three ways to switch:** the Scheduler screen, the command `dispadmin -d EEVDF`, and the system
   call `priocntl`, number 48, with two of Solaris's functions: 9 sets the class, 10 tells it. In
   Solaris the command is for the next start.  *Changed by the owner on 2026-12-30: in the app, a key on
   the screen Overview switches, beside Restart and Switch off, and asks first. The Scheduler screen
   only shows, and the tab of the scheduler that does not run is grey.*
6. Only the first core runs the kernel (ADR-0006). There a thread that needs the kernel goes before
   one that only computes, within its share. One that only computes leaves when another core is idle.
7. **The record says more** (`/proc/dispq`, ADR-0032): what a thread is owed, how far its deadline is,
   and the average. It takes 32 KB instead of 16.
8. **The screen** as in the moving picture. It keeps one snapshot of each scheduler.  *Changed by
   ADR-0040: with EEVDF the rows are by the deadline, and a turn goes by also when nobody waits.*
9. **`load sched`** shows the difference: twice as many busy threads as cores, and one that naps. The
   other kinds of `load` stay as they are.  *Since 2026-12-30 this test is `load sched nap`.*
10. The code is written for kappara. Linux's source was not opened.

*Tried on a copy outside the repository, in the app's emulator on a PC with four cores, one run each:*

| | System V | EEVDF |
|---|---|---|
| a program that naps, beside 8 busy ones that do 100 each | 195 | 84 |
| 28 busy threads: longest wait for a core | 304 ms | 155 ms |
| a busy program needs the kernel, others keep it busy: longest wait | 2.0 s | 0.09 s |
| bytes passed through pipes, passes in 8 s | 2.2 million | 1.9 million |
| `load cpu`, million steps a second | 988 | 986 |
| `load net`, MB/s | 10.4 | 11.4 |
| `load fs`, files a second | 2264 | 2038 |
| `load proc`, programs a second | 229 | 231 |

Done means, measured:

- With EEVDF, busy threads get the same core time in every second, within 5%, also beside other loads.
  One that naps gets no more than they do.
- With TS everything is as today.
- Switched again and again under load, no thread is lost and every account is right.
- The whole `make test` passes, with a new self-test, `test eevdf`.

*Built on 2026-12-29 and measured again, in the app's emulator on the same PC, two to five runs each:*

| | System V | EEVDF |
|---|---|---|
| `load sched`, 5 s: each of 8 busy threads | 1.60 to 2.22 s | 2.21 to 2.26 s |
| the one beside them that naps | 3.9 s | 2.0 s |
| 28 busy threads: longest wait for a core | 0.31 s | 0.16 s |
| a busy program needs the kernel, others keep it busy: longest wait | 2.0 s | 0.03 s |
| bytes passed through pipes, passes in 8 s | 2.27 million | 2.10 million |
| `load cpu`, million steps a second | 990 | 990 |
| `load mem`, MB/s | 554 | 523 |
| `load net`, MB/s | 10.5 | 11.6 |
| `load fs`, files a second | 2230 | 2072 |
| `load proc`, programs a second | 237 | 235 |

*So pipes, memory and files are 5 to 7% slower, not 14 and 10% as in the trial.  The first condition
is met in 18 of 20 single seconds, alone and beside other loads.  In the other two the busy threads were
up to 8% apart from their average.  12 threads ran then, so each gets 0.33 s in a second, and one turn
of 20 ms more or less is 6% of that.  It does not add up: after 5 s it is 2%.  With System V the worst of
20 seconds was 39%.  At every clock interrupt all accounts were added up again, while the class changed
under every kind of load: more than 6000 times, without a fault.  The kernel has 610 lines more, 410 of
them code: 6 KB of code and 19 KB of memory.*

## Consequences

- With EEVDF, threads that only pass bytes to each other are 14% slower, and files 10%.
- The same time is for each thread, not for each program. One with 8 threads gets 8 shares. All count
  the same: kappara has no `nice` yet.
- After a restart it is System V again.  *Changed by ADR-0036: kappara starts with the one that was
  chosen last.*
- About 450 lines more in the kernel, 5 KB of code and 19 KB of memory. While TS is on, EEVDF costs a
  few comparisons at each step.

## Alternatives

- **EEVDF instead of TS.** Then there is nothing to compare, and kappara follows System V.
- **Solaris's FSS.** It gives shares to groups of programs. kappara has no such groups.
- **Take Linux's code.** Not kappara's own, and under another licence.
- **A switch for the next start only**, as in Solaris. Simpler, but the owner wants no restart.
- **Leave it.** No work. The screen shows one scheduler.
