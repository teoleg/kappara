---
id: ADR-0077
title: The test poll counts the clock of its machine
status: accepted
date: 2027-01-02
paths:
  - "cmd/test.c"
---

# ADR-0077: The test `poll` counts the clock of its machine

## Context

- The manual, `poll(2)`, says a wait lasts "at least" the time asked for, "rounded up to the nearest legal value available on
  that system".  In kappara it ends with the next clock interrupt.
- The test allows 120 ms for a wait of 100.  The extra 20 ms are two clock interrupts of 10 ms.
- On GitHub's Mac they come about 30 ms apart (worked out in ADR-0071).  Four of them are 120 ms, exactly the limit, so passing
  is luck.  It passed five times and failed with 2.0.67.

## Decision

The test allows two real distances of the clock, and prints what it measured.

```diff
+ came = turn_clock();    /* interrupts of the clock so far */
  up to ten times: sleep 100 ms, poll 100 ms
+ apart = ms / (turn_clock() - came);
- best <= 120
+ best <= 100 + 2 * apart
```

## Files

`cmd/test.c`, `docs/ADR.md`, this ADR and its link.

## Tests

1. `test poll`, here: it still passes, and `apart` is 10.  Seconds.
2. "Mac", at the push that brings the change: 39 of 39.

## Consequences

- Where the clock is on time, the limit stays 120.

## Alternatives

- **A higher fixed limit.**  Then a real delay on the other machines would go unnoticed.

## When it was built

- It went in with version 2.1.68 (the owner: "ok conplete 77").
- **Test 1** passed, three times: 100 ms last 101, and the clock comes every 10 ms.
- **Test 2** passed with version 2.1.68: 39 of 39 on GitHub's Mac.
- `best` is really the best of the ten tries now.  Before, a later and worse one could take its place.
- One more file: `docs/SHELL.md`, where the 120 ms stood too.
