# Plan: kappara as an iPhone app

Status: accepted, all steps are done.  The two choices that are hard to take back are in [ADR-0007](adr/0007-own-emulator-and-ai-device.md).

## Why
<!-- tellme: history -->

kappara runs on the iPhone inside UTM SE (`PHONE.md`).  An answer of `tellme` is slow there: on the
owner's iPhone 24 seconds for a short one, 15.8 to read 36 tokens and 8.2 to write 13.  The
emulator goes through the model's arithmetic one instruction at a time; the memory is nearly
too small; and each new version is a new virtual machine with an empty `/home`.  An app of our own
can fix all three.

iOS does not let an app take over the processor or run code that Apple has not
signed.  So the app has an emulator too.  What is new is that it hands the model's arithmetic to the
real chip.

## The parts

```
 iPhone app (Objective-C)       screen, keyboard, files
 ├── emulator (C)               an ARM computer with just what kappara uses
 │    └── kappara               the same kernel, shell, network and programs as today
 └── model (C)                  cmd/bigmodel.h, run directly by the iPhone's chip
```

- **Emulator.**  Our own, in C, in `ios/`.  It has to do only what kappara needs: the kernel uses
  113 different instructions, one interrupt controller, a timer, a serial port, and virtio for disk
  and network.
- **AI device.**  kappara sees a device on the bus, like an accelerator card.  A program says
  "read these tokens" and "how likely is each next token", and the card answers.  Which texts the
  model reads, and what it is told, stays in `tellme`.
- **Screen.**  On top a line that says what the model does, and at its end a key that makes the
  terminal green, as in the PDP-11's time, and back; the app keeps the choice.  Then the terminal.
  Under it two rows of keys: `/proc`, `/dev`, `tellme`, the size of the letters, a wheel for the
  dashboard and Enter, and Esc, Ctrl, Tab, arrows, `|`, `/`.
- **Dashboard.**  Eight screens beside the terminal, with keys at the bottom to choose one: Overview,
  CPU, Scheduler, Memory, Files, Streams, Network and Model.  kappara's numbers come from `/proc`.
- **`/home`.**  A disk file in the app's folder.  It stays when the app is updated, and the Files
  app shows it.
- **Network.**  Connections out through the app's sockets, and in when a switch is on.

The model is not inside the app.  The app fetches it once, 3 GB in two files, checks them, and keeps
them, so that an update is a small download.  The first file, 1.2 GB, is mapped, so iOS can drop its
pages when memory is short.  Of the second, 1.8 GB, only a few hundred rows are read for an answer
(ADR-0014).  kappara itself needs 256 MB.

Everything stays in this repository.  `make` and UTM go on working.

## Steps
<!-- tellme: history -->

Each ends with something that can be checked.  After steps 1 and 2 we decide whether to go on.

| Step | What | Done when |
|---|---|---|
| 1 | The emulator, on a PC | kappara reaches its prompt, `test all` passes 39/39, and it is about as fast as in UTM or faster |
| 2 | The model on ARM chips and the AI device | the scores are the same to the last bit as in [`BENCHMARK.md`](BENCHMARK.md), and the speed is measured on a real ARM chip |
| 3 | The app in the simulated iPhone | a picture of the prompt, made by GitHub |
| 4 | TestFlight | kappara starts on the owner's iPhone |
| 5 | Network, keyboard row, model download, `/home` | `tellme`, `ping` and `vi` work, and files survive an update |
| 6 | The dashboard | it shows the same numbers as `/proc` while `tellme` answers |

Until step 4 no Apple account is needed, and at no point a Mac: GitHub builds, signs and uploads.

## The border

The iPhone is one more machine that kappara runs on, like QEMU and AWS (ADR-0042).  kappara is the same on all
of them.

```
 kappara           the same on every machine
 its drivers       uts/virt/
 ===== the border: registers, interrupts =====
 the devices       ios/emu/dev/  | QEMU | AWS
 iOS               sockets, files, screen
```

- Only registers, interrupts and memory cross the border, as with a real computer.
- Nothing in `uts/`, `include/`, `lib/`, `cmd/` and `user/` takes anything from `ios/`.
- The app takes from kappara only what is in the list below.

Every build runs `tools/check-border.py`.  It reads both tables and ends the build when a file crosses the
border, when a device has only one half, or when a change of a file in the list would not start the app's
test at GitHub.

| device | kappara's driver | the phone's half |
|---|---|---|
| interrupts | `uts/virt/gic.c` | `ios/emu/dev/gic.c` |
| timer | `uts/virt/timer.c` | `ios/emu/dev/timer.c` |
| power, more CPUs | `uts/virt/psci.c` | `ios/emu/dev/psci.c` |
| serial port | `uts/aarch64/uart.c` | `ios/emu/dev/uart.c` |
| clock chip | `uts/virt/pl031.c` | `ios/emu/dev/pl031.c` |
| what all virtio devices share | `uts/virt/virtio_mmio.h` | `ios/emu/dev/virtio_mmio.c` |
| disk | `uts/virt/virtio_blk.c` | `ios/emu/dev/virtio_blk.c`: a file of the app |
| network card | `uts/virt/virtio_net.c` | `ios/emu/dev/virtio_net.c`, behind it `net.c`: iOS's sockets |
| window size, questions of the dashboard | `uts/virt/virtio_console.c` | `ios/emu/dev/virtio_console.c` |
| model | `uts/virt/virtio_model.c` | `ios/emu/dev/virtio_model.c`, behind it `model.c` |

QEMU plays all but the last two itself.  On AWS `nvme.c` and `ena.c` take the place of disk and network card.

### What the app takes from kappara

