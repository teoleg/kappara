---
id: ADR-0023
title: "A module or driver is put on a stream and taken off in one place, and a queue that goes is off the list of service routines first"
status: accepted
date: 2026-12-27
built: no
paths:
  - "uts/os/io/stream_head.c"
  - "uts/os/io/streams.c"
  - "include/kappara/io/streams.h"
---

# ADR-0023: A module or driver is put on a stream and taken off in one place, and a queue that goes is off the list of service routines first

## Context

- A stream is a chain of queue pairs: the stream head, the modules that were pushed, the driver. A
  module can keep a message on its queue and ask to be called later (`putq`, `qenable`). The kernel
  keeps a list of the queues that asked and calls their service routines at every clock tick, 100
  times a second (`streams_run`, `uts/os/io/streams.c`).
- **A queue that goes away stays on that list.** `close` and `I_POP` free a module's queues without
  taking them off the list. At the next tick the kernel reads the freed queue, writes into it, and
  calls a function through it.
  - **Measured** in a trial outside the repository, on the kernel of `1bd0993` in QEMU. A program
    opens `/dev/loop`, pushes `delay`, writes one byte and closes. Then it writes 128 bytes of the
    letter A into a pipe, 12 times, which takes the freed memory. At the next tick the kernel stops:
    "panic: unhandled trap" in `streams_run`, and the address it fails on is `0x4141414141414149`,
    made of the letter A.
  - Without the 12 writes the kernel goes on, but it has used freed memory. With some ticks between
    the write and the close nothing is wrong.
  - Who can reach it: every program, today with `delay`, the only module that has a service routine.
    With ADR-0019 the model's driver gets one too, and then a program that closes `/dev/model` while
    a request waits does the same.
- Read in the code on the way, all in the same four functions (`do_ipush`, `do_ipop`,
  `stream_build`, `stream_close` in `uts/os/io/stream_head.c`):
  - `I_POP` does not call the module's close routine and does not free the messages on its queues. A
    popped `ldterm` leaves its memory behind.
  - `I_PUSH` does not look at what the module's open routine answers. The pushes that the kernel
    makes itself at an open (`ldterm` on a terminal, `icmp`, `udp`, `tcp`) do not look at whether
    the push worked.
  - When memory is missing for one of the five pieces of a new stream, the pieces that were there
    are lost. The same for the two queues of a push.
- ADR-0018 made a driver's "no" at the open count. This is the same for a module, and the other end
  of it: taking apart.
- Where the answer comes from:
  - Streams are from the Eighth Edition of Research Unix. System V Release 3 and 4 made of them the
    STREAMS that kappara follows.
  - There the stream head puts a module or driver on a stream with one function, `qattach`, and
    takes it off with one other, `qdetach`. `qattach` calls the open routine; when that says no, the
    pair is taken off again and the close routine is not called. `qdetach` calls the close routine,
    takes both queues off the list of service routines, frees their messages and then the queues.
  - Solaris says it in its manual: `qprocsoff` "will remove the queue's service routines from the
    list of service routines to be run".
  - The source of System V could not be read here. The two functions are written down from memory.

## Decision

1. **One function takes a queue pair off a stream** (`qdetach`). In this order: the close routine is
   called, if the open happened; both queues leave the list of service routines; their messages are
   freed; the pair is unlinked and freed.
2. **`close`, `I_POP` and an open that was refused all use it.** Nothing else frees a queue.
3. **One function puts a pair on a stream** (`qattach`). It gets the two queues, links them in and
   calls the open routine. When the routine answers below zero, or memory is missing, everything
   that was taken is given back, and the caller hears no.
4. **`I_PUSH` answers -1 when the module says no.** When a push that the kernel makes itself at an
   open fails, the open fails.

Done means, measured:

- The trial of the context is a self-test: open, push `delay`, write, close, fill the memory; 200
  times. The same with `I_POP` in place of the close. The kernel goes on.
- `ldterm` is pushed on a stream and popped, 1000 times. The kernel's memory in use is the same
  before and after.
- A module that says no at its open: `I_PUSH` answers -1, and the stream works as before.
- The self-test of ADR-0018 no longer waits before it closes its `delay` file.
- `make test` passes whole.

## Consequences

- No program can stop the kernel this way.
- ADR-0019 can give the model's driver a service routine. That is why this comes before it.
- How a stream is put together and taken apart is in two functions, with the names System V has.
- A message that a module still holds when its stream is closed is freed, as today.
- Not in this decision:
  - System V's close waits up to 15 seconds for each module and driver whose write queue still holds
    messages. kappara frees them at once.
  - The list is worked off only at a clock tick, so a message that waits for a service routine waits
    up to 10 ms.

## Alternatives

- **Take the queue off the list in `close` only.** A few lines. `I_POP` keeps the fault, and the
  other three findings stay.
- **Run the waiting service routines right before the queues are freed.** One line, and System V
  does this as well. A service routine that cannot pass its message on may ask to be called again,
  and then the queue is on the list after all.
- **Count who holds a queue**, and free it when the last one lets go. More code in every place that
  touches a queue. In STREAMS a queue has one owner, its stream.
- **Take `delay` out.** It is a module for showing. ADR-0019 brings the next service routine.
