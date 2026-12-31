---
id: ADR-0042
title: The iPhone is one more machine: kappara and the app meet only at the devices
status: accepted
date: 2026-12-31
paths:
  - "ios/emu/devices.c"
  - "ios/emu/dev/"
  - "ios/emu/emu.h"
  - "uts/os/io/vt.c"
  - "include/kappara/io/vt.h"
  - "tools/check-border.py"
---

# ADR-0042: The iPhone is one more machine: kappara and the app meet only at the devices

## Context

**What is wrong.** There is a border between kappara and the app, but nobody can see it, and nothing
guards it.

- All the devices that the app plays are in one file, `ios/emu/devices.c`, 953 lines.
- What the app takes from kappara, five files, is written down only in a script
  (`tools/ci-changed.sh`).
- Addresses, the timer's interrupt and the number of the model's device are written twice: once in
  kappara, once in the app.
- Two parts of kappara are written a second time in `ios/`: the terminal (`ios/app/vt.c`, 441 lines)
  and the ELF header (`ios/emu/elf.h`, 28 lines).

**What is right already.** No code of kappara takes anything from `ios/` or asks whether it runs on
a phone. In the app only one file, `ios/app/Machine.m`, talks to the emulator.

**Why it matters.** What is written twice is repaired once. The app's terminal has a limit for the
numbers in terminal codes, kappara's has none: there such a number freezes the kernel (ADR-0043).

**The owner:** "make rule in claude that all code changes related to os componets must be in outside
of ios folder" (2026-12-30). "btw did u clean up dups i saw in ios folder?", "i want to see clear
demarcation between core os and ios which to be like drivers" (2026-12-31).

## Decision

**The iPhone is one more machine that kappara runs on, like QEMU and AWS.**

```
 kappara           the same on every machine
 its drivers       uts/virt/
 ===== the border: registers, interrupts =====
 the devices       ios/emu/dev/  | QEMU | AWS
 iOS               sockets, files, screen
```

1. Only registers, interrupts and memory cross the border, as with a real computer.
2. Nothing in `uts/`, `include/`, `lib/`, `cmd/` and `user/` takes anything from `ios/`.
3. The app takes from kappara only what is in one list, in `docs/APP.md`. It has ten files after
   step C.
4. The build checks 2 and 3, and stops when something crosses the border.

**Each device has two halves, with the same name:**

| device | kappara's driver | the phone's half, `ios/emu/dev/` |
|---|---|---|
| interrupts | `uts/virt/gic.c` | `gic.c` |
| timer | `uts/virt/timer.c` | `timer.c` |
| power, more CPUs | `uts/virt/psci.c` | `psci.c` |
| serial port | `uts/aarch64/uart.c` | `uart.c` |
| clock chip (ADR-0041) | `uts/virt/pl031.c` | `pl031.c` |
| disk | `uts/virt/virtio_blk.c` | `virtio_blk.c`: a file of the app |
| network card | `uts/virt/virtio_net.c` | `virtio_net.c`, behind it `net.c`: iOS's sockets |
| window size, questions of the dashboard | `uts/virt/virtio_console.c` | `virtio_console.c` |
| model | `uts/virt/virtio_model.c` | `virtio_model.c`, behind it `model.c` |

QEMU plays the first seven itself. On AWS `nvme.c` and `ena.c` take the place of disk and network
card.

### Step A: the border

**A1. One file for each device.** `ios/emu/devices.c` is divided into the files of the table. The
code is moved, not written anew. What stays there is the list of the devices, instead of a chain of
`if`:

```c
/* ios/emu/devices.c: what is at which address */
static const struct device devices[] = {
	{ PLAT_GIC_DIST_BASE,    64 << 10,  gicd_read,   gicd_write },
	{ PLAT_GIC_REDIST_BASE,  512 << 10, gicr_read,   gicr_write },
	{ PLAT_PL011_BASE,       4 << 10,   uart_read,   uart_write },
	{ PLAT_VIRTIO_MMIO_BASE, 16 << 10,  virtio_read, virtio_write },
};
```

**A2. Each number once, in kappara.** The app takes the addresses from kappara's own header:

```diff
  /* ios/emu/devices.c */
- #define GICD		0x08000000UL
- #define GICR		0x080a0000UL
- #define UART		0x09000000UL
- #define VIRTIO		0x0a000000UL
+ #include "../../uts/aarch64/platform/virt.h"
```

