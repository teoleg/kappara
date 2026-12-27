---
id: ADR-0005
title: A big model comes in the kernel file, and programs map it through /dev/model
status: accepted
date: 2026-12-25
paths:
  - "tools/make-utm.py"
  - "uts/virt/boot.S"
  - "uts/aarch64/platform/virt.h"
  - "uts/aarch64/mmu.c"
  - "uts/os/user/user.c"
  - "uts/os/core/uaccess.c"
  - "uts/os/io/cdevsw.c"
  - ".github/workflows/build.yml"
---

# ADR-0005: A big model comes in the kernel file

## Context

`tellme` finds the text that is closest to a question.  It does not understand the question:
"how do you handle interrupts" gets a paragraph about signals.  SmolLM2-1.7B-Instruct
(Apache 2.0), with its original weights, answered 22 of 24 questions well when it was given
the right paragraph.  With 4 bits per weight it is 0.9 GB, and picked the right answer to 76 of 80
simple questions (78 with the original weights).

Nothing in kappara can hold that.  The kernel uses 256 MB of memory, a program gets at most
128 MB by `mmap`, kfs stops at 32 KB per file, and the disk driver reads 512 bytes at a time.

Measured on the owner's iPhone (6 GB, UTM SE) with the phone test, at 2048-bit vectors:

| Million weights per second | 1 CPU | 2 CPUs | 4 CPUs |
|----------------------------|-------|--------|--------|
| 4 bits, one input          | 2632  | 4500   | 5910   |
| 8 bits, one input          | 2498  | 4467   | 5766   |
| 8 bits, 64 inputs (SMOPA)  | 2513  | 4618   | 4841   |

iOS let the virtual machine use at least 2816 MB.

The model multiplies 1.7 billion weights per token.  An answer that reads 120 tokens and
writes 40 therefore takes at least 104 seconds on 1 CPU, 61 on 2 and 46 on 4.

Two ways to have QEMU load 900 MB were tried on a PC.  As a second segment of an ELF kernel
file it used 1172 MB of memory, as an initrd 1985 MB.  UTM on the phone starts ELF files: the
phone test is one.

## Decision

1. **The weights are a segment of the kernel file.**  For the big version the bundle has an ELF
   file with the kernel as today and the weights at physical address 0x60000000.  QEMU puts
   them there before the first instruction.
2. **The kernel finds them by a header** at that address, with a magic number, the size and
   a checksum of the header.  Without it there is no model, and everything is as today.
   Where the memory ends comes from the device tree, no longer from a constant.  The page
   allocator never gets the pages of the model.
3. **`/dev/model` is a character device that can only be mapped and read.**  `mmap` gets an entry
   in `cdevsw`, SVR4's `d_mmap`, and maps the pages themselves: read-only, shared by all
   processes, in 2 MB blocks, at 0x2000000000.  Nothing is copied, `fork` shares them, and exit
   frees only the page tables.
   *Changed by ADR-0019: this device file is `/dev/weights`.  `/dev/model` is only for asking a
   machine that computes, where there is one.*
4. **At first, two bundles were decided; there is only one now** (see the end of this point).
   `kappara.utm.zip` stays at 20 MB.  `kappara-big.utm.zip` has the
   model, asks for 1536 MB of memory, and is published only when something in it is worth
   the download.
   *Changed by the owner on the day it was accepted: there is one bundle, `kappara.utm.zip`, with the
   model.  Two only raised the question of which to take.*
5. **The weights are not in the repository.**  CI downloads the original at a fixed revision,
   checks its hash, converts it, and keeps the result in its cache.
6. **The model only words what `tellme` found.**  It gets the paragraph and the question.  The
   page is still named, the page's own text is shown when the answer has a number or a name
   that is not in it, and with nothing close the answer stays "I do not know".

## Consequences

- No disk driver, no filesystem and no loading time.  Of several programs that use the model
  each needs only its working memory, about 100 MB per 1000 tokens.
- **Each version of the big bundle is a download of about 0.9 GB**, and takes that much space on
  the phone until the old one is deleted.
- iOS may close UTM when other apps need the memory.
- With one CPU an answer takes about two minutes, so starting the other CPUs comes first.  It is
  worth more than any instruction: SMOPA is correct in UTM and no faster, so SME is dropped.
- EC2 starts kappara by UEFI, which does not read ELF.  There the model is absent.
- Done means: two processes map the model and read the same checksum, a write to it ends the
  program, fork and exit leave the free memory as it was, and the 80 questions score
  at least 74 in kappara.

## Alternatives

- **8 bits per weight.**  78 of 80 instead of 76, equally fast, and it would fit the memory.
  But 1.7 GB for every download.
- **A second, read-only disk.**  The usual way, and it needs a driver for large requests, a
  second device and a place in memory for the copy, and time to read it at every start.
- **An initrd.**  The kernel file stays as it is, but QEMU keeps a second copy in memory.
- **A smaller model.**  360M scored 72 of 80 and answered 18 of 24 from the right paragraph.
  Five times as fast, and wrong two to three times as often.
- **Better pages and no model.**  Costs nothing, is fast, and is going on anyway.  It does not make
  `tellme` understand a question that no page answers directly.
