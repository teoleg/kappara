---
id: ADR-0010
title: TCP answers every segment that carries data, and notices a refusal
status: accepted
date: 2026-12-26
paths:
  - "uts/os/net/tcp.c"
  - "uts/os/net/netif.c"
---

# ADR-0010: TCP answers every segment that carries data

## Context

TCP confirms data only when it is exactly the next byte.  Everything else it drops without a word:

- When our confirmation gets lost, the other side sends the data again, gets no answer, tries again,
  and at last gives the connection up.
- When one segment is missing, those after it are dropped in silence.  The other side does not learn of
  it and waits for its timer, a second or more, each time.
- A refusal (RST) while connecting is ignored, so a closed port takes about a minute to fail.
- When both sides close at the same moment, the last confirmation is ignored (the state CLOSING has no
  code), and the connection ends only with a timeout.
- Connections to machines beyond the router use segments of 536 bytes instead of 1460, because
  `netif_route` does not know the router.

Inside the phone nothing gets lost, so it has not shown.  On a real network it does.

## Decision

1. **A segment that takes room in the sequence (data, SYN or FIN) and is not the next one is answered with
   a confirmation of what we have** (RFC 793, RFC 5681).  One that is partly new is taken from the first new
   byte.  A segment without data is never answered this way, or two sides could answer each other
   for ever.  (ADR-0012 makes one exception.)
2. **Segments that come too early are still dropped.**  With point 1 the other side hears of it three times
   and sends the missing one at once.
3. **A RST that confirms our SYN ends the attempt**, and the program is told that it was refused.
4. **`netif_route` falls back to the interface with a router**, as IP does.
5. **CLOSING gets its way to TIME_WAIT**, so that all states of RFC 793 are there.

## Consequences

- Losses cost a round trip and not seconds, and a lost confirmation no longer ends a connection.
- After a loss, all segments that were on the way are sent twice.  That costs traffic, not correctness.
- Downloads beyond the router use fewer and bigger packets.
- `tools` gets a test that drops and swaps packets on purpose, because QEMU never does.  It showed
  more: a FIN that got lost was never sent again, several losses in a row each waited for a timer that
  doubled, and `ftpd` then cut the file off and said "complete".  All three are fixed with this one.
- `man tcp` loses its paragraph on what is weak.

## Alternatives

- **Keep early segments and put them in order.**  Better on bad networks, and more code and memory.  Possible later,
  on top of this.
- **SACK.**  Useful only with the one above.
