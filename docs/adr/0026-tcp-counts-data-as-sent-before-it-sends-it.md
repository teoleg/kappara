---
id: ADR-0026
title: "TCP counts data as sent before it sends it, and takes no confirmation of bytes it never sent"
status: accepted
date: 2026-12-27
paths:
  - "uts/os/net/tcp.c"
---

# ADR-0026: TCP counts data as sent before it sends it, and takes no confirmation of bytes it never sent

## Context

- TCP keeps two numbers for what it has sent: how far the other side has confirmed (`snd_una`)
  and how far it has sent (`snd_nxt`). While they differ, a timer runs, and when it ends TCP
  sends again.
- **For data, kappara hands the segment to IP first and counts it as sent after**
  (`tcp_try_send_pending` in `uts/os/net/tcp.c`). For a SYN and a FIN it counts first.
- **To itself, the answer is there before the send returns.** kappara's loopback hands the
  segment to TCP's input inside the send, and the other end's confirmation comes back the same
  way. `docs/ARCHITECTURE.md` has the rule for this: state is updated before the send. The data
  path does not follow it.
- So TCP gets a confirmation of bytes that it has not counted yet. It takes it, sees that the two
  numbers differ, and starts the timer. Then the send returns, the bytes are counted, the two
  numbers are equal, and the timer runs on with nothing on the way.
  - After a second the timer ends. TCP takes that for a loss: it cuts what it may send at once to
    one segment (`ssthresh` 2920) and doubles the timer. There is nothing to send again.
  - After 6 times (1 + 2 + 4 + 8 + 16 + 32 = 63 seconds) it closes the connection and tells the
    program "timeout".
- **Measured** in QEMU, with a test on copies outside the repository (`tcpidle`): 4 KB through a
  connection of kappara to itself, a rest, a look at `/proc/tcp`, 4 KB more.
  - After 3 seconds of rest: `ssthresh=2920`, `rto=2000 ms`. It should be 65535 and 1000.
  - After 70 seconds of rest: the connection is CLOSED, and the second 4 KB do not go.
  - The same on `8908f19`, before ADR-0022. The fault is old.
- A connection that carries data all the time does not show it: each new segment starts and
  stops the timer again. `load net` and the other self-tests never rest.
- A connection through the network card does not have it. There the confirmation comes in an
  interrupt, after the send has returned.
- **TCP also takes a confirmation of bytes it never sent.** It does not compare with `snd_nxt`.
  With that comparison the wrong order above would have shown on the first day.
  - Measured on a copy of `8908f19` (ADR-0022 did not change this code): TCP's boot self-test
    lets the other end confirm 1000 bytes more than were sent. kappara takes it: sent up to
    74583, confirmed 74583 -> 75583. The 28 bytes that the program sends after it never arrive.
  - RFC 793 says: such a segment is answered with an ACK and dropped.
- Where the answer comes from, read in the source of 4.2BSD (1983):
  - `tcp_output` adds to `snd_nxt` and starts the timer, and then calls `ip_output`.
  - `tcp_input` has `if (SEQ_GT(ti->ti_ack, tp->snd_max)) goto dropafterack;`. That drops the
    segment, and sends an ACK when the segment has data, a SYN or a FIN.

## Decision

1. **TCP counts data as sent and starts its timer before it hands the segment to IP**, as it
   does for a SYN and a FIN. When the send fails, the bytes stay counted, and the timer sends
   them.
2. **A segment that confirms more than TCP has sent is dropped.** Nothing of it is taken, not
   its window either. When it has data or a FIN, TCP answers with an ACK that says where it is.
   An empty one gets no answer (ADR-0010).
3. The one byte with which TCP asks a full receiver (ADR-0012) is not counted as sent. Its
   confirmation is still taken.

Done means, measured:

- A new self-test, `test tcpidle`: after 3 seconds of rest the connection has `ssthresh=65535`
  and `rto=1000 ms`, and carries 4 KB more. Today 2920 and 2000.
- A connection of kappara to itself that rests 70 seconds carries data after. Today it is
  closed. Measured once when it is built, not in `make test`: it takes 70 seconds.
