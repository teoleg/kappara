---
id: ADR-0069
title: A second is a second, also when the clock comes late
status: accepted
date: 2027-01-01
paths:
  - "uts/os/proc/sched.c"
---

# ADR-0069: A second is a second, also when the clock comes late

## Context

On GitHub's Mac kappara runs in QEMU, and two of its 39 tests fail there:

| | 2.0.59 | 2.0.61 | 2.0.62 |
|---|---|---|---|
| `turn`: longest wait in ms (3000 allowed) | 7969 | 7969 | 5656 |
| `eevdf` | failed | failed | passed |

- Once a second the kernel looks for programs that wait for a core.  One that it finds twice moves up, so the wait should
  be about 2 seconds at most (ADR-0025).
- System V says: "This counter is incremented once per second"
  ([ts_dptbl](https://raw.githubusercontent.com/illumos/illumos-gate/master/usr/src/man/man5/ts_dptbl.5)).  kappara counts
  100 clock interrupts instead.  On that Mac they come late, so this second gets about 3 to 4 times too long.
- `eevdf` shows the late clock too: a turn of 20 ms lasted at least 68 and 41 ms in the two failed runs.
- All three logs fit this, but only the run on the Mac can prove it.  Why QEMU is late there is not known.

## Decision

### 1. The kernel looks at its clock

`sched_tick()` in `sched.c`:

```c
-	if (++ts_ticks >= TS_UPDATE_TICKS) {
-		ts_ticks = 0;
+	if (clock_up() - ts_last >= NSEC) {
+		ts_last = clock_up();
 		ts_update();
```

### 2. `test turn` says how often the clock came

When it fails, its `FAIL` line has the number.  Until now the number stood on a line of its own, and GitHub's log has only
the lines with `FAIL`.

### 3. `test eevdf` judges the shares only when the clock comes as it should

It checks how evenly the time is divided.  A turn ends only at a clock interrupt, so a late clock makes that check
meaningless.  If fewer than half of the interrupts came, the test says so and does not judge the shares.  It judges
everything else as before.  "Half" is Claude's own choice.

```c
+	const int punctual = came > wanted / 2;
-	if (ts[busy] * 10 < in_ts * 12)
+	if (punctual && ts[busy] * 10 < in_ts * 12)
```

The check for equal shares gets the same condition.

## Files

| What | Files |
|---|---|
| kernel | `uts/os/proc/sched.c` |
| tests | `cmd/test.c` |
| texts | `docs/ARCHITECTURE.md`, `docs/SHELL.md`, one line in ADR-0025, `docs/ADR.md`, this ADR and its link |

`ios/release` stays 62.  The phone gets this with the next version.

## Tests

1. Compile both files and link.  Seconds.
2. One start in QEMU here with `test turn` and `test eevdf`, about a minute.  It shows that both still pass where the clock
   is on time.
3. "Mac" at GitHub after the push, about 12 minutes, mostly waiting for a machine.  It has to say 39 of 39.  There is no Mac
   here, so it cannot be tried before.

If `turn` fails there again, the owner is told the number before anything else is changed.

## Consequences

- A waiting program gets its turn after about 2 seconds, also on such a machine.
- On that Mac, `eevdf` may not judge the shares.  Linux still does.
- The load average, TCP's timers and the memory cleaner count interrupts too.  They stay as they are, and run slow on that
  Mac.  (Since [ADR-0071](0071-a-late-clock-counts-for-what-is-missing.md) a late interrupt counts for all that are missing.)

## Alternatives

- **Fewer CPUs for QEMU on the Mac, or both tests off there.**  The kernel's fault stays hidden.
- **Repair all the counters at once.**  Right as well, but bigger.

## When it was built

- **Test 1**: both files compile, and the kernel's file has the same size.
- **Test 2**, in QEMU 8.2.2 on a PC: both pass.  `turn` waited 1545 ms at most.  In `eevdf` the clock came 394 times of
  400, so the shares were judged.
- **Test 3**, "Mac" at GitHub: 38 of 39.  `turn` and `eevdf` passed.  But now `queues` failed: a turn of 50 ms still counted
  interrupts, and was too long for the second that is right now.  ADR-0071 repairs that.
