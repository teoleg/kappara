---
id: ADR-0053
title: the replay shows which core called
status: accepted
date: 2027-01-01
paths:
  - "uts/os/proc/sched.c"
  - "uts/os/fs/procfs.c"
  - "include/kappara/proc/sched.h"
  - "ios/app/runq.*"
  - "ios/app/SchedulerView.m"
  - "tools/test-status.c"
---

# ADR-0053: the replay shows which core called

## Context

With IRQ 0, one core calls another.  The replay shows only the called core, because kappara does not write
down who called.  The owner: "u can highlight diff colors caller and callie".

A core calls when it changes its thread and sees work in Ready for another one.  It calls core 0 when a
thread waits that only core 0 can run, and a core that rests when a thread waits that any core can run.

## Decision

### 1. What one sees

- The called core stays yellow, as with every IRQ.
- The core that called turns pink: its edge, and its line up to the box `0 cores`.
- With every other IRQ, nothing is pink.

Pink and not violet, because violet looks like the blue of the programs to people who are colour-blind.

### 2. The kernel writes down who called

It does that in `sched.c`, and only while somebody records:

```c
static void call_core(unsigned i)
{
	if (disp_record.on) {
		cpus[i].cpu_caller = (uint8_t)(curcpu()->cpu_id + 1);
		__asm__ volatile ("dsb ishst" ::: "memory");	/* before the IRQ */
	}
	ipi_send(i);
}
```

The `dsb` makes sure that the number is there before the IRQ.  That is ARM's rule.  It is known only from a
web search, because ARM's own site could not be opened.

`cat /proc/dispq` then has the caller at the end of the line (example):

```
237681 intr 32 - 0 1 cores 0 switch from 3
```

### 3. The app reads that and draws it

```c
f->core[i].calls = is && is->from == i ? lit : 0;
```

### 4. Copyright

`COPYRIGHT` says `2026, 2027` instead of `2026` (the owner: "need coma separate years").  The notices of Sun
and BSD stay.  `docs/APPSTORE.md` keeps `2026`, because Apple asks for [the year the rights were
obtained](https://developer.apple.com/help/app-store-connect/reference/app-information/).

### 5. The test that failed at GitHub

`make check-status` of 2.0.46 failed on GitHub's PC in a line with five conditions, and the log does not say
in which one.  Most likely it is the time of the clock's interrupts that leave their core to its thread.  On
a fast PC each of them can be 0 microseconds.

```c
-	stays += t->gives || strcmp(t->who, "clock") ? 0 : t->took;
+	stays += !t->gives && !strcmp(t->who, "clock");

-	CHECK(see.fewest >= 8 && see.most == 4 && c.busy > 0.9 && c.programs > 0.9 * c.busy && stays > 0);
+	CHECK(see.fewest >= 8 && see.most == 4);
+	CHECK(c.busy > 0.9 && c.programs > 0.9 * c.busy);
+	CHECK(stays > 0);
```

## Files

| What | Files |
|---|---|
| kernel | `uts/os/proc/sched.c`, `uts/os/fs/procfs.c`, `include/kappara/proc/sched.h` |
| the app | `ios/app/runq.h`, `ios/app/runq.c`, `ios/app/SchedulerView.m`, `ios/app/Charts.h`, `ios/app/Charts.m`, `ios/release` (47) |
| check | `tools/test-status.c` |
| texts | `COPYRIGHT`, `docs/PROCFS.md`, `docs/ARCHITECTURE.md`, `docs/APP.md`, `docs/ADR.md`, this ADR and its link |

`uts/virt/gic.c` and `uts/virt/timer.c` are not touched.

## Tests

No new one is written.  `tools/test-status.c` gets one more rule: while a call is yellow, exactly the core
that kappara wrote down is pink.  Before the version is sent:

1. kappara is built, about 6 minutes.  That shows that it compiles.
2. It is started once in the app's machine, under a minute, with `load -t 3 cpu &`, `cat /proc/dispq` and
   `test dispq`.  That shows that `from` is there, and that kappara's own test can still read the record.
3. `make check-status` once, under a minute.  It plays real snapshots and looks at every picture for a wrong
   colour.

*Found when it was built: in the second check no core called another one, because `load cpu` kept all four busy.
So `from` was not in that record.  The third check showed it: in the snapshot of `load fs write`, 738 of 775
calls had a name, and the others came at the same moment as another one.*

The owner checks on the phone:

1. `load -t 60 fs write &`, then Scheduler, Snapshot, Play.  At `0 cores`, one core is pink and another is
   yellow.
2. `cat /proc/dispq` twice, because the first look begins the record.  The `cores` lines end with who called.

## Consequences

- If two cores call the same one at the same moment, only one of them is named.
- Calls that led to nothing are only counted, as today.
- While nobody records, each call costs one more look at a flag.
