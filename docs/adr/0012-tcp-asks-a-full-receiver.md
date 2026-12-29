---
id: ADR-0012
title: TCP asks a full receiver whether there is room again
status: accepted
date: 2026-12-26
paths:
  - "uts/os/net/tcp.c"
---

# ADR-0012: TCP asks a full receiver whether there is room again

## Context

A receiver without room says so (window 0), and the sender stops.  When there is room again, the receiver
says that once, in a segment without data, which nobody confirms.  If this one gets lost, both sides
wait for each other for ever.  Therefore a sender has to ask from time to time (RFC 1122, 4.2.2.17).

- **kappara as sender does not ask.**  With nothing on the way it has no timer.
- **kappara as receiver may not answer.**  Linux and BSD ask with an empty segment one byte before the
  next.  ADR-0010 says that empty segments get no answer, so that two sides cannot answer each
  other for ever.  They ask the same way whether an idle connection is still alive.

It takes a slow program and a loss at the same moment, so it is rare.

*Found while building it: kappara did not go on even when the segment did arrive, unless the program sent
something more.  So no loss was needed.  That is fixed with this decision.*

## Decision

1. **With data waiting, nothing on the way and no room, the timer runs.**  When it ends, kappara sends one byte,
   and again after twice the time, up to 60 seconds.  It does not give up while the other side answers.
2. **An empty segment exactly one byte before the next one is answered.**  kappara never sends such a segment, and
   the answer is not one, so that this cannot go on for ever.  This is an exception from ADR-0010, point 1.

## Consequences

- No lost packet can stop a connection for ever.
- `tools/test-loss.py` plays a receiver that is full and says nothing when it has room.

## Alternatives

- **Leave it.**  The program or its user has to end the connection.
- **Answer all empty segments that are not expected** (RFC 793).  Then two sides that disagree
  can flood the network; others need a limit per second for that.
