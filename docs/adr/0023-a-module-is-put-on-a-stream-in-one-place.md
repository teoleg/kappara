---
id: ADR-0023
title: "A module or driver is put on a stream and taken off in one place, and a queue that goes is off the list of service routines first"
status: accepted
date: 2026-12-27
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

*Measured when it was built, in QEMU with 4 CPUs.  The new self-test, `test push`, has these
points and two more for pipes.  On the kernel before (`6406863`) every one failed: a close with a
queue that waited and an `I_POP` of one both ended in "panic: unhandled trap" when the list was
run; after 1000 times `ldterm` the kernel had 1530 objects in use where it had 530; the terminal
driver, pushed like a module, said no at its open and was on the stream all the same.  On the
kernel with this change: 200 closes and 200 pops, each followed by 12 writes that take the freed
memory, and the kernel goes on; `ldterm` 1000 times, 530 objects in use before and 530 after; the
refused push answers -1, keeps no memory, and the stream passes a byte as before.  `test mknod`
closes its `delay` file without a wait.  `make test` passes whole, with 25 self-tests.*

## Consequences

- No program can stop the kernel this way.
- ADR-0019 can give the model's driver a service routine. That is why this comes before it.
- How a stream is put together and taken apart is in two functions, with the names System V has.
- A message that a module still holds when its stream is closed is freed, as today.
- *Found when it was built:* a pipe had the same fault.  The end that was closed freed its queues,
  and the other end went on pointing at them.  A program that wrote into a pipe after the reader
  had closed stopped the kernel ("panic: unhandled trap" in `stream_putmsg`); a pipeline whose
  reader ends first does that.  The head's own pair goes through `qdetach` now, which points the
  other end at nothing, and the write answers -1.  Unix also sends SIGPIPE.  kappara does not.
- *Found when it was built:* one thing is added to the order of point 1.  From the first line of
  `qdetach` on the pair has the flag `QWCLOSE`, which Solaris has for this: `qenable` does not put
  such a queue on the list, and `streams_run` does not call its service routine.  A clock tick can
  come while the close routine runs, and that routine may have freed what the service routine
  works with.
- *Found when it was built:* a module that was pushed on one end of a pipe was never closed or
  freed, and `I_POP` on the other end took it off with the wrong pointers.  A read queue is marked
  now (`QREADR`), and `SAMESTR` says where a stream's own queues end, both as in System V.  The
  close and `I_POP` take only what belongs to their own end.
- *Found when it was built:* the names were checked against the source of illumos, which is
  Solaris: `qattach`, `qdetach` with its `clmode`, `remove_runlist`, `backq` and `QWCLOSE`
  (`usr/src/uts/common/os/strsubr.c` and `io/stream.c`).  The source of System V Release 4 still
  could not be read.
- *Found after it was built:* the self-test had a fault of its own and failed about one run in
  15.  When a clock tick came between its write and its `I_POP`, the byte was through the module
  and back at the stream head before the module went, and the test took it for the answer to its
  next byte.  The kernel was right.  The test now takes that byte for what it is and counts such
  pops: about one in 3000 in QEMU.
- Not in this decision:
  - System V's close waits up to 15 seconds for each module and driver whose write queue still holds
    messages. kappara frees them at once.
  - The list is worked off only at a clock tick, so a message that waits for a service routine waits
    up to 10 ms.
  - *Found when it was built, and not changed:* a stream that is linked under a multiplexor
    (`I_LINK`) can be closed, and a module popped off it, while it is linked.  The multiplexor
    keeps pointers to the freed queues, and `I_UNLINK` then writes into freed memory.  Tried with a
    program that links `/dev/loop` under the IP of `/dev/udp`: the kernel before and the kernel
    after behave the same, and both go on.  System V keeps a linked stream until it is unlinked.
  - *Found when it was built, and not changed:* between a module's close routine and the moment
    its pair is unlinked, an interrupt can still call the module's put routine.  System V has the
    same.  Solaris has `qprocsoff` for it, which the close routine calls first.  The same holds
    between the linking of a new pair and the end of its open routine.
  - *Found when it was built, and not changed:* `putq` and `getq` do not keep interrupts out, as
    System V does at `splstr`.  A service routine that the clock tick runs can meet a `putq` of a
    system call half done.  Only `delay` has a service routine today.
  - *Found when it was built, and not changed:* when a program's table of open files is full,
    `pipe` answers -1 and does not give back what it made.  One end can stay open under a number
    that the program does not know.

## Alternatives

- **Take the queue off the list in `close` only.** A few lines. `I_POP` keeps the fault, and the
  other three findings stay.
- **Run the waiting service routines right before the queues are freed.** One line, and System V
  does this as well. A service routine that cannot pass its message on may ask to be called again,
  and then the queue is on the list after all.
- **Count who holds a queue**, and free it when the last one lets go. More code in every place that
  touches a queue. In STREAMS a queue has one owner, its stream.
- **Take `delay` out.** It is a module for showing. ADR-0019 brings the next service routine.