The place of the model in memory comes from `include/kappara/io/modeldev.h`. The number of its
device moves from `uts/virt/virtio_model.c` to `include/kappara/io/model_req.h`, which both sides
read already.

**A3. The check**, new `tools/check-border.py`, about 80 lines. It runs in every build and names the
file when

- a file of kappara includes something from `ios/`,
- the app includes a file that is not in the list,
- a device has only one half,
- a file of the list does not start the app's test at GitHub.

### Step B: the ELF header

`include/kappara/abi/elf.h` gets the section header, `Elf64_Shdr`, with the names of System V. The
app's `ios/emu/elf.h` goes, and so does the copy in `cmd/objdump.c`.

### Step C: the terminal

The app then draws the screen that kappara's own `uts/os/io/vt.c` makes. First kappara, then the
app.

**C1. kappara's terminal learns what the app's knows.** Today it counts every byte as one place on
the screen, but a sign such as ─ or é has two or three bytes. When you change the console (Ctrl-X
and a number), kappara draws the screen again from what it has counted. Measured in real QEMU: a
line of 58 ─ comes back as three rows, with four signs broken.

```diff
  /* include/kappara/io/vt.h: one place, 4 bytes as before */
  struct vt_cell {
- 	uint8_t ch, fg, bg, flags;
+ 	uint32_t ch : 18;		/* Unicode, emoji too */
+ 	uint32_t fg : 5, bg : 5;	/* 16: the usual colour */
+ 	uint32_t flags : 4;
  };
```

It also learns the few codes that only the app's knows (titles, `CSI X d a e n c`), and gets two
hooks: "this line went off the top" and "answer this question". In the kernel both stay empty.

**C2. The app uses it.** `ios/app/vt.c` goes. What only an app needs stays, about 210 lines in a new
`ios/app/history.c`: 1000 lines of history, new lines for another width, copying.

```c
/* ios/app/history.c */
#define VT_ROWS_MAX 100		/* kappara's own: 60 */
#include "../../uts/os/io/vt.c"
```

**What stays twice: TCP.** `ios/emu/net.c` plays the router at the other end of the cable. QEMU has
such a router too. It is not part of kappara, and kappara's TCP is not used in it.

**What you see then:**

| you | today | then |
|---|---|---|
| look for what plays the disk | in 953 lines | `ios/emu/dev/virtio_blk.c` |
| ask what the app takes from kappara | in a script | one list in `docs/APP.md` |
| somebody crosses the border, Claude too | nothing happens | the build stops and names the file |
| change the console with a line of ─ on the screen | three rows, broken signs | one row, as before |

**How the two stay in step:** there is nothing to copy. App and kernel are built from the same
commit, and both compile the shared files.

**Files, 44 in all** (the `Makefile` and the documents change in more than one step):

- Step A: `ios/emu/dev/dev.h`, `ios/emu/dev/gic.c`, `ios/emu/dev/timer.c`, `ios/emu/dev/psci.c`,
  `ios/emu/dev/uart.c`, `ios/emu/dev/virtio_mmio.c`, `ios/emu/dev/virtio_blk.c`,
  `ios/emu/dev/virtio_net.c`, `ios/emu/dev/virtio_console.c`, `ios/emu/dev/virtio_model.c`,
  `tools/check-border.py` (new), `ios/emu/devices.c`, `ios/emu/emu.h`,
  `include/kappara/io/model_req.h`, `uts/virt/virtio_model.c`, `Makefile`, `tools/ci-changed.sh`,
  `docs/APP.md`, `docs/ARCHITECTURE.md`, `docs/BUILDING.md`, `CLAUDE.md` (the doubles, and the names
  of the tests), and the names of the moved files in
  `docs/adr/0015-each-program-has-its-own-text-at-the-model.md` and
  `docs/adr/0035-corrections-after-an-outside-review.md`
- Step B: `include/kappara/abi/elf.h`, `cmd/objdump.c`, `ios/emu/boot.c`, `ios/emu/main.c`, and
  `ios/emu/elf.h` goes
- Step C1: `uts/os/io/vt_test.c`, `tools/test-terminal.py` (new), `uts/os/io/vt.c`,
  `include/kappara/io/vt.h`, `uts/os/io/tty.c`, `man/terminal.txt`
