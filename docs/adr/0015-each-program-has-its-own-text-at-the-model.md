---
id: ADR-0015
title: Each program at the model device has a text of its own, and a second one waits
status: accepted
date: 2026-12-26
paths:
  - "uts/os/io/modeldev.c"
  - "uts/virt/virtio_model.c"
  - "include/kappara/io/model_req.h"
  - "ios/emu/dev/virtio_model.c"
  - "ios/emu/model.c"
  - "tools/test-emu-model.py"
---

# ADR-0015: Each program at the model device has a text of its own, and a second one waits

## Context
<!-- tellme: history -->

In the iPhone app the machine computes the model, and programs ask it through `/dev/model`
(ADR-0007).  That decision says: "One program at a time uses the device.  Another one waits."  The
comments in `uts/os/io/modeldev.c`, `include/kappara/io/model_req.h` and `ios/emu/model.c` say that
each open file has a text of its own.

Neither is true.  `/dev/model` is a plain device node, and for such a node all programs that have it
open at the same time share one stream, as in SVR4.  So they share one text number and one queue of
answers.  The machine sees one text into which two programs write.

*Measured on 2026-12-26 in `build/emu` on a PC, with `tellme -v how do i delete a folder` on the first
terminal and `tellme -v how do i leave vi` on the second (Ctrl-X 1) half a second later: the first
stopped with "tellme: the model does not answer", and the second answered right.  Each alone answers
right.*

On the phone this happens when a question is asked in the app while another runs in an `nc` session,
or while `modeld` serves somebody.  It is in every version of the app since the device came
(commit `847e848`).

`tools/test-emu-model.py` said that it tests "two programs that ask at the same time".  It started
the first with `&`.  kappara's shell has no `&`, so the two ran one after the other, and the test
passed.  The same holds for its "`test all` while the model computes".

## Decision

1. **Every open of `/dev/model` gets a stream of its own.**  The node becomes a clone node, as
   `/dev/tcp` is one.  Then each program has its own text number and gets its own answers.  `mmap`
   finds the driver behind a clone node as `open` does.
2. **The machine stays with one text as long as that keeps asking.**  A request for another text
   waits in the device.  When the text in turn has not asked for a quarter of a second, or its
   program has closed the file, the request that has waited longest gets the turn.
3. **Hello and close never wait**, since they compute nothing.  A close answers the waiting requests
   of its own text with an error first; their program is gone.
4. **`tools/test-emu-model.py` asks two questions at the same moment**, from two terminals, and both
   must be answered by the model in about the time of two.  It also runs `test all` on the second
   terminal while the model computes.  When the shell has `&`, the test can use that.

*Measured when it was built, in `build/emu` on a PC with 4 CPUs: the two questions named above, asked at
the same moment, both got their answer from the model, in 7.5 to 9.8 s in three runs; one after the
other they take 8.3 s.  With the quarter of a second set to nothing, the second one had no answer
after 4 minutes.  `test model` now asks from two open files, and fails with the plain node.*

## Consequences

- Two questions at the same moment both get their answer, one after the other.
- For one program nothing changes, and nothing changes where kappara computes the model itself
  (ADR-0005): there each program has always had its own.
- A program that waits shows nothing new meanwhile.  Its answer comes later by the time of the one
  before it.
- As many programs can wait as the queue to the machine has places.  One more is refused, as today.
  *Changed by ADR-0019: one more waits on the driver's queue, and nobody is refused.*
- The three comments become true.

## Alternatives

- **Only point 1.**  The answers would be right.  But what the model keeps while it reads is there once,
  20 MB, and each change of turn reads the whole text again.  Two programs that take turns at every
  request would read about 60,000 tokens for two texts of 500.
- **`CDEV_OPEN_EXCL` in place of a clone node.**  One line.  It is kappara's own flag, for a case where
  SVR4 has the clone device.
- **A lock that programs take.**  Every program that uses the model would have to know it, and a
  program that is stopped must not keep it.
- **Keep what the model has read for several texts at once.**  No reading again and no waiting for
  the turn, but 20 MB for each text on the phone, and the arithmetic is still one at a time.  It can
  come later.
- **Leave it, and say that only one program may ask.**  Costs nothing.  The second program gets an
  error that does not say why.
