---
id: ADR-0019
title: "The model's device is a stream like the others: a driver, a pushed module, messages, a queue"
status: accepted
date: 2026-12-27
built: no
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