- TCP's boot self-test puts in a segment that confirms 1000 bytes too many. The connection
  takes nothing of it, and data goes through after. Today the data does not arrive.
- `load net` is no slower than with ADR-0022: 10 to 12 MB/s with 4 and with 13 connections.
- `smoke-tcp`, `smoke-telnet`, `smoke-ftp`, `smoke-loss` and the whole `make test` pass.

*Trial on a copy outside the repository, with this change:* `tcpidle` passes after 3 and after 70
seconds of rest (`ssthresh=65535`, `rto=1000 ms`). The segment with 1000 bytes too many is not
taken (confirmed 74583 -> 74583), and the 28 bytes after it arrive. `test tcp`, `tcpmulti`,
`tcpbig` and `tcpfind` pass. `load net` carries 9.7 to 10.6 MB/s with 4 connections (4 runs) and
9.2 to 11.7 with 13 (8 runs); the kernel of ADR-0022 in the same hour, 9.8 to 10.2 (3 runs) and
9.7 to 12.0 (7 runs). `smoke-tcp`, `smoke-telnet`, `smoke-ftp` and `smoke-loss` pass. The whole
`make test` was not run on the copy.

*Measured when it was built, in QEMU with 4 CPUs.  `test tcpidle` passes: after 3 seconds of rest
the end that sent has `ssthresh=65535` and `rto=1000 ms`, and 4 KB more go.  TCP's boot self-test
lets the other end confirm 1000 bytes too many, sees that nothing of it was taken, and sends 28
bytes after it, which arrive.  On a copy outside the repository with the code before and the two
new checks, both fail: `tcpidle` shows `ssthresh=2920` and `rto=2000 ms`, and the boot self-test
says that the confirmation was taken.  A rest of 70 seconds, once, on a copy with the repository's
`tcp.c`: the connection is ESTABLISHED after it, with 65535 and 1000, and carries 4 KB more.
`test tcp`, `tcpmulti`, `tcpbig` and `tcpfind` pass.  `load net` carries 9.1 to 9.9 MB/s with 4
connections and 9.4 to 9.8 with 13 (3 runs each); the code before, in the same hour, 9.3 to 9.8
and 8.6 to 10.4.  The machine was slower in that hour than when ADR-0022 was measured (10 to 12
MB/s); between the code before and after no difference shows.  `smoke-tcp`, `smoke-telnet`,
`smoke-ftp` and `smoke-loss` pass, and `make test` passes whole, with 30 self-tests.*

## Consequences

- A connection of kappara to itself can rest. Today it starts again with one segment after a
  second, and is closed after a minute.
- A wrong number from the other side no longer stops a connection. Today the next bytes never
  arrive (measured), and data that waited to be sent is thrown away (read in the code).
- The order is the same for a SYN, a FIN and data, and the same as `docs/ARCHITECTURE.md` says.
- A send that fails (no memory, no route) is treated like a segment that got lost: the timer
  sends it again. Today the bytes wait until the program sends more or a segment comes in.
- The comment in TCP's boot self-test that still says a connection gets its segments through its
  listener is corrected with this change. It is wrong since ADR-0022.
- Not in this decision:
  - the timer itself: 1 second at first, 6 tries
  - segments that come too early, which are still dropped (ADR-0010)
  - a limit for how often TCP answers a wrong segment in a second

## Alternatives

- **Only point 1.** Two lines. The fault that was seen is gone. A wrong confirmation from the
  other side still stops a connection.
- **Stop the timer after the send when nothing is on the way.** One line at the place where it
  shows. The confirmation of bytes not yet counted is still taken, and every other place that
  looks at the two numbers in between still sees them wrong.
- **Make the loopback hand its segments over later**, from the queue, as a network card does. No
  answer could then come inside a send, here or anywhere. Every segment to itself would wait for
  the next run of the queues, up to 10 ms (read in the code), and `ping` and UDP to itself use
  the same path.
- **Leave it and write it down.** A program that talks to another one in the same kappara over
  TCP loses its connection after a minute of silence.
