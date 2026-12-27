---
id: ADR-0019
title: "The model's device is a stream like the others: a driver, a pushed module, messages, a queue"
status: accepted
date: 2026-12-27
paths:
  - "uts/virt/virtio_model.c"
  - "uts/os/io/modeldev.c"
  - "include/kappara/io/model_req.h"
  - "cmd/devmodel.h"
---

# ADR-0019: The model's device is a stream like the others: a driver, a pushed module, messages, a queue

## Context

In the iPhone app the machine computes the model, and programs ask it through `/dev/model` (ADR-0007,
ADR-0015).

The owner: "if its driver then why ita not pushed?", "push is corrct way to build stream and use it
messages have to be sent thru stream head and queued up", "with model thing u deviated from streams
arch concepts".

The code deviates in five places.  Points 1 to 3 were Claude's choices when it wrote the code; no ADR
says them.

1. **A request travels as plain data.**  The program writes a block of numbers and reads one back.
   STREAMS has a message kind of its own for requests, sent with `putmsg` and read with `getmsg`
   (System V Release 3).  kappara's TCP, UDP and network card are spoken to that way.  A module that
   works on data would take a request for data.
2. **A wrong request is answered with a hang-up.**  A hang-up means that the device is gone, and the
   file is of no use afterwards.
3. **The driver does not use its queue.**  When the machine has no free place (it has 32), the request
   is refused.
4. **One piece does both jobs.**  It knows the machine, and it knows what programs may say.  So nothing
   can be pushed, and `/proc/streams` shows `strhead -> model`.  For TCP the two jobs are two pieces:
   `strhead -> tcp -> ip`.
5. **The same device file is also mapped as memory.**  System V keeps these apart: a stream is read
   and written, a memory device such as `/dev/mem` is mapped.

## Decision

1. **Two pieces, as with `/dev/tcp`.**  At the bottom is the driver for the machine's device.  On top
   is the module `model`, which the kernel pushes at the open.  `/proc/streams` shows
   `strhead -> model -> virtio_model`.
2. **The driver knows the machine, the module knows the programs.**  The module lets only known
   requests through, one at a time for each open file.  The driver gives them to the machine and sends
   the answers up.  It still checks the size of what it gets, so that popping the module cannot hurt
   the kernel.
3. **A request is a message of its own kind.**  A program sends it with `putmsg` and gets the answer
   with `getmsg`.  The requests stay the ones of today: hello, read these tokens, what comes next.
4. **A wrong request gets an answer that says so**, and the file goes on working.  A hang-up comes only
   when the machine is gone.
5. **A request waits on the driver's queue** when the machine has no free place.  Nobody is refused.
6. **The weights get a device file of their own, `/dev/weights`.**  It is a memory device: it is
   mapped, as today, and nothing else.  `/dev/model` is only for asking, and it is there only where a
   machine computes.
7. **What stays:**
   - The requests are at the level of tokens (ADR-0007, point 3).
   - The machine decides whose turn it is (ADR-0015, points 2 to 4).
   - The app's own code does not change, because the driver speaks to the machine as today.
   - The numbers stay the same to the last bit.
8. **This changes** the device's name in point 3 of ADR-0005 and in point 5 of ADR-0007, and in
   ADR-0015 the sentence "One more is refused".  The rest of the three stays.

Done means, measured:

- `/proc/streams` shows the two pieces while `tellme` asks.
- A wrong request gets its answer, and the next right request on the same file is answered.
- One program with 40 open files sends 40 requests before it reads, and gets 40 answers.
- The two questions at the same moment of ADR-0015 are answered as before.
- `make smoke-big` gives the same numbers in QEMU, in the emulator and on a PC.
- In `build/emu` on a PC the model reads and writes no slower than today.  On the phone it stays near
  280 and 24 tokens a second.
- `make test` passes whole.

