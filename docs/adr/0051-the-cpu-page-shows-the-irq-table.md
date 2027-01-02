---
id: ADR-0051
title: the CPU page shows the IRQ table
status: accepted
date: 2027-01-01
paths:
  - "uts/os/proc/sched.c"
  - "uts/os/fs/procfs.c"
  - "include/kappara/arch/intr.h"
  - "ios/app/ProcessorPage.m"
  - "ios/app/Machine.m"
  - "ios/app/status.*"
  - "tools/check-screens.py"
---

# ADR-0051: the CPU page shows the IRQ table

## Context

The page CPU of the dashboard counts interrupts as clock, network, model, console and cores.  It does not
say which IRQ that is, or whom it woke.  The owner: "I expect to see IRQ table.  With the clear definition of
IRQs, only ones that actually used and registered.  And then when those IRQs fired, I should see reaction.
On the actual processes that affected by those IRQs."

This is the third of the small parts about interrupts, after the table (ADR-0048) and whom each interrupt
woke (ADR-0049).

## Decision

### 1. The page

Each IRQ with a handler gets its number, its handler, the counts that the page had before, and the threads
that it woke.  When an IRQ wakes `ping`, `ping` goes to the top and says "now".  After that the seconds
count up.  Every number and name comes from kappara.  The layout is our own.

The app reads `/proc/intr` every second while the dashboard is open, as it reads the other files:

```
	if (ago < 1)  return @"now";
	if (ago < 60) return [NSString stringWithFormat:@"%d s ago", (int)ago];
```

### 2. The kernel tells two things more

(The numbers here are examples.)

**When a thread was woken.**  `woken()` gets one line, and `/proc/intr` one column:

```
	w[0].since = c->cpu_intr_since;

IRQ   TID      AGO WOKE
 30     9     0.00 uart_rx
 30    26    12.31 ping
```

**Which IRQ "clock" is.**  `/proc/cpuload` has the number in front:

```
 30 clock        397
 76 network       12
```

## Files

| What | Files |
|---|---|
| kernel | `uts/os/proc/sched.c`, `uts/os/fs/procfs.c`, `include/kappara/arch/intr.h` |
| the app | `ios/app/status.h`, `ios/app/status.c`, `ios/app/Machine.m`, `ios/app/ProcessorPage.m`, `ios/release` (45) |
| tests that read these tables | `cmd/test.c` (one line), `tools/check-screens.py` |
| texts | `docs/PROCFS.md`, `docs/APP.md`, `docs/ADR.md`, `man/interrupts.txt`, this ADR and its link |

`uts/virt/gic.c` and `uts/virt/timer.c` are not touched.

## Tests

No new one is written.  Before the version is sent:

1. kappara is built, about a minute.  That shows that it compiles.
2. It is started once in the app's emulator, under a minute, with `cat /proc/intr`, `cat /proc/cpuload` and
   `test dispq`.  That shows that the new columns are there, and that kappara's own test can still read the
   table.

There is no Mac here, so the owner is the first to see the page.  After the push GitHub's usual test on a
Mac compares it with kappara's answers, in about 25 minutes.  The phone does not wait for it.

The owner checks on the phone:

1. The page CPU has the same IRQs and handlers as `cat /proc/intr`.
2. `ping google.com`, then the page: at 76, `ping` says how long ago it was woken.
3. `ping 192.0.2.1 20 &`, then the page: at 30, `ping` turns to "now" every 3 seconds for a minute.
4. At 77, `monitor` always says "now", because the page itself asks kappara every second.

## Consequences

- The view Threads and the page Scheduler do not change.  The wrong yellow stays until the fourth part.
- Priority, trigger, type and share stay only in `cat /proc/intr`.
- The page shows only the last six threads that each IRQ woke.
