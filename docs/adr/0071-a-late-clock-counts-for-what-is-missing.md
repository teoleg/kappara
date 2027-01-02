---
id: ADR-0071
title: A late clock interrupt counts for all that are missing
status: accepted
date: 2027-01-01
paths:
  - "uts/os/proc/sched.c"
---

# ADR-0071: A late clock interrupt counts for all that are missing

## Context

- A busy program moves down one queue after each turn of 50 ms.  Once a second it goes up again.  `test queues` wants to see
  it reach queue 0, and on GitHub's Mac it only got to 5.
- The kernel counts 5 interrupts for those 50 ms.  On that Mac they take about 150 ms, as worked out from the result.
- Before ADR-0069 the second was too long in the same way, so this test did not notice.  Now only the turn is too long.
- The load average, TCP's timers and the memory cleaner count interrupts too.

## Decision

Each interrupt counts for as many as should have come since the last one.  Normally that is 1.  In `sched_tick()`:

```c
n = (now - c->cpu_ticked) / tick;
c->cpu_ticked += n * tick;

-	if (++load_ticks >= LOADAV_TICKS)
+	if ((load_ticks += n) >= LOADAV_TICKS)
-	tcp_tick();
-	kmem_tick();
+	tcp_tick(n);
+	kmem_tick(n);
```

For its turn, a program pays only for the time it had the core itself, and at least 1 as before:

```c
-		t->t_quantum_left--;
+		t->t_quantum_left -= paid;
```

## Files

| What | Files |
|---|---|
| kernel | `uts/os/proc/sched.c`, `include/kappara/proc/sched.h`, `uts/os/net/tcp.c`, `uts/os/core/kmem.c`, `include/kappara/core/kmem.h` |
| texts | `docs/ARCHITECTURE.md`, one line in ADR-0069, `docs/ADR.md`, this ADR and its link |

`timer.c` and `gic.c` are not touched.

## Tests

1. Compile and link: seconds.
2. One start in QEMU here with `test all`: about a minute.  It has to say 39 of 39, because TCP, memory and the scheduler are
   touched.
3. "Mac" at GitHub after the push: about 10 minutes.  It has to say 39 of 39.

## Consequences

- Where the clock is on time, as in QEMU on a PC, almost every interrupt counts 1, as before.
- After a pause, for example with the app in the background, the first interrupt can count for the whole pause.  TCP then
  sends again what was not answered.

## Alternatives

- **Repair only the turn.**  Enough for this test, but the other three stay wrong.  Repairing only one of them is what led
  here.
- **Take ADR-0069 back.**  Then a program waits up to 8 seconds again.

## When it was built

- **Tests 1 and 2** passed: 39 of 39 in QEMU 8.2.2 on a PC.  `queues` saw a busy program in queue 0 within a second, `turn`
  waited 1871 ms at most, and in `eevdf` the clock came 394 times of 400.
- A part of a tick that a program has used is rounded, up from a half.
- **Test 3**, "Mac" at GitHub, with 2.0.63: 39 of 39.