*Measured when it was built, in `build/emu` on a PC with 4 CPUs and the real model, and in QEMU.
`/proc/streams` shows `strhead -> model -> virtio_model` while `tellme` asks, and not before or
after; `tools/test-emu-model.py` looks for that now.  The self-test `test model` has the next two
points and more.  An unknown request and a plain `write` each get an answer with an error, and
the hello, the read and the next after them on the same file are answered.  Forty files are open
at one time, ten in each of four threads of one program, because a thread has 16 open files, and
each has sent its request before one answer is read: 40 answers.  On the kernel before
(`dba5ef9`) the same forty got 32 answers and 8 hang-ups.  The module is tested alone as well,
on a pipe where the test plays the machine, so in every kernel: one request is below at a time,
a wrong one is answered in its turn, and 200 closes with requests under way leave the kernel's
memory as it was.  Six faults were put into the module and the driver on purpose, each in a copy
outside the repository, and the test failed for every one: two requests below at one time; a
wrong request dropped; a wrong request answered before its turn; a request without a place
dropped; a close that the machine does not hear of; a size that the driver does not look at.
The two questions at the same moment took 8.0 to 8.2 s in five runs, 7.9 to 8.1 before; one
after the other 7.9 to 9.1 s, 7.9 to 8.9 before.  A question's 527 tokens were read in 2.3 to
2.5 s and its 36 written in 1.6 to 1.8 s; before, 2.3 to 2.4 s and 1.6 to 1.9 s.  The first run
after a build reads for 5.2 to 5.3 s, before and after.  `make smoke-big` passes: 24 scores of
one request are the same numbers in kappara in QEMU and on the PC.  The same request to `modeld`
in the emulator, which goes through the new stream, gives the same 24 numbers.  Not measured on
the phone: that takes a new version of the app.  `make test` passes whole, with 28 self-tests.*

## Consequences

- `push` and `pop` work on the model's stream as on every other.  A module can be put on it, for
  example one that shows every request.
- Another driver can go under the same module later: a program that computes at the other end, as
  with a pseudo terminal, or a model on another machine.  Programs would not change.  That is not in
  this decision.
- The programs that ask change in one place, `cmd/devmodel.h`: `tellme`, `modeld` and the self-test.
- The answer still goes up from the interrupt, which System V allows.  kappara runs queue work only at
  the clock tick, 100 times a second; through that, every request would wait up to 10 ms more.
- `ll /dev` in QEMU shows `weights` and no `model`.
- One driver number more (33), and one name more in the list for `push`.
- The phone gets it with the next app version.
- *Found when it was built:* the driver before could lose the word that a file was closed.  When
  the queue to the machine was full at that moment, the word was dropped, and the machine kept
  the text of that file for good; it has 32.  The new driver keeps a closed file on a list until
  the machine has the word.  The self-test closes 40 files one after the other that have each
  asked, and a driver that tells the machine nothing fails it.
- *Found when it was built:* the driver before gave the machine the memory of the program's
  message itself, and took an answer of any length.  The new one has a page of 32 places that
  never move and copies each request into one.  An answer that is not whole counts as none: the
  program gets error 5, which is EIO in every Unix.
- *Found when it was built:* the driver needs no service routine, which ADR-0023 expected here.
  Its write put routine puts the request on the queue and starts the machine, and the interrupt
  starts it again: the shape of a System V driver for a device that is busy.  So no request
  waits for a clock tick.
- *Found when it was built:* nothing sends a hang-up today.  The machine in the app cannot go
  away while kappara runs.  The module passes a hang-up from below on, for a driver that can
  lose its machine.
- *Found when it was built:* without the module, after `I_POP`, the driver drops what is not a
  request of the right size and gives no answer.  It looks at the size for the kernel's sake.
- *Found when it was built, and not changed:* the machine keeps 32 texts (`TEXTS` in
  `ios/emu/model.c`) and takes one when it first hears of a file.  With more than 32 files that
  have asked and are still open, the requests of one more get an error from the machine until
  another file is closed.  That is the app's code, which this decision leaves as it is.
- *Found when it was built, and not changed:* the stream head waits for room on a full stream
  only for a message with a data part, and a request has none.  A program that sends requests
  and never reads the answers makes the kernel keep them all until the file is closed.  In
  System V `putmsg` waits for room for every message that is not urgent.
- *Found when it was built, and not changed:* `/proc/streams` shows the end of a pipe with a
  pushed module as `strhead -> model -> strhead`, because it walks on into the other end.
- *Found when it was built, and not changed:* what a program writes to `/dev/weights` is taken
  and goes nowhere, and reading it gives the end of the file at once.

## Alternatives

- **Leave it.**  It works and is measured.  The five deviations stay.
- **Only points 3 and 4, in one piece.**  Smaller.  Nothing can be pushed, and nothing can replace the
  machine below.
- **Ask with `ioctl`**, System V's other way to speak to a driver.  One system call for a request
  instead of two.  But `ioctl` is for setting a stream up, and System V's own services (TPI, DLPI) use
  messages.
- **Text in and text out**, the model as a stream of characters like a terminal.  The most natural
  stream.  `tellme` needs the scores and the positions for its checks (ADR-0014, points 4 and 5).  It
  can be a module on top later.
- **Let the driver's queues decide whose turn it is**, and make the machine a plain calculator.
  Cleaner.  ADR-0015 was built and measured the other way; it can follow as a step of its own.
- **Tokens in the data part of the message**, any number in one request.  Fewer requests for a long
  text.  It changes what the machine takes, so the app's code would change.  Not measured.