| file | what for |
|---|---|
| `uts/aarch64/platform/virt.h` | where the memory and the devices are |
| `include/kappara/io/modeldev.h` | where the model is in the memory |
| `include/kappara/abi/elf.h` | how a kernel file is built up |
| `include/kappara/io/model_req.h` | what is asked of the model's device, and its number |
| `cmd/bigmodel.h` | the arithmetic of the model |
| `cmd/maths.h` | the functions that this needs |
| `uts/os/io/vt.c` | the terminal: bytes become a screen of signs |
| `include/kappara/io/vt.h` | the same |
| `attic/raspi3b/font8x8.c` | kappara's letters, for the green terminal |
| `include/kappara/arch/font8x8.h` | the same |
| `include/kappara/core/ftrace.h` | what ftrace writes down of a second, for Scheduler's Snapshot |

Nothing is copied: the app and its kernel are built from one commit, and both compile these files.

## The emulator

`ios/emu/`, about 6,200 lines of C.  `make run-emu` starts kappara in it on a PC.

It cannot translate kappara's instructions into the host's, as QEMU does on a PC, because iOS does
not let an app make machine code.  It decodes each instruction once, into a small record with a
function and its operands.  Each function ends with a jump to the function of the next record.
A comparison and the branch after it are one record.  `emu.h` and `cpu.c` explain the details.

- **Its CPU** is a Cortex-A72 with SDOT, without SVE, AES, SHA and half-precision arithmetic.
- **One to four CPUs**, each a thread of the host.  They sleep when kappara has nothing to do.
  On an iPhone these threads and the model's are started in the class `QOS_CLASS_USER_INITIATED`
  (`start_thread()` in `boot.c`): somebody waits for their work.  An app cannot choose cores, and this
  is how it asks iOS for the fast ones.
- **Devices** at the addresses of QEMU's `virt`: interrupt controller, timer, serial port, disk,
  network card, and the clock chip, which has the iPhone's time and cannot be set.  The interrupt
  controller says that 0 to 15, the calls between CPUs, are edges, and all others levels.  iOS has each block
  that kappara writes to the disk at once.  Where kappara's file system asks for it, `disk_flush()` tells
  iOS that the phone must store what came first before what comes later (`F_BARRIERFSYNC`;
  `ARCHITECTURE.md`, "kfs").
