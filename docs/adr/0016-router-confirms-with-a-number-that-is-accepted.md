---
id: ADR-0016
title: The app's router confirms with a number that the other side accepts
status: accepted
date: 2026-12-26
paths:
  - "ios/emu/net.c"
  - "tools/test-net.c"
---

# ADR-0016: The app's router confirms with a number that the other side accepts

## Context

In the iPhone app kappara's TCP connections end at a small router (`ios/emu/net.c`, ADR-0007), which has
a TCP of its own for them.

Every TCP segment carries a number: where its first byte stands in the stream.  A segment without data
has one too.  The router gives such a segment the highest number it has ever sent (`top`), so that the
number is not an old one after something had to be sent again.

A receiver without room says so (window 0).  The router then asks it from time to time with one byte of
data (`tcp_late`).  That byte is beyond what the receiver takes, and it raised `top` by one.  From then
on every segment without data from the router had a number one beyond the receiver's window.  Such
segments are how the router confirms what the other side sends.

- **kappara reads the confirmation first and looks at the number afterwards** (`uts/os/net/tcp.c`).
  So on the phone nothing goes wrong.
- **Linux and BSD look at the number first**, as RFC 793 says, and throw the segment away with the
  confirmation in it.  The other side then never learns that its data has arrived.  It sends the same
  data again and again, and waits twice as long each time.  The program that sends does not read
  meanwhile, so there is never room again, and both sides wait for each other.

`make smoke-net` puts Linux in kappara's place, and it has to pass before a version goes to TestFlight.
The fault needs a receiver that is full for a quarter of a second and sends at the same time.  With
lost packets that happens by chance.

*Found on 2026-12-26: the test failed on GitHub's ARM machine in two of three builds in a row, in "1 MB in
and back, 2 % of the packets lost" and the two checks after it.  The second failure kept version 0.16
from TestFlight.  ADR-0013 was about another fault with the same picture; this one stayed.*

*Measured on a PC, in a copy of the test that repeats this one step, with a small buffer for sending on
kappara's side (16 KB, once 64 KB): with the router as it was, a round stood still for more than 20
seconds within the first 1, 4, 9 and 25 rounds of four runs.  The packets of one such round show the
fault: the router's confirmations have the number 323958, the receiver expects 323957 and has window 0,
and it sends the same segment again after 0.4, 0.8, 1.7, 3.5 and 6.6 seconds.  With the change below,
340 rounds had no such stop, and the longest took 2.5 seconds.*

## Decision

1. **The byte that asks a full receiver does not count as sent.**  `top` stays where it was, so a segment
   without data keeps a number that the receiver accepts.  That is two lines in `tcp_late()` in
   `ios/emu/net.c`.
2. **When the receiver has taken that byte after all, `top` follows at once**, with its confirmation of
   the byte, so that the number is not an old one either.  That is one line in `tcp()`.
3. **`tools/test-net.c` makes the case on purpose.**  A server on kappara's side reads nothing for a
   second, then sends 256 KB, and only then reads.  All 256 KB have to arrive without a pause of 5
   seconds.  The test no longer needs luck to find this.

*Measured with that check: with the router as it was it fails after 6.1 seconds, three times of three.
With the change it passes in 1.0 second, seven times of seven, and the whole test passes.*

## Consequences

- The test with lost packets cannot fail by this cause any more.
- It is not proven that GitHub's ARM machine failed by this cause alone: on a PC the case could be made
  only with a small buffer.  If the test fails there again, the note at the job names the check.
- Any TCP that follows RFC 793 can take kappara's place at the cable, as ADR-0013 wants.
- For kappara on the phone nothing changes.  The app gets the lines with its next version.
- kappara's own TCP stays as it is: it takes a confirmation whatever number the segment has.

## Alternatives

- **Push again until the test passes.**  No work.  It failed two times of three, each try takes about 45
  minutes, and the fault stays.
- **Lose no packets in this test, or give Linux bigger buffers.**  The test passes, and the fault stays.
- **Ask a full receiver with a segment without data, one byte back**, as Linux and BSD do.  Then `top`
  never moves.  But it changes how the router asks kappara, which is tested since ADR-0012, for the same
  gain.
- **Give a segment without data the number of the next byte to send, and not the highest.**  After the
  router has sent something again, that number is an old one for the receiver.  That is why `top` exists.
- **Make kappara's TCP as strict as Linux.**  That would bring the fault to the phone.
