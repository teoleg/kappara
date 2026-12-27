---
id: ADR-0007
title: The iPhone app has its own small emulator, and the model is a device in it
status: accepted
date: 2026-12-25
paths:
  - "ios/**"
  - "cmd/devmodel.h"
  - "uts/os/io/modeldev.c"
---

# ADR-0007: Own emulator, and the model as a device

## Context

The owner wants kappara as an iPhone app of its own ([`APP.md`](../APP.md)).  iOS allows an app
neither to use the processor's privileged modes nor to make machine code while it runs.

In UTM the model's arithmetic is emulated.  The PC server for benchmarks runs the same model
outside an emulator, about 25 times as fast as kappara in QEMU on the same machine, and since
`SAME_MATHS` with exactly the same scores.

kappara asks little of a machine.  Its kernel has 113 different instructions, and `tellme`, with
the vector code, 151.

## Decision

1. **The app has an emulator written for kappara**, an interpreter in C.  It knows the instructions,
   system registers and devices that kappara uses, and stops with a message at any other.
2. **It looks like QEMU's `virt` machine**, so that one kernel runs in both.
3. **The model is a device.**  A driver gives it to programs.  The commands are at the level of
   tokens: read these from this position, give the scores after them.  Not single multiplications,
   because everything between those would stay emulated.
4. **The device computes with `cmd/bigmodel.h`**, compiled for the iPhone's chip.  Its results must be equal
   to the last bit to those in `docs/BENCHMARK.md`.
5. **Without the device all is as today**: `/dev/model` is mapped and the program computes (ADR-0005).
   *Changed by ADR-0019: what is mapped is `/dev/weights`, with the device too.  `/dev/model` is
   there only with the device.*

## Consequences

- The model's speed no longer depends on the emulator.  All other programs' speed does.
- `cmd/bigmodel.h` gets a third set of inner loops, for NEON.  Real ARM servers can use them too.
- kappara needs 256 MB of memory in the app; the weights are outside it.
- Two emulators have to run the tests.  QEMU stays the reference.
- One program at a time uses the device.  Another one waits.

## Alternatives

- **QEMU in our app.**  Complete and proven.  But it is large, hard to build for iOS, and under the
  GPL, which is hard to reconcile with the App Store's terms and would cover our app as well.
- **kappara compiled as a normal app, without an emulator.**  The fastest.  But there is no memory
  protection between programs, no `exec` of files that are copied in, and `fork` and the page
  tables would have to be replaced.  It would no longer be the same system.
- **Staying with UTM.**  No work.  The model stays emulated, and so slow.