- **A line to ask kappara how it is**, a virtio console: `monitor_ask()` gets a file of `/proc` over it, or
  gives a command to ftrace, and `monitor_raw()` gets an answer that is no text (`ARCHITECTURE.md`, "The
  monitor").  An answer has no fixed length: the room for it grows while it comes, up to 64 MB.  Ctrl-A s shows
  what comes.
- **The size of the window** goes to kappara over the same device, as a virtio console does it: columns
  and rows in its configuration, and an interrupt when they change (`window_size()`).  On a PC the
  emulator asks its own terminal, also when that gets another size (`SIGWINCH`).
- **Off and on.**  `machine_free()` after `machine_run()` leaves nothing, so the app can start kappara again.
  The model stays in memory.  Ctrl-A r does that on a PC.
- **Unknown instructions** are undefined, as on a real CPU; `-v` prints them.  The FP rounding mode
  is ignored: always to nearest.

`tools/test-emulator.py` runs random instructions of all kinds, valid or not, in QEMU and in ours, with
difficult numbers in the registers, and compares all registers and memory.  350,000 of them: no
difference.  About 1 in 200 is missing in ours, and kappara uses none of these.

`make emu-speed`, on the cloud PC that this was developed on:

| Milliseconds   | Ours | QEMU, which makes machine code |
|----------------|------|--------------------------------|
| sorting        | 252  | 150                            |
| checksum       | 237  | 94                             |
| text           | 97   | 25                             |
| floating point | 225  | 218                            |
| vectors        | 112  | 150                            |

UTM SE runs only on Apple's devices, so the comparison with it has to wait for step 4.

## The network

The boundary is the Ethernet cable.  On kappara's side everything is kappara's own, as on any other
machine: the driver of the card, ARP, IP, UDP, TCP, and the programs, which know nothing of a phone.
On the other side `ios/emu/net.c` plays a router, because an app gets no raw network from iOS, only
sockets:

| Address | What |
|---|---|
| 10.0.2.15 | kappara; `dhcpagent` gets it from the router |
| 10.0.2.2 | the router; its ports are those of the phone itself |
| 10.0.2.3 | the name server, which asks iOS |

These are the addresses that QEMU and UTM use.  Each connection of kappara ends at the router and
gets a socket of the phone, so it works over Wi-Fi, mobile network and VPN alike.  Two TCP connections
follow one another: kappara's own to the router, and the phone's to the other machine.

- **Others get in only when the switch "Let other computers in" is on**, in the dashboard.  See below.
- `ping` works for addresses with four numbers, not in a network that has only IPv6.
- When the app is in the background, iOS stops it, unless the switch "In the background" is on
  (`Background.m` below).  Connections may be broken when it comes back.
- **A packet can get lost between kappara and the router**, when a program sends more than the queue of 256
  packets holds.  The router keeps what comes after a gap, up to 32 pieces, and answers each packet at once.
  Until version 12 it kept one piece only, and a transfer with losses could stand still for half a minute.
- **The router answers the question whether it has room again** (ADR-0013).  When it had no room and says
  that it has some, this one packet can get lost.  The other side then asks from time to time: kappara with
  a byte of data, Linux and BSD with a segment without data, one byte back.  Until version 13 the
  router did not answer the second kind, and such a transfer stood still.
- **The router confirms with a number that the other side accepts** (ADR-0016).  When kappara has no room,
  the router asks it from time to time with one byte.  That byte does not count as sent.  Until version 16
  it did, and the router's confirmations then had a number one too high.  kappara takes such a
  confirmation, but Linux and BSD throw it away, and with them at the cable a transfer could stand still.
- iOS asks once whether kappara may look for machines in the local network.

### Other computers come in

The switch opens these ports of the phone, on its address in the Wi-Fi or in its own hotspot, never in the
mobile network:

| Port of the phone | Port of kappara | What | On a Mac |
|---|---|---|---|
| 2323 | 23 | `telnetd`, a shell | `stty raw -echo; nc ADDRESS 2323; stty sane` |
| 2121 | 21 | `ftpd`, files in `/home` | `curl -T FILE ftp://ADDRESS:2121/` |
| 30000 to 30007 | the same | `ftpd`'s copies | |

The dashboard shows these commands with the right address.  Ports under 1024 are not for apps, so the
numbers differ.  kappara sees the other computer's real address.

- **There is no password and no encryption.**  Anyone in the same Wi-Fi can use the shell and the files.
  So the switch is off whenever the app starts.
- It works while the app is open, and behind another app when the switch "In the background" is on
  too.  The phone does not lock itself while the switch is on; when the app was stopped in the
  background, it opens the ports again as it comes back, with the address of that moment.
- Four computers can have a shell at the same time, on tty4 to tty7; a fifth is told that all are in use.
- A laptop that is closed or leaves the Wi-Fi says nothing.  The phone asks after 30 seconds of silence and
  gives the connection up after another 30 (`let_in` in `ios/emu/net.c`), so its terminal gets free.
- `stty raw` makes the Mac send each key at once.  Arrow keys, `vi` and `kc` need that, and Ctrl-C then
  reaches the program in kappara and not `nc`.  So `exit` or Ctrl-D ends the connection.
- With `nc` alone the Mac sends whole lines, and shows and corrects them before that; `telnetd` notices
  and does not show them again.  Commands, `tellme` and `ked` work so.
- Some Wi-Fis, those for guests above all, keep their devices apart.  Nothing helps there but another Wi-Fi
  or the phone's hotspot.

`net_let_in` in `ios/emu/net.c` does it: it accepts a connection and then calls kappara with a TCP
connection of its own.  `build/emu -open` does the same on a PC, for that PC only.

`make smoke-net` lets Linux take kappara's place at the cable: another TCP than ours, with much data,
slow readers, lost packets, pieces in the wrong order, the router's word about room lost on purpose, and
garbage.  `make smoke-emu` then tests it with kappara.

## The model as a device

`ios/emu/model.c`; `build/emu -model FILE` switches it on.  A program sends a request to `/dev/model`
as a message and gets the answer as one, with `putmsg` and `getmsg`
([`ARCHITECTURE.md`](ARCHITECTURE.md#the-language-model-in-the-system) has the
whole way from `tellme` to the chip, with drawings and code).  The host computes it with `cmd/bigmodel.h` on threads of its
own, never more of them than the machine has CPUs.  The file is mapped, so its 1.2 GB are not
kappara's memory, and kappara runs with 256 MB.

The file ends with a table: what each of the 35 layers is told about each of the 262,144 tokens,
1.8 GB.  An answer needs the rows of a few hundred tokens, so the table is not mapped: the emulator
reads a row from storage when a token comes (`record_from_storage`).  The table is the end of `FILE`
or a file of its own, `FILE.2`, which is how the app has it, because GitHub takes 2 GB for a file.

What the model keeps while it reads takes 20 MB, so there is one of that.  Each program that opens
`/dev/model` has a text of its own, and when another one has a turn, its text is read again.  So the
device stays with one text while its program keeps asking.  A request for another text waits until
that one has not asked for a quarter of a second, or has closed the file (`model_thread` in
`dev/virtio_model.c`, ADR-0015).  The queue to the device has 32 places.  kappara's driver keeps one more request
on its own queue until an answer frees a place, so no program is refused (ADR-0019).  The device keeps
32 texts: it takes one when it first hears of a file, and gives it back when the driver says that
the file was closed.  `make smoke-emu-model` asks two questions at the same moment, from two
terminals, and both must get their answer from the model in about the time of the two in a row.

The scores have to be the same to the last bit on every machine.  `make model-check` reads a text
and compares a checksum of all scores with `MODEL_SUM` in the `Makefile`.  GitHub does that on an ARM
server, `ubuntu-24.04-arm`, for every push that changes more than documents
([`BUILDING.md`](BUILDING.md), "What a push starts at GitHub"), and on a PC when it makes the model.  How fast the model is
there, and on the phone, is in [`BENCHMARK.md`](BENCHMARK.md).

**Why the app.**  With the model before, SmolLM2, the owner's iPhone needed 24 seconds in UTM SE for
an answer that read 36 tokens and wrote 13.  The app needed 1.7.

## What the owner does, for step 4
<!-- tellme: history -->

1. In App Store Connect: accept new agreements, and add the app with a name and a bundle ID.
2. Create an App Store Connect API key and store it in the repository's Actions secrets.  It must never
   be in the code or in a chat, because this repository is public.
3. Install it from TestFlight as an internal tester.

## What can go wrong
<!-- tellme: history -->

- **Our emulator may be slower than UTM's**, which has been tuned for years.  Then the shell and
  the small model get slower while the big one gets faster.  Step 1 measures it before anything depends on it.
- **Mistakes in the emulator** look like bugs in kappara.  So the same tests run in QEMU and in it, and
  their results are compared.
- **How fast the model gets is not known yet.**  Step 2 measures it.
- **iOS stops an app in the background.**  kappara pauses then; a long answer has to wait.  A switch
  on the dashboard can keep it running (`Background.m`).
- **TestFlight versions end after 90 days** and need a new upload.
- **The App Store has rules for emulators** and for downloaded data.  TestFlight for one's own team needs no
  review.  What the rules ask of a version for everyone is in [`APPSTORE.md`](APPSTORE.md).

## Not in this plan

A graphics screen, several windows and Apple's neural chip.

## The app

`ios/kappara.xcodeproj`, Objective-C, for iOS 26, on an iPhone or an iPad.  All files in `ios/app/` and `ios/emu/` belong to
it, except the emulator's PC program and its tests.  It packs `build/kernel.img`, so run `make`
before.

- **`history.c`** has what the app's terminal needs besides kappara's own, which makes the screen: the
  last 1000 lines that went off the top, other widths, and the text to copy.  It is plain C, and `make
  check-vt` tests both on a PC.
- **`TerminalView.m`** draws that screen and takes the keys.  46 letters fit across a phone held upright,
  each about 14 points high; until version 0.13 it was 60 letters of 11 points.  Across an iPad fit 80, which
  are about as big.  Somebody who set
  bigger text for all apps in iOS gets up to 1.3 times that.  The keys `A-` and `A+` and two fingers
  change the size, between 5 and 24 points, and the app keeps it for the next start (`text_size()` in
  `Charts.m`).  The texts of the dashboard and of the line on top follow, but less far (`text_scale()`).
  When another number of letters fits, `history.c` lays the lines out again: a long line that was broken
  becomes one line again, and what was at the top of the screen stays there.  The view then tells
  kappara the columns and rows (`resized`), 0.15 seconds after the last change.  A long press selects
  a word, or more when the finger moves, and shows the menu with Copy, Paste and Select All.
- **`dots.c`** has the letters of the other look, green dots on black (the owner, 2026-12-30).  They
  are kappara's own, from its time on the Raspberry Pi (`attic/raspi3b/font8x8.c`): five dots wide
  and seven high, and an eighth row for what hangs under the line.  A cell has room for six dots and
  ten rows, and every row leaves a dark line, as on a tube.  Frames, those of `kc` and of the drawings
  in the documents, are dots too and meet from cell to cell.  Any other sign comes from the usual
  font, in green.
  There is one colour: bold letters and bright colours are brighter, a light ground is reversed, and
  a dark one is not shown.  `TerminalView.m` draws each sign once for a size of the letters and
  copies it from then on.  As many letters fit as in the usual look, so kappara does not notice.
- **`Machine.m`** starts the emulator with 4 CPUs and 256 MB, connects its serial port, and passes on
  the size of the window.
- **`KeyRow.m`** is the keys under the terminal, in two rows, or side by side when the phone is held
  sideways.  Above: `/proc` and `/dev`, `tellme`, `A-` and `A+` for the size of the letters, a wheel
  that opens the dashboard, and Enter.  Below: Esc, Ctrl, Tab, arrows, `|`, `/`, and one that hides
  the keyboard and shows it again.  Ctrl holds for the next letter.  The keys stay when the keyboard
  is hidden, so the screen is for reading then, and the arrows and Enter still work.  A letter key
  acts when the finger touches it; the others, Enter too, when it goes up on the key, so that a
  finger can still leave.
- **`ModelDownload.m`** fetches the model's two files, after a tap on the button that is shown while
  there is none.  iOS does the download, over Wi-Fi only, also when the app is not on the screen; if it
  refuses that, the app does it while it is open.  A file is kept only when its SHA-256 is right, and
  what came of a download that stopped is used when it goes on.  The model of the versions before
  0.15, 0.9 GB, is deleted.
- **`Dashboard.m`** is the frame of the screens behind the key with the wheel, and behind the line on
  top: a head that stays, eight keys at the bottom that choose a screen, and in most screens a
  switch between two or three views.  It asks kappara once a second for `cpuload`,
  `ps`, `meminfo`, `mounts`, `netif`, `tcp`, `slabinfo`, `streams`, `arp` and `tellme`, and not at
  all while nobody looks.  `status.c` reads the answers, and says what happened between two of them
  (`status_changed`); `make check-status` tests it on a PC with a real kappara.  Every screen hears
  each answer, for its pictures of the last minute; the one on the display shows it.  A screen is a
  file of its own (`Pages.h`), built from the parts in `Parts.m`; `Charts.m` draws.
  All sizes are for an iPhone.  On an iPad one number makes them bigger, letters, drawings, charts and keys
  (`screen_scale()` in `Charts.m`, ADR-0073): so often the screen of an iPhone, 402 by 874 points, fits into the
  one of the iPad, 1.3 times on an iPad mini.  A smaller window on the iPad does not change it: there one
  scrolls, and so one does when the iPad is held sideways.
  - **Overview** (`OverviewPage.m`) has a little of everything: the model, the load with a bar for
    each core, memory, how full each disk is, the traffic of all interfaces together, the threads and
    the services.  A tap on a card leads to its screen.  At the bottom is the link to
    [`PRIVACY.md`](PRIVACY.md), which Apple wants
    in the app, and under it are the keys Scheduler, Restart and Switch off.  Each asks before it does
    something.  The key Scheduler has the name of the scheduler that the programs use, from their class
    in `ps`, and changes it (ADR-0034).  For that the app asks for `ts` or `eevdf`: the thread `monitor`
    then runs `dispadmin`, which changes it while the programs run and keeps it for the next start
    (ADR-0036), and answers with `/proc/runq`.
  - **CPU** (`ProcessorPage.m`).  *Load*: the last minute, who uses the cores now, each core with
    what it runs and how many interrupts it took, and what the kernel did in the last second: each
    interrupt of [`/proc/intr`](PROCFS.md) with its handler, how many came on each core, and the threads
    that it woke and how long ago (ADR-0051), then thread switches, system calls, the ready threads in the
    run queues, the load average.  Who uses the cores has five parts: programs in user mode, the system
    calls of programs, the threads of the kernel, interrupts, and nobody.  `ps` has the time of the
    kernel's threads, the table in [`/proc/cpuload`](PROCFS.md) that of the interrupts (ADR-0047), and
    what else is `kernel time` there is the kernel's work for programs.  *Threads*: first the
    interrupts, which go before every thread, then those that `ps` shows, programs first, of each kind
    the busiest first.  A thread is on one core at a
    time, so its percent is of one core, while *Load* counts all four, and a line there says so.  A
    thread that did nothing in the last second has the word of `ps` for its state there.  The idle
    threads are the last, one for each core and in the order of the cores: theirs is the time in
    which the core had nothing to do.  Here and on Overview they are counted by themselves, not among
    the threads of the kernel.
  - **Scheduler** (`SchedulerPage.m`, `SchedulerView.m`).  The four cores, under them the run queue
    of each priority, and under those the threads that sleep.  Above the cores is a box for each kind
    of interrupt, with its number in [`/proc/intr`](PROCFS.md) and how many came in the last second.  A
    thread is a ball with its number.
    The screen shows where they are now.  It looks at [`/proc/runq`](PROCFS.md) about once a second,
    each time up to 50 ms later, by chance: else every look could find a turn at the same moment
    (ADR-0040).  Then the balls go on tracks to their new places: out of a queue to a core, and from
    there back into a queue or to sleep.  A ball has the colour that the screen CPU has for what its
    thread does at that moment: a program, a system call, a thread of the kernel.  It can change on the first
    core only, which is the one that runs the kernel.  A core with nothing to do shows its idle
    thread, a grey ring with that thread's number.  The bar in a core is how much of its 50 ms the
    thread has used.
    There are few words on it: how the two schedulers choose is told by `man scheduler`.
    The switch in the head, "System V" and "EEVDF", chooses which scheduler one sees, and changes
    nothing in kappara.  The screen opens with the one that runs, and goes to the other when that is
    changed.  The one that does not run is grey, with the words "Not running" and no threads.
    With EEVDF there is only one queue of programs, so the rows are something else: how many
    milliseconds away the deadline of a thread is, from 0 to 20 in steps of 4, and "later"
    (ADR-0040).  The row on top is that of the kernel's threads.  A thread climbs while it waits.  In
    "later" are those that had more than their share.  The bar in a core fills in 20 ms then, again and
    again, also when nobody waits.
    Between two looks the scheduler makes hundreds of steps.  A tap on Snapshot records all that happens from
    then on, with commands of ftrace that one can type too (`second:` in `Machine.m`, ADR-0074): each
    interrupt, each step of the scheduler, each call from core to core and each system call.  `ftrace dump` shows
    the same lines then ([`FTRACE.md`](FTRACE.md)).  It ends after one second or about 10,000 of these steps,
    whichever comes first (ADR-0076).  Until then nothing is left out, and the card says how long it was.  At rest
    kappara makes about 700 steps in a second and with eight threads that compute about 2,000.  With four that
    write files it is full after less than a tenth of a second.  While it records, the app asks kappara nothing,
    or the work on the answers would be in it.  So the numbers on the other screens stand still for that second.
    The app keeps the last snapshot of each scheduler until kappara is switched off, so that one can compare them.
    Under the drawing are bars then: how long each program thread had a core in that time.  With more than about
    14 threads only some of the bars have a number.
    In a snapshot a ball is green from the system call on: on the core where its program makes the call, in the
    queue while it waits for the first core, and there.  It is blue again when the program goes on.  A thread that
    needs the first core for something else, its first calculation with decimals or its own start, is green while it
    waits for it.
    That work itself is blue, because ftrace has no event for its end.
    Play shows every step in slow motion, one after the other, as often as one likes.  Nothing is left out.  Where
    the bars were come two lines then, and beside the key stands the step, "297 of 1,236".  *Part* has two
    handles, and only what is between them is played; the white line is where it is now.  While one holds a handle,
    the drawing shows that moment.  When the first one is let go, it plays from there, and after the second one it
    goes on where it was.  The further the finger is below the line, the finer the handle moves, down to a quarter
    of a step for each point.  *Speed* begins where a step takes about a second.  The left end is four times
    slower, and at the right end each step has one picture, 60 in a second.  Both stay as they are for the next
    Play, and a new snapshot begins with all of its second.  The phone does not lock itself while it plays.
    When an interrupt comes (ADR-0052), its box, the line to the core and the edge of the core turn yellow, and in
    the core is the handler, a yellow ball with the stopped thread small beside it.  Each thread that it wakes gets
    a yellow ring and goes into its queue.  When the core goes to another thread because of it, that comes next,
    and then the light goes out.  What another core does in these microseconds comes in between, as it happened.
    When a core calls another one, its edge and its line to the box turn pink (ADR-0053), until the interrupt of
    the called one is over.  A ball is green from the beginning of a system call to its end.  The boxes count every
    interrupt from the beginning of the snapshot.
    Its two keys must not be under the menu.  So on a short display the drawing gets smaller, down to
    three quarters of its size.  Only on an iPhone SE, and on an iPad held sideways, that is not enough, and
    one scrolls.
    `runq.c` works out each picture.  It keeps how everything was after each 4,096 steps, so a handle finds its
    moment at once in a busy second too.
    In a queue ten threads have room, and of more the first eight are drawn and the others are a
    number at its end.  30 threads have room to sleep, and there it is the same.
    `make check-status` plays six real seconds on a PC, with both schedulers.  ftrace and `/proc/dispq` must say the
    same of them.  Each step has a picture, in order and only once, and after it everybody is where the test, with
    code of its own, says.  A jump to a step shows the same as playing up to there, and a part begins and ends
    exactly at its handles.  Every ball is in the drawing, moves without a jump, and none lies on another; only on
    the first core is one in a system call; yellow is only an interrupt and pink only a core that called; and at the
    end the boxes have counted all.
  - **Memory** (`MemoryPage.m`).  *Memory*: what is in use, with the last minute.  *Kernel*: the
    kernel's objects (slab).
  - **Files** (`FilesPage.m`, `LayersView.m`, `CallView.m`, `FileView.m`).  No name of a directory, a file system, a
    disk, a driver or a function is written in the app, and none of a kind of block.
    *Stack*: a drawing of `/proc/layers`, with the boxes and arrows of Streams: a column for each kind of
    file, from VFS down to the disk, and in each box the kernel's function that reads there.  Columns beside
    each other that go through the same layer have one box for it.  Where nothing can be written, no arrow
    goes down.  Kinds with more layers stand first, else their names decide, so a new file moves nothing.
    Seven have room, and the text under the drawing says how many more there are (ADR-0056).  Then comes a
    card for each disk that is mounted: its directory, how full it is, and what is read from it and written
    to it, now and since kappara started (`/proc/mounts`).  Under them are the disk drivers by number
    (`/proc/streams`).
    *Flow*: one `read()` or `write()` of a program, a drawing of [`/proc/bio`](PROCFS.md) (ADR-0062).  On top is the
    program, and under it are the boxes of Stack.  On the left the calls go down, on the right the answers come back,
    and each arrow has its number.  The yellow box is the one at work, and the sentence under the drawing says what it
    does.  What the call did not come to is dark; `/proc/layers` has the names of it.  Each tap on an arrow key is one
    step, forward or back, and nothing moves by the clock.
    The keys look like those of the Scheduler (`PlayKeys` in `Parts.m`).  Record begins a record.  kappara goes on with
    it while the dashboard is closed, so one can type a command.  The next tap on the arrow to the right ends the
    record and shows the first step.  Under the keys is the list of all calls in the record, and a tap chooses one.
    `status.c` takes the record apart (`status_bio`), and makes the boxes, the arrows and the words of each step
    (`status_sight`).  `make check-status` goes through all steps of a record of a running kappara: each one is one box
    further down or up than the one before, with the arrow between these two, and as many bytes are copied as the call
    gave back.
    *Snapshot*: one file, from its name to its blocks, a drawing of [`/proc/buf` and `/proc/extents`](PROCFS.md) at one
    moment (ADR-0063).  The boxes are those of Stack.  In that of the file system are the three things that a file has on
    the disk: 1 the directory with its name, 2 its inode, 3 its data, and the yellow number in one leads to the next.  A
    square is one block, in the buffers and on the disk, and the same 1, 2 and 3 mark these blocks in both.  On the disk it
    is bright when a buffer has the block too.  An arrow down is yellow when a buffer has one of the blocks, else grey.
    The place of a kind in the list of `/proc/buf` decides its colour.  Of a disk with more than 128 blocks only the rows
    with a 1, 2 or 3 are drawn, 8 at most, and `· · ·` stands for the others.  Under the drawing a sentence says what each
    of the three is, and after a tap on a square without a file what that block is.
    When the view is opened it takes a snapshot, and after that only a tap on Snapshot takes another one; the time
    beside the key is the phone's.  Under it is the list of the files on all disks, and how many blocks of each are in
    memory.  A tap on a name or on a square chooses a file, and it stays chosen when the dashboard is closed.  128 files
    have room, and a line says how many more there are.
    `status.c` puts the answers together (`status_snap`), says what is in the boxes and in the sentences (`status_parts`,
    `status_tell`), and which squares get a number (`status_mark`).  `make check-status` reads the same answers with code
    of its own and compares every file, and every square of both disks and of the buffers.
  - **Streams** (`StreamsPage.m`, `StreamsView.m`).  *Open*: the open streams as a drawing, one for
    each kind however many are open, the stream head on top and the driver at the bottom, and the
    streams that are linked under a multiplexor below it.  Over the streams that programs have open stands
    VFS, as it does over the files in Stack, with the kernel's function that reads there, and under the name of
    their stream heads stands the one that VFS calls.  Over those that the kernel built for itself is an empty
    place with the word `kernel` (ADR-0066).  All of it is what `/proc/streams` said a
    second ago; no name of a module or a driver is written in the app, so a module that `push`
    puts on a stream is in the drawing a second later, and a kind that is new has a ring around
    it for six seconds.  Only what the kinds are made of decides their order: those of programs first, then
    the one with the most pieces, then by the names of the pieces, so the same streams give the same
    drawing at every look.  A pipe is two heads; when one end is closed, the other is a head
    alone, a kind of its own that stands behind the others, with kappara's remark `EOF` under its name.  Of a
    stream with more modules than fit, the head, the first modules, "N more" and the driver are
    drawn.  The card "Queues and messages" counts the stream heads, the pairs of queues, the
    messages and TCP's connections in `/proc/slabinfo`.  *Modules and drivers*: the names
    that `push` takes, filled when on an open stream now, and the drivers by number.
  - **Network** (`NetworkPage.m`).  *Traffic*: each interface, see below, and the router and the
    name server.  *Connections*: the services that wait for callers and who is connected, what
    TCP and IP counted, the neighbours that ARP knows, and the switch that lets other computers
    in.  The list has room for 64 connections, and under it stands how many more there are.
  - **Model** (`ModelPage.m`).  *Model*: its state and speed, the button that fetches it, what
    each of the last answers cost, and the answers of `tellme`.  A text that the model only
    reads, as for `test model`, is no answer: one comes into the list with its first word.
    *This iPhone*: the chip, the battery, the heat and the room, the switch "In the background",
    and the memory test.
  - **The network** is shown for each interface by itself: a picture of the last minute like the
    processor's, with one line for the bytes a second that came in and one for those that went out,
    on a scale that follows the traffic; under it both numbers of now, and the totals with the
    packets.  `eth0` is the network card.  `lo0` carries what kappara sends to itself, to
    `127.0.0.1`: the `net` tests of `load` work there, and the network card stays quiet
    meanwhile.  One sum of all interfaces would not say which of them works.  The totals are
    kappara's own counters, four numbers for each interface (`/proc/netif`).  The app stores
    none, so they begin at 0 when kappara starts.  A line parts each interface from the one
    above it, and the last one from the router and the name server, which belong to none.
  - **The share of a core or of a thread** is what it worked between two looks, divided by the
    time between them on the iPhone's clock (`status_share` in `status.c`).  It is never shown
    above 100%: kappara writes its seconds with two decimals and is asked a moment before or
    after that clock is read, so a thread that worked all the time came out as 101 or 102%.
  - **The answers of `tellme`**, in the model's card, are kappara's counters too
    ([`/proc/tellme`](PROCFS.md)), so they also begin at 0 when kappara starts.  Two shares of all
    questions: answered by the model with kappara's texts, and answered from what the model
    learned.  The second stays at 0 since every question goes with texts (ADR-0029).  Under
    them the counts that are not 0: the two again, questions asked without a model, and
    `tellme -m`.
  - **The chip of this iPhone** is what iOS says (`sysctlbyname`): the device, fast and slow cores,
    and whether it has NEON, the dot product of bytes (SDOT), I8MM, SVE and SME.  iOS has no name
    for a feature that no iPhone has, and the card says no then.  Under that, what is in use: the
    chip itself computes the model, with the loops that `cmd/bigmodel.h` was built with for it
    (`big_loops()`: NEON and dot product) on as many threads as `model_open` started.  All other
    programs of kappara run in the emulator and see its processor, a Cortex-A72 with NEON and the
    dot product and without SVE (`cpu_says()` in `ios/emu/cpu.c`).
- **`MemoryTest.m`** is the card "Memory test", the last one of the screen Model, This iPhone.  It measured how big a model fits, before
  Gemma 4 was chosen (ADR-0014), and can do so again.  For each token a model reads all of
  its weights once.  If they do not all fit into the memory, iOS drops pages and reads them from the storage again
  and again.  `memtest.c` does the same with a file of 1.5 GB of random bytes: it reads the first 0.9 GB for 4 seconds
  with four threads, then 1.2, then all, and all again after a pause of 10 seconds, and counts the rounds.  The
  file has no name any more once it is open, so it is gone with the app at the latest.  `make check-memtest`
  tests it on a PC.  There 1.5 GB gave 29 rounds a second with enough memory, and 1.4 when only 1.3 GB were allowed.
- **`main.m`** is the rest: it puts the parts on the screen and does what the keys ask for.  `/proc`
  and `/dev` type `cd` to that folder and `ll`, and `tellme` types that word and a space and shows the
  keyboard, so that only the question is left to type.  They do so only at the shell's prompt
  (`history_prompt`), not into `vi`; the phone buzzes then.  The prompt is found after a change of
  the letter size too: `lay_out` in `history.c` keeps the blanks that stand before the cursor, and so
  the space at the end of the prompt (`make check-vt`).
  The line above the terminal says what the model does, and is looked at twice a second: `Model reads`
  or `Model writes` with the tokens of this piece of work and their speed, `Model ready` with the
  speeds of the last answer, `No language model`, or `kappara is off`.  A token is a short word or a
  part of one.  The emulator counts them (`model_speed()` in `ios/emu/model.c`).
  It also keeps the sums since kappara started and the last four pieces of work, each with its
  tokens and seconds (`model_history()`).  A piece is what one program asked about one text.
  Ctrl-A s prints them, and `tools/test-emu-model.py` checks them against what `tellme -v` says.
- **`Background.m`** is the switch "In the background".  iOS stops an app that is not on the screen,
  and kappara with it; it lets an app go on that follows the phone's location.  So, only while the
  switch is on, the app asks iOS for the location, at the coarsest there is (three kilometres), and
  does not look at what comes: it is not read, not kept, and leaves the phone in no way.  iOS asks
  the person once, and shows its location mark meanwhile; the battery empties faster.  It is off at
  first, and the choice is kept.  `Info.plist` has `location` in `UIBackgroundModes` for it, and
  the sentence that iOS shows when it asks.  The simulated iPhone cannot try it, so the owner does,
  on a phone.  The build for the App Store does not have the switch ([`APPSTORE.md`](APPSTORE.md)).
- **`PrivacyInfo.xcprivacy`** is for Apple: which functions of iOS the app uses that could tell one
  phone from another, and why.  There are four: the app's own settings, the time since the phone
  started, for the speeds, the dates of its own files, and the free space, which the screen Model
  shows.  The app collects nothing.

The app's folder, which the Files app shows, has `home.img`, the disk with `/home`, made at the
first start, and `gemma4.model` with `gemma4.model.2`.  kappara sees a new model after a restart, for
which the app then has a button.  Without the model `tellme` cannot answer and says so; `man` still shows
the pages.

The model is two files in the release `phone`.  GitHub makes them from Google's weights when the
number in `models/gemma4/release` changes (jobs `big` and `phone`;
[`models/gemma4`](../models/gemma4/README.md)).  The app has their SHA-256 in it, the same as in
`models/gemma4/sha256`.

`tools/test-app.sh OUT [MODEL [ask] [store]]` builds the app on a Mac, starts it in the simulated iPhone, types
commands, and leaves what kappara wrote in `OUT`.  Each of its starts is on the list in
[ADR-0075](adr/0075-the-tests-are-one-list.md).  It asks kappara with `stty` how many letters fit
in a row: 46, fewer after `A+`, the same after a new start of the app, and 46 again after `A-`.
While `load net send` keeps 25 connections busy, it shows each of the fifteen views of the dashboard
(`@tour`; `@dashboard 4` opens one view, `Dashboard.h` has the numbers).  For the Scheduler it takes a snapshot of
`load sched nap` (`@snapshot`) and looks at the scheduler that does not run (`@tab`), then changes to EEVDF
(`@eevdf`; `@ts` goes back), does the same there, and plays that snapshot (`@play`).  For Files, Flow it
records what `load fs read` does (`@record`) and goes on to the step in which the driver is at work (four times
`@play`).  It goes to the keys at the end of Overview (`@down`), and to the question that Scheduler asks
(`@switch`).  The last start has to show that kappara kept EEVDF.
On the dashboard no command waits for a time alone: the next one comes when kappara has answered four
times since, a snapshot or a record is there, and its replay is over the first moment.  By the clock alone a
replay was once held in its first moment, on a slow Mac.
Meanwhile the app writes into the file `texts` in its folder what
kappara answered, every text on the screen, and how long the app was busy with it (`-texts YES`).
`tools/check-screens.py` prints the longest of these times for each view, and works out from the answers,
with code of its own, what has to stand there.
With a wrong number or name the test fails at its end, and so it does with a sentence that is cut off, or a
text that the script does not know: who adds one to the dashboard adds it there too.  The version and the
numbers of the model and of the phone are not compared, because kappara does not say them.
One start shows the green look and the usual one (`@green`).  `stty` has to say the same rows and columns in both,
and the next start has to be green by itself.  The app writes how long it took to draw the terminal in each.
When there is a model, it looks with `strsetup -c` whether kappara got it from the app, and asks it nothing.
With `ask` it asks it one question and does nothing else: it presses the key `tellme`, types, and waits until the
dashboard has counted it ([`BUILDING.md`](BUILDING.md), "What a push starts at GitHub").
With `store` it also builds the app as the App Store gets it: for a real iPhone, unsigned, and for a simulated iPad,
where it starts ([`APPSTORE.md`](APPSTORE.md)).

No part of the test looks at a picture.  Pictures are for people, and GitHub's Mac needs 15 seconds for one,
and more than a minute while kappara keeps four cores busy.  So the script takes only those that its line
`pictures` names: who changes a screen writes their names there.  A start that fails leaves one in any case,
and with `store` there is one of each start and of each view of the dashboard.  All starts run, with a picture
or without.

`MODEL` says where the model comes from.  With `none` there is none, as for everyone who starts the app for the
first time.  With `release`, curl fetches the two published files into
the app's folder and their sums are checked.  With `app`, or without `MODEL`, the app fetches them
itself, as on a phone: that is the test of `ModelDownload.m`.  Each of the two took some 10 minutes
on GitHub's Mac.  `MODEL` can be a folder that has the two files already, fetched and checked with
`tools/model-parts.sh parts FOLDER`: they are moved into the app's folder.  `MODEL` can also be the
whole file, `build/gemma4.model`.

GitHub runs the script for each push that changed the app, on an Intel Mac (job `app-on-mac`;
[`BUILDING.md`](BUILDING.md), "What a push starts at GitHub"), and keeps `OUT` for 14 days.  It runs it with `none`,
and with `app` when the push changed what fetches the model.

From April 2027 on App Store Connect takes only apps built with the SDK of Xcode 27.  On 26 December 2026
GitHub tried it twice on a Mac with an Apple chip, and both times the job for the app failed.  Its workflow,
`apple-chip.yml`, is in git's history.  `tools/loop-speed.c`, which ran there too, measures how fast such
a chip does the loops of the model.

### Sending it to the phone

A push with a new number in `ios/release` sends the app to TestFlight by the shortest way: a Mac builds it around
the kernel that "Kernel" has built, and Apple gets it (the job `testflight` of `.github/workflows/iphone.yml`,
`tools/send-app.sh`).  It waits for no test, so that the owner sees a change on the phone while the tests of the
same push run beside it.  What they find is repaired in the next version.  These steps took 6 and a half
minutes of the 22 that version 2.0.42 needed from the push to Apple; the others were for the tests, which it still
waited for.  Apple then needs some minutes of its own.  When the sending fails, the next number sends again.
6 there is version 0.6 on the phone, in TestFlight and on the
dashboard.  It is for the owner's own team only, so Apple does not
review it.  `ios/store` is for a version that can go to everyone, and that one waits for every test
([`APPSTORE.md`](APPSTORE.md)).
Four secrets of the repository are needed: `ASC_KEY`, `ASC_KEY_ID`, `ASC_ISSUER_ID` and
`APPLE_TEAM_ID`.  Apple keeps the certificate.  Xcode only makes the app; no Mac or phone has to be
registered.

### A release

A release has a number such as 1.0 and is made from a version that was in TestFlight: 1.0 is version 0.24, and 2.1
is version 2.1.68.
To make one, add `docs/releases/1.0.md`, and put its number into the link in [`PHONE.md`](PHONE.md).  Its first line names the commit of that version, and the file is the
text of the release page.  The push that brings it starts `.github/workflows/release.yml`.  That makes the tag
`v1.0` on the commit and a page under [Releases](https://github.com/teoleg/kappara/releases), with the source,
with the kernel file that was tested and that the phone got, and with the same kernel packed for UTM.  Nothing is built again, and
nothing is sent: on the phone the
release keeps the number that it had in TestFlight.  GitHub keeps the kernel file of a version for 90 days, and
TestFlight the app, so a release is made in that time.
