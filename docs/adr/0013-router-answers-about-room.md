---
id: ADR-0013
title: The app's router answers when it is asked whether it has room again
status: accepted
date: 2026-12-26
paths:
  - "ios/emu/net.c"
  - "tools/test-net.c"
---

# ADR-0013: The app's router answers when it is asked whether it has room again

## Context

In the iPhone app kappara has no real network card.  The emulator plays one, and a small router behind
it (`ios/emu/net.c`, `docs/APP.md`).  kappara's TCP connections end at this router, which has a TCP of
its own for them.

A receiver without room says so, and the sender stops.  When there is room again, the receiver says
that once, in a segment without data, which nobody confirms.  If this one segment is lost, the sender
has to ask (RFC 1122, 4.2.2.17).  There are two ways to ask:

- **kappara sends one byte of data** (ADR-0012, point 1).  The router answers every segment with data,
  so it answers this.
- **Linux and BSD send a segment without data, one byte before the next.**  The router answers no
  empty segment, so it says nothing, and the transfer stands still until a clock runs out.

On the phone only kappara talks to the router, so nobody is hit there.  In `make smoke-net` Linux takes
kappara's place, with 2 % of the packets lost.  It is hit when the router's buffer of 64 KB was full,
which needs a slow reader or a busy machine, and the router's word is among the lost packets.

*Found on 2026-12-26: `smoke-net` failed once on a busy PC, in "1 MB in and back, 2 % of the packets
lost" and the two checks after it, and passed twice when it ran alone.  This test has to pass before a
version goes to TestFlight; another fault in it kept version 0.13 from being sent (commit `01962ea`).*

*Measured with a check that loses exactly this one segment on purpose: the transfer stood still for 61
seconds and the check failed.  With the change below it took 3.9 seconds, of which 2 are the pause of the
server.*

## Decision

1. **The router answers a segment without data that is exactly one byte before the next one it expects.**
   The answer is a confirmation, which says how much room there is.  That is one condition more in
   one line of `tcp()` in `ios/emu/net.c`.
2. **No other empty segment gets an answer**, as in kappara's own TCP (ADR-0010, and the exception in
   ADR-0012, point 2).  So two sides cannot answer each other for ever.
3. **`tools/test-net.c` loses the router's word on purpose, once**, and the transfer has to go on.  The test
   no longer needs luck to find this.

## Consequences

- The test with lost packets cannot fail by this cause any more.  A failure there costs a run of about
  20 minutes at GitHub, or keeps a version from the phone.
- The router and kappara follow the same rule.  Any TCP can take kappara's place at the cable.
- For kappara on the phone nothing changes.  The app gets the line with its next version.

## Alternatives

- **Leave it.**  Costs nothing now.  The test fails by chance from time to time, and each time somebody
  has to find out again that it was this.
- **Lose no packets in this test, or wait longer.**  The test passes, and the fault stays.
- **Answer every segment that is not expected** (RFC 793).  Then two sides that disagree can flood the
  network; others need a limit per second for that.
- **Say more than once that there is room.**  More packets for every transfer, and all of them can be lost.