- Step C2: `ios/app/history.c`, `ios/app/history.h` (new), `ios/app/TerminalView.m`,
  `tools/test-vt.c`, `ios/kappara.xcodeproj/project.pbxproj` (where to look for headers), and
  `ios/app/vt.c`, `ios/app/vt.h` go
- This ADR, its link in `.claude/rules/`, its line in `docs/ADR.md`

**Not changed:** what the app shows and does, STREAMS, TCP/IP, the disk, the schedulers, `tellme`,
the start on AWS.

**Done means.** Each step is a commit of its own, tested before the next one begins:

| step | check | what has to come out |
|---|---|---|
| A, B | the machine code of kappara's kernel, before and after | the same, byte for byte |
| A | `make smoke-emu`; time of a start, `load fs` and `load net` in the app's emulator | passes; as fast as before |
| A | the check, with one wrong include in each direction, on a copy | the build stops, both times |
| B | `objdump` and `nm` for all programs | the same output as before |
| C1 | real QEMU: ─, é, €, an emoji on the screen, console 2 and back | the same signs again |
| C1 | real QEMU: free memory, and the time to print a long file | measured before and after, and told |
| C2 | old and new terminal get the same output of `vi`, `kc`, `load`, `tellme` and `help` | the same screen, place by place |
| C2 | `make check-vt`, all of today's checks | pass |
| all | `make test`, `make smoke-ami`, the app's test at GitHub | pass |

*Step A was built on 2026-12-31. Three files more than in the list: `ios/emu/dev/pl031.c`, which was only in the
table of the devices, and `ios/emu/net.h` and `ios/emu/model.c`, where a comment names the file that calls them.
The table in `ios/emu/devices.c` also says which device is written to with the lock held: the serial port is not,
as before. The emulator is as fast as before: a letter on the serial port costs 3 ns more of 2000.*

*Step B was built on 2026-12-31. The files `docs/APP.md`, `tools/ci-changed.sh` and the `Makefile` name the header now,
too. `objdump` and `nm` say the same as before about all 45 programs and libraries.*

*Step C1 was built on 2026-12-31. Its test is `make smoke-terminal`. Measured in real QEMU: the line of 58 ─ comes back
as one row; `kc` came back with 166 wrong places, and now with none; free memory is the same (240,032 KB); a long file
is printed as fast as before (−1.4 ± 2.9 %). Every sign takes one place, an emoji too, as in the app. A sign above
U+3FFFF is shown as U+FFFD.*

*Step C2 was built on 2026-12-31. The old and the new terminal got the recorded output of `vi`, `kc`, `load`, `help`,
`man`, `ps`, `cat` and others in three windows, with 34 changes of size in each, and that of `tellme` with Gemma in one:
no place differs. With random bytes, sizes and copies four differences were found, and the new way is kept: rows that
come back when the window gets higher have the usual ground; new columns beside `vi` stay empty until it draws, 0.15
seconds later; `ESC M` in the top row ends "the last column is full"; and a place where nothing was written counts as a
blank when the app looks for the prompt. Text that scrolls costs the app 31 ns a letter, before 21, because kappara
copies the whole screen for each new line. The emulator needs 2,000 ns for the same letter. Three files more than in the
list for this step: `ios/app/TerminalView.h`, where a comment names the header, `tools/ci-changed.sh`, and
`tools/test-app.sh`, which takes a picture of `vi` now, the terminal in its usual look.*

## Consequences

- A new device means two files and one line in a table.
- The check sees what is included. It does not see when somebody writes a part of kappara a second
  time. The table with both halves only makes that easier to notice.
- About 200 lines less in `ios/`, about 90 more in kappara's terminal.
- A and B are safe: they move things. C has a risk, because it changes the screen that one types on.
  So it comes last, and goes to the phone by itself.

## Alternatives

- Put the app's code as drivers into `uts/`: then kappara would have code for iOS in it, and would
  not be the same on every machine.
- Leave the app's terminal as it is. In QEMU the PC's terminal program plays that part, so one can
  say that it belongs to the machine. But then every repair is needed twice.
- A repository of its own for the app: then the two could drift apart.

Unix before: System V Release 4 wrote its border between kernel and drivers down, the
[DDI/DKI](https://docs.oracle.com/cd/E36784_01/html/E36860/kernelovr-40.html). A driver uses only
what stands there. Solaris divides the network cards and disks of its [Logical
Domains](https://docs.oracle.com/cd/E19604-01/821-0406/usingvnetwithldoms/index.html) in two halves,
too: one in the system, one on the other side.
