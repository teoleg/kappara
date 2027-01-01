---
id: ADR-0047
title: kappara writes down its interrupts, and the app shows them
status: accepted
date: 2026-12-31
paths:
  - "include/kappara/arch/intr.h"
  - "include/kappara/proc/sched.h"
  - "uts/os/proc/sched.c"
  - "uts/virt/timer.c"
  - "uts/os/fs/procfs.c"
  - "ios/app/runq.c"
  - "ios/app/runq.h"
  - "ios/app/SchedulerView.m"
  - "ios/app/ProcessorPage.m"
---

# ADR-0047: kappara writes down its interrupts, and the app shows them

## Context

An interrupt stops what a core does and calls the kernel.  Interrupts wake threads, and the clock's
takes a core from a program whose turn is over.  The owner wants to see them in the app, on every
screen where they belong ("we need to show interrupt handler as well its imporant detail tonunderstand
full picrure").

Today the app has one number, all interrupts of the last second.  kappara does not know more:

| where | today |
|---|---|
| `/proc/cpuload` | one count for all interrupts together |
| `/proc/dispq` | a thread gets ready, or loses its core, and nothing says that an interrupt did it |
| the time that a handler takes | counts as the time of the thread that was interrupted; the screen CPU has it under "System calls" |
| `irq_dispatch` | an interrupt of one device calls the handlers of all three devices |

## Decision

**1. All that the app shows of interrupts was written down by kappara's kernel:** who it was, how often,
how long it took, which thread was interrupted, what came of it, and the names.  The emulator only
raises the line, as the hardware of a real computer does.  Nothing in `ios/emu/` changes, and in QEMU
`/proc` says the same.

**2. The kernel knows five kinds:** `clock`, `network`, `model`, `console` (the app asks how kappara is,
or its window has changed) and `cores` (one core calls another).  A driver gives its kind and its
handler, and only the handler of the interrupt that came is called.

```diff
  /* uts/virt/virtio_net.c, and the same in the drivers of the model and the console */
- gic_enable_irq(g_eth0.intid);
+ intr_add(g_eth0.intid, INTR_NETWORK, virtio_net_irq);

  /* uts/virt/timer.c, irq_dispatch() */
- virtio_net_irq();
- virtio_model_irq();
- virtio_console_irq();
+ intr_begin(device[intid - 48].kind);
+ device[intid - 48].handler();
+ intr_end();
```

**3. `intr_begin()` and `intr_end()` count and measure**, for each core.  The time of a handler is no
longer the time of the thread that was interrupted.  It ends when the handler returns, or when it gives
the core to another thread.

**4. `/proc/cpuload` has a table under the line `interrupts`**, counted since the start:

```
interrupts: 1054
                CPU 0     CPU 1     CPU 2     CPU 3     TIME, us
  clock           463       141       140       140         9064
  network           0         0         0         0            0
  model             0         0         0         0            0
  console           0         0         0         0            0
  cores            87         6        17        60          390
```

**5. `/proc/dispq` has a line for each interrupt**, and as with all its steps only while somebody records:

```
       US  STEP     TID  PRI  CPU  USED  MODE
    10016  intr      29    -    0   109  clock     3  switch
```

After 10.016 ms the clock interrupted thread 29 on core 0.  Its handler took 109 microseconds and made
3 threads ready, and the core went to another thread.  `TID` is 0 when the core was at rest.

**6. The screens are those of the two pictures that the owner has accepted** ("ok like new irq view!"):

| screen | new |
|---|---|
| Scheduler, now | a row `IRQ` above the cores: a box for each kind, with how many came in the last second |
| Scheduler, Play | the box, the line to the core and the frame of the core turn yellow.  In the core is the handler, a yellow ball with a flash, and small beside it the thread that it interrupted.  Then the threads go.  The boxes count from the beginning of the snapshot |
| CPU, Load | a fifth part, Interrupts, in "Who uses the cores now"; how many each core got; a table with the kinds, the cores and the time |
| CPU, Threads | a group "Interrupts, before every thread": the share of a core now, and the time since the start |

**7. The app itself decides only how that is drawn:**

- A flash stays for 0.3 s.  At 25 times slower, 10 microseconds would be 0.25 ms.
- In one moment of a replay a core has one flash: the first interrupt that did something there.  The
  boxes count all.
  *Changed by [ADR-0052](0052-the-replay-shows-one-irq-at-a-time.md) on 2027-01-01: these two.  A replay
  shows one interrupt at a time, with the threads that it woke, and until that is over nobody else moves.*
- The yellow part of the bar is at least 2 points wide.  Interrupts take about 0.1% on my PC, which would
  be thinner than one point.  The number beside it is exact, with one decimal below 1%.
- The rows of both tables always stand in kappara's order and have kappara's words, as the boxes do.

**Files, 36 in all.**

| file | what changes |
|---|---|
| `include/kappara/arch/intr.h` | new: the five kinds, `intr_add`, `intr_begin`, `intr_end` |
| `include/kappara/arch/virtio_net.h`, `virtio_model.h`, `virtio_console.h` | the handlers are no longer called from outside |
| `include/kappara/proc/sched.h` | the counts and times of each core, the new step of the record |
| `uts/virt/timer.c` | `intr_add`, the names, and `irq_dispatch` as above |
| `uts/virt/virtio_net.c`, `virtio_model.c`, `virtio_console.c` | each gives its handler |
| `uts/aarch64/trap.c` | the old count goes |
| `uts/os/proc/sched.c` | counts, measures and writes the step |
| `uts/os/fs/procfs.c` | the two texts above |
| `ios/app/status.h`, `status.c` | read the table in `/proc/cpuload` |
| `ios/app/runq.h`, `runq.c` | read the new lines of `/proc/dispq`; the row, its lines and the flashes |
| `ios/app/SchedulerView.h`, `SchedulerView.m`, `SchedulerPage.m` | draw them |
| `ios/app/ProcessorPage.m` | the fifth part, the numbers at the cores, the table, the group |
| `ios/app/Charts.h`, `Charts.m` | the yellow, and the smallest width of a part |
| `cmd/test.c` | `test dispq` checks each interrupt; `queues` and `eevdf` pass over them |
| `tools/test-status.c`, `tools/check-screens.py` | the checks named below |
| `docs/PROCFS.md`, `ARCHITECTURE.md`, `APP.md`, `SHELL.md` | what is new, each thing once |
| `man/interrupts.txt`, `cpu.txt`, `scheduler.txt` | how to see interrupts |
| `docs/ADR.md`, `docs/adr/0032-...md`, this ADR, its link in `.claude/rules/` | the list, a line "Changed by ADR-0047" |

**Not changed.**

- `ios/emu/`, and how the two schedulers choose and keep their accounts.
- The record has room for 2,048 steps, as before.
- On AWS the kernel asks the network card and the disk itself, without interrupts.  So there only
  `clock` and `cores` will have numbers.
- Overview, Memory, Streams, Network and Model do not say who has a core, so they stay as they are.
- There is no command `intrstat` or `vmstat`.  The numbers are in `/proc/cpuload`, where the count was.

**Done means.**

| check | what has to come out |
|---|---|
| `test dispq`, with both schedulers | each interrupt fits the steps around it: that thread was on that core, so many got ready, the core went to another one |
| `make check-status` | a replay has a flash only where the kernel wrote down an interrupt that did something, and at its end it has counted all; the five parts together are the whole time of the cores |
| `tools/check-screens.py` on GitHub's Mac | every name and number on the screens is the one in `/proc` |
| kernels in which one part is missing or wrong | the tests find each one |
| the same loads with the kernel of 2.0.41, instructions counted | no load needs 0.1% more |
| `make test`, `make smoke-ami` | pass |

## Consequences

- **Speed.**  Tried on a copy, with every instruction counted: 0 to 0.06% more in six loads (`cpu`,
  `sched switch`, `proc signal`, `proc fork`, `streams pipe`, `net open`).  A change of threads costs
  nothing more.
- **Time moves to where it belongs.**  "System calls" on the screen CPU loses the interrupts, and `ps` no
  longer counts them for a thread.  `TIME` of a core in `/proc/cpuload` has them also when it was at rest.
- **The record is full sooner.**  Eight threads that compute make about 1,500 steps in a second with the
  interrupts, so that fits.  `load net open` in QEMU fills it in 46 ms; without them it was about 75 ms.
- **A replay shows fewer moments**, because it is still 26 s long at most: 18 in place of 22 in the
  snapshot that I tried.
- **The drawing is 38 points higher.**  On an iPhone of 402 by 874 points it gets 7% smaller.

## Alternatives

- **The emulator counts.**  Then the app would show what the emulator thinks, not what kappara did, and
  QEMU and AWS would have nothing.  The owner: "make sure no fake actions on ios side core operaroon must
  come from kappara core not emulators".
- **The app works out from the times what an interrupt did.**  My first trial did.  It is a guess, and the
  kernel knows.
- **The handler's time is taken off at each change of threads.**  0.39% more instructions there.
- **Each handler is a thread**, as in Solaris.  One would see it as a ball like the others, but each
  interrupt would then be two more changes of threads, for handlers of mostly 2 to 26 microseconds.

Unix before (manual pages read on 2026-12-31): `vmstat -i` of BSD counts the interrupts of each device
since the start, and `iostat` has the time in interrupts as a part of its own.  `intrstat` of Solaris has
number and time for each device and CPU.  A driver there gives its handler with `ddi_add_intr`.
