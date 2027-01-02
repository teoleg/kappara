# kappara

[![Kernel](https://github.com/teoleg/kappara/actions/workflows/kernel.yml/badge.svg)](https://github.com/teoleg/kappara/actions/workflows/kernel.yml)
[![Linux QEMU](https://github.com/teoleg/kappara/actions/workflows/linux.yml/badge.svg)](https://github.com/teoleg/kappara/actions/workflows/linux.yml)
[![Mac](https://github.com/teoleg/kappara/actions/workflows/mac.yml/badge.svg)](https://github.com/teoleg/kappara/actions/workflows/mac.yml)
[![iPhone app](https://github.com/teoleg/kappara/actions/workflows/iphone.yml/badge.svg)](https://github.com/teoleg/kappara/actions/workflows/iphone.yml)
[![AMI deploy](https://github.com/teoleg/kappara/actions/workflows/deploy.yml/badge.svg)](https://github.com/teoleg/kappara/actions/workflows/deploy.yml)

**An operating system you can talk to, made for learning how operating systems work.**

**Talk to it.**  Ask kappara how it works, and it answers in its own words.  A language model is part
of the system, Google's Gemma 4.  The kernel hands it to programs as a device, the way Unix hands out
a disk or a terminal.  Before it answers, it reads in kappara's own manual, documents and source code:

```
kappara:/# tellme why does kappara have two schedulers
kappara has two schedulers because it is designed to allow
comparison between different scheduling behaviors for
programs. Specifically, it supports two modes: TS (time
sharing) and EEVDF.
[...]
The reason for having both is to allow users to compare
how different scheduling policies affect performance. For
example, the command `load sched nap` shows the difference
in 5 seconds, indicating that with TS, one thread gets
more time than others, while with EEVDF, it does not.
[...]
(read for this: cmd/load.c; uts/os/proc/sched.c; man
dispadmin; and 2 more)
```

Nothing outside the machine wrote that answer: no cloud, no API key, no GPU, no AI library.

**Learn from it.**  The purpose of kappara is education.  Most systems hide how they work under
millions of lines.  This one is small enough to read, and it shows what it does.  It is a Unix-like
operating system for 64-bit ARM, written from scratch: the kernel, the file system, TCP/IP, the shell,
the C library and the programs, in about 67,000 lines of C and assembly.  Only the functions of
`<math.h>` and the language model come from others.  It runs in QEMU on a PC and as an app on an
iPhone or iPad, and it has run on an ARM server at AWS ([where it runs](#where-it-runs)).  Besides
asking, there are three ways to learn from it:

- **Watch it.**  Nearly every file in `/proc` begins with a few lines that say in plain words what
  it shows.  The app draws the streams as they are at this moment, follows one `read()` from the
  program down to the disk and back, and plays each step of the scheduler in slow motion.
- **Take it apart while it runs.**  Put a module into a stream that is open, change the scheduler
  under load, make a device file of your own.  [Learn by doing](#learn-by-doing) has the
  experiments.
- **Read it.**  The source code of the running system is on board, in `/usr/src`, where Unix has
  kept it since the Seventh Edition.  The manual says of each subject, from `man boot` to
  `man tcp`, how it works, why it was made this way, and which file to open.

## Quick start

You need a cross compiler and QEMU:

```
sudo apt-get install gcc-aarch64-linux-gnu qemu-system-aarch64
```

Build it and start it:

```
make            # produces build/kernel.img
make run        # boots it in QEMU, in this terminal
```

About three seconds later the prompt `kappara:/#` is there.  A few things to type:

| Type | and you get |
|---|---|
| `help` | every command of the shell |
| `man kappara` | what this system is |
| `ps` | the threads |
| `cat /proc/cpuload` | what each core does |
| `halt` | the machine switched off |

If the shell does not answer, `Ctrl-A` and then `x` ends QEMU.  Inside `screen` that is
`Ctrl-A a x`, and inside tmux its own prefix comes first.  `make stop` in another terminal ends
every QEMU that runs.

### With the language model

After a plain `make` the language model is not in the file.  `make fetch-model` takes the
published model, 3 GB, and `make run-big` boots kappara with it
([`docs/BUILDING.md`](docs/BUILDING.md)).  Then `tellme what is a stream` gets an answer.  QEMU
computes the model slowly, about four tokens a second; the iPhone app is where it is fast.

### The tests

To check that the tree is healthy:

```
make test       # 14 smoke tests, then the self-tests of cmd/test
```

It ends with the line `==> ALL TESTS PASS`.  Every other thing that `make` can do is in
[`docs/BUILDING.md`](docs/BUILDING.md#run).

## Learn by doing

Each experiment takes a few minutes, in QEMU or on the iPhone.  Guess first what will happen, then
type.

### Put a module into a running stream

```
kappara:/# open /dev/loop
fd=3
kappara:/# write hello
5 bytes
kappara:/# read
hello
kappara:/# push upper
push: 0
kappara:/# write hello
5 bytes
kappara:/# read
HELLO
```

`/dev/loop` is a driver that sends back what it gets.  `push` put a module between you and the
driver while the stream was open, and neither of them had to know.  `cat /proc/streams` shows it
there: `strhead -> upper -> loop`.  `pop` takes it off again, and `close` ends the stream.  The
terminals, the pipes and the whole network are built from the same parts.

*Read on:* `man streams`, and the module itself, about 50 lines in `uts/os/io/stream_head.c`.

### Give two schedulers the same work

Some threads compute without a pause.  One naps now and then.  Who gets more time of the
processor?

```
load sched nap
dispadmin -d EEVDF
load sched nap
dispadmin -d TS
```

With System V's scheduler the one that naps gets about twice as much as the others.  With EEVDF
all get about the same.  `cat /proc/dispq` shows the decisions one by one.

*Read on:* `man scheduler`, `uts/os/proc/sched.c` and `uts/os/proc/eevdf.c`.

### Make a mistake

```
test segv
```

A thread writes to address 0.  kappara shows the registers of that moment and sends the thread the
signal SIGSEGV.  Then the prompt is back: a mistake in a program ends at most that program.

*Read on:* `man crash`, `uts/aarch64/trap.c` and `uts/os/proc/signal.c`.

### More questions

| Question | Type | Read on |
|---|---|---|
| Why does a fast writer not fill the memory? | `load streams pipe` | `man streams`, `uts/os/io/stream_head.c` |
| What do Ctrl-Z and Ctrl-C do? | `load cpu -t 60`, Ctrl-Z, `jobs`, `bg`, `fg`, Ctrl-C | `man jobs`, `uts/os/io/ldterm.c` |
| What is a file in `/dev`? | `ll /dev`, `mknod /dev/mine c 2 0` | `man mknod`, `uts/os/io/cdevsw.c` |
| What does a connection look like? | `load net open &`, `cat /proc/tcp` | `man tcp`, `uts/os/net/tcp.c` |
| How does a file get onto a disk? | `load fs write`, `cat /proc/mounts` | `man filesystem`, `uts/os/fs/kfs.c` |
| Where does the kernel get small pieces of memory? | `cat /proc/slabinfo` | `man memory`, `uts/os/core/kmem.c` |
| How does one program become two? | `load proc fork` | `man processes`, `uts/os/user/user.c` |
| How does a program call the kernel? | `man syscalls` | `uts/aarch64/vectors.S`, `uts/os/proc/syscall.c` |

`load` has 16 tests, each for one part of the system.  Each says first what it is going to do, and
checks every result (`man load`).

### Write a program of your own

It takes three steps.  Write it in C against kappara's one small shared library, which is its way
to the files, the devices, `/proc` and the network.  Compile it with `kappara-cc`, which
`make sdk` gives.  Copy the file into `/home` over FTP and start it with `exec`.
[`docs/DEVELOP.md`](docs/DEVELOP.md) has every step, with examples that the tests run.

## What sets it apart

### The whole history of Unix, not Linux

**Linux was not its model.  The whole history of Unix is.**  Unix was built and rebuilt for more
than twenty years before Linux began, at Bell Labs, at Berkeley, at AT&T and at Sun.  Each of
them answered some question better than the others, and kappara takes from each the answer that
its author judges the best:

| From | kappara has |
|---|---|
| Research Unix, at Bell Labs | files as bytes, `fork` and `exec`, pipes, the buffer cache of the disk, the device switch and `mknod`.  From its 8th Edition: STREAMS, and `/proc` |
| BSD, at Berkeley | reliable signals, and one list of TCP's connections |
| SunOS | vnodes: one layer above every kind of file system |
| System V Release 4 | STREAMS for the network and the terminals, clone devices, scheduling classes, ELF with a dynamic linker |
| Solaris | the slab allocator, and a network that a program sets up |

Where they differ, SVR4's way comes first.  One part follows Linux: ftrace, which shows the
functions of the kernel while they run.  Solaris had that first, in DTrace.  The whole list, with
the years and with what Linux and the others do instead, is in
[Where the ideas come from](docs/ARCHITECTURE.md#where-the-ideas-come-from).

### A language model inside the system

kappara began as a small operating system.  It still is one, and by now it is a second project
as well: embedding a language model in an operating system.  The model is not an app on top.
Programs reach it through the kernel, the code that computes it was written for kappara, and it
gets the same numbers on a PC, in QEMU and on a phone, to the last bit.  More under
[AI inside the operating system](#ai-inside-the-operating-system).

### It fits in a pocket

kappara is used on an iPhone today, as an app of its own.  iOS lets an app neither take over the
processor nor make machine code while it runs.  So the app brings an emulator that was written
for kappara, a small ARM computer in C with just what kappara uses, and it gives the model's
arithmetic to the phone's real chip.  There Gemma reads about 280 tokens a second and writes
about 24 ([`docs/BENCHMARK.md`](docs/BENCHMARK.md)).  The app has a dashboard, a `/home` that
stays, and telnet and FTP for the computers around it ([`docs/APP.md`](docs/APP.md)).

### Model discovery, written down

Which model is good enough to answer and still fits a phone?  How many bits for a weight, which
instructions of the processor, how much memory?  Nobody could say beforehand, so every step was
measured.  Each choice that is hard to take back is a decision record: what was measured, what
was chosen, and what was turned down ([`docs/ADR.md`](docs/ADR.md)).  The short version is
[The way to this model](#the-way-to-this-model).

## Where it runs

- **On an iPhone**: in kappara's own app ([`docs/APP.md`](docs/APP.md)), or in the free UTM SE
  app.  For UTM SE, open the link in [`docs/PHONE.md`](docs/PHONE.md).  `make phone` builds the
  same package here.
- **In QEMU**, for development: the machine `virt` with a Cortex-A72
  (`qemu-system-aarch64 -M virt,gic-version=3 -cpu cortex-a72`).
- **On AWS Graviton.**  The image from `make ami` has booted real EC2 instances, with network,
  telnet from the internet and a `/home` that survived reboots
  ([`docs/AWS.md`](docs/AWS.md)).

## AI inside the operating system

kappara has **one language model**, Gemma 4 E2B, which Google made.  `tellme` is the command
that asks it.

### How an answer comes about

The model does all of it.  No code reads the words of a question or of an answer.

| Step | What happens |
|---|---|
| 1. Find the texts | The model reads the question and gives the 128 tokens that it finds most likely for it.  Every piece of the manual, the documents and the source code has such a list, made by the same model when kappara was built.  The nearest pieces are taken |
| 2. Answer | The model reads these pieces, then the question, and answers in its own words.  Every question goes this one way |

- **About kappara it answers from kappara's texts, not from memory.**  The manual, the
  documents and the source code of kappara are cut into about 4300 pieces, and the live numbers
  are filled in ([ADR-0029](docs/adr/0029-gemma-learns-kappara-from-its-documents-and-code.md)).  The nearest files
  stand under the answer.
- **One model, and no database.**  The index is one file of about 4 MB, packed into the kernel.
  It can be made anew from the texts and the model at any time.
- **Nobody lists questions or words.**  A typing mistake needs no rule: the model reads
  "schules" as schedule.
- **It learns from you.**  `teach` adds a text, and the model finds it and reads it like a piece
  of the manual:

  ```
  kappara:/# teach what do zebras like = Zebras like jazz.
  kappara:/# tellme which music do zebras enjoy
  Zebras like jazz.
  …
  (read for this: docs/INDIE.md; teach -l; ios/emu/emu.h; and 7 more)
  ```
- **It is written from scratch in C**: about 1300 lines for the language model and 400 for what
  it is asked.  The innermost loops use the vector instructions of the CPU: SVE, or NEON as on
  the iPhone's chip.
- **It is an ordinary program.**  It runs in user mode, and the kernel gives it what it needs:
  files mapped into memory, and floating point registers that are saved only for threads that
  use them ([ADR-0002](docs/adr/0002-fp-state-allocated-on-first-use.md),
  [ADR-0004](docs/adr/0004-sve-state-allocated-on-first-use.md)).

It is a small model and can be wrong: the files under the answer are there to look it up.  On a PC
with 4 CPUs an answer begins after about 15 seconds, and you read along while the model writes
about 20 tokens a second.  How it works and how to teach it is in
[`docs/TELLME.md`](docs/TELLME.md), and what was measured in
[`docs/BENCHMARK.md`](docs/BENCHMARK.md).

### Where the model sits

The kernel gives `tellme` the model through two device files, in one of two ways, and the
program finds out by itself which one it has:

```
  tellme: what the model is asked, text <-> tokens
     |
     +-- A: /dev/weights, the weights as memory.  tellme maps
     |      them and computes itself, on kappara's CPUs.
     |      QEMU on a PC:  make run-big
     |
     +-- B: /dev/model, a stream to the machine that computes:
            strhead -> model -> virtio_model, a module on a
            driver as with /dev/tcp.  tellme sends the messages
            "read these tokens" and "what comes next?", the
            module lets them through one at a time, and the
            driver gives them to a device.  In the iPhone app
            the phone's chip does the arithmetic, with the
            same C code.
```

| | A: kappara computes | B: the machine computes |
|---|---|---|
| Where | QEMU on a PC | the iPhone app |
| The weights | in kappara's memory, all 3 GB | outside kappara: 1.2 GB mapped by the app, 1.8 GB on storage |
| Instructions | SVE2, vectors of 2048 bits | NEON with dot product |

The stack, what depends on what, and the code at each step are in
[`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md#the-language-model-in-the-system).

### The way to this model

| Step | What came of it |
|---|---|
| A story model of 15 million weights, as a program of kappara | It ran, and could say nothing about kappara.  Removed |
| Search by meaning with all-MiniLM-L6-v2, a second and small model | It found the texts until Gemma did that itself.  Removed |
| SmolLM2-1.7B at 4 bits, mapped from the kernel file ([ADR-0005](docs/adr/0005-model-in-the-kernel-file.md)) | It could only say one text again in other words |
| The model as a device, computed by the machine ([ADR-0007](docs/adr/0007-own-emulator-and-ai-device.md)) | 24 seconds for an answer became 1.7 on the iPhone |
| Seven models on the same questions, then three kinds of Gemma 4 ([ADR-0014](docs/adr/0014-the-model-answers-in-its-own-words.md)) | Gemma 4 E2B at 4 bits, which writes its own answers from the texts that were found |
| Gemma makes the index of the texts itself ([ADR-0028](docs/adr/0028-the-model-indexes-the-texts-itself.md)) | One model does all of it.  The search with its lists of words is gone |
| The source code in the index too, and one way for every question ([ADR-0029](docs/adr/0029-gemma-learns-kappara-from-its-documents-and-code.md)) | The nearest texts are always in front of the question.  Gemma no longer says first which of them help |

Not there yet: a conversation that is remembered, and a model that chooses commands for kappara
to run.

## How it is built

**One file boots two ways.**  `build/kernel.img` starts under `qemu-system-aarch64 -kernel`,
which reads the Linux ARM64 Image header at its start, and under UEFI, as on AWS Graviton.  The
trick is in the first 64 bytes.  They are the DOS header of a PE32+ program as well, because
`MZ` happens to be the AArch64 instruction `add x13, x18, #0x16`.  `uts/virt/boot.S` lays out
the rest of the PE/COFF header with its section table, and the firmware, EDK II, jumps to
`efi_pe_entry`.

**Everything that carries characters is a stream.**  Pipes, terminals, `/dev/loop`, `/dev/klog`,
every file in `/proc` and the whole network are SVR4 STREAMS: modules that are pushed and
popped, queues, and message blocks with AT&T's names (`mblk_t`, `qinit`, `streamtab`).  A driver
is found by its number, in `cdevsw[major]`.  The files in `/dev` are made with `mknod` and
removed with `rm`, as since Research Unix, and `strsetup`, after Digital UNIX, shows the drivers
and makes their files again (`man mknod`, `man strsetup`).

**The network is a STREAMS multiplexor.**  IP is the multiplexor.  ICMP, UDP and TCP are modules
above it, and the drivers for loopback, virtio-net and ENA are linked under it with `I_LINK`.
`/dev/tcp` and its friends are SVR4 clone devices: every open gets a stream and a minor number
of its own.  Setting up is the work of a program, the Solaris way.  A driver only carries frames
and shows them as a raw device (`/dev/eth0`, a small DLPI).  `dhcpagent` gets a lease over it
and sets the address with `SIOCSIF*` calls.  Then it starts `ntpd`, which asks a time server how far
off the clock is and corrects it.  ARP is one cache in the kernel (`/proc/arp`) that
holds one packet back while it asks, as BSD does.  See [`docs/DLPI.md`](docs/DLPI.md).

**TCP is whole.**  It has every state of RFC 793 from LISTEN to TIME_WAIT, a backlog of callers
who wait for `accept`, the round-trip estimate of RFC 6298, retransmission that backs off, and a
receive window that follows the back-pressure of STREAMS.  It keeps its connections in one list
and finds the one that a segment is for by its four numbers, as 4.2BSD did.
[`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) has the table of what was built when.

**Files and signals follow the classics.**  An inode lives as a vnode does, by `v_count` and
`vop_inactive`.  Signals are reliable as in 4.2BSD, with handlers that stay and a mask, and
`sigaction` and the numbers are those of POSIX (`SIGTERM` is 15, `SIGKILL` is 9).  Job control,
with `&`, Ctrl-Z, `fg` and `bg`, is that of 4BSD ([`docs/SHELL.md`](docs/SHELL.md), "Jobs").

**Programs are ordinary ELF files.**  They are linked against one small C library (`lib/libc/`)
by kappara's own dynamic linker (`lib/ld-kappara/`), `dlopen` works, and a simple program that
was made for Linux and linked statically runs unchanged, on the few system calls of Linux that
kappara understands ([`docs/INDIE.md`](docs/INDIE.md)).

**Floating point costs only those who use it.**  Programs can use floating point, with Sun's
`<math.h>`, and NEON and SVE.  A thread gets its floating point state at its first such
instruction, so all the others switch as cheaply as before.  The kernel itself computes with
whole numbers only ([ADR-0002](docs/adr/0002-fp-state-allocated-on-first-use.md)).

**Up to four cores.**  The first runs the kernel, the others run programs that calculate
([`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md), "SMP").

No soup for you.

## What's inside

A map of the source.  The files of `/proc` and `/dev` are in [`docs/PROCFS.md`](docs/PROCFS.md).

| File / dir                     | Role                                                              |
|--------------------------------|-------------------------------------------------------------------|
| `uts/virt/boot.S`              | Reset vector + PE32+ EFI Application header + EL2 → EL1 transition |
| `uts/aarch64/vectors.S`        | Exception vector table + KERNEL_ENTRY/EXIT macros                 |
| `uts/aarch64/trap.c`           | Trap dispatch, register dump, EL0-fault → SIGSEGV                 |
| `uts/aarch64/mmu.c`            | Identity-map page tables (44-bit PA), MMU enable, vmap_*          |
| `uts/aarch64/switch.S`         | `context_switch` with per-thread DAIF save/restore                |
| `uts/aarch64/fpsimd.c`         | User FP/NEON and SVE state: allocated on first use, switched per thread |
| `uts/virt/timer.c`             | Generic timer @ 100 Hz                                            |
| `uts/virt/psci.c`              | Switches the machine off (`halt`)                                 |
| `uts/virt/pl031.c`, `uts/os/core/clock.c` | The clock chip, and the kernel's clock, which it starts (ADR-0041) |
| `uts/virt/gic.c`               | GIC v3 distributor + redistributor + sysreg CPU interface         |
| `uts/virt/virtio_net.c`        | virtio-mmio network driver                                        |
| `uts/virt/virtio_blk.c`        | virtio-mmio disk driver: `/home` in the iPhone bundle             |
| `uts/virt/virtio_model.c`      | driver under `/dev/model`, for a machine that computes the language model: the iPhone app |
| `uts/virt/efi_main.c`          | UEFI entry: ACPI 2.0 RSDP lookup + ExitBootServices               |
| `uts/virt/acpi.c`              | Walk RSDP → XSDT → MADT/MCFG/GTDT/FADT (AWS.md stage C)           |
| `uts/virt/pcie.c`              | ECAM bus enumeration; identifies AWS ENA + NVMe (AWS.md stage D)  |
| `uts/virt/nvme.c`              | NVMe 1.4 block driver (polled, 512 B LBAs) (AWS.md stage F)       |
| `uts/virt/ena.c`               | ENA network driver (AWS Nitro; verified on Graviton)              |
| `uts/os/net/arp.c`             | Shared ARP cache (/proc/arp)                                      |
| `uts/os/net/dl.c`              | Raw datalink provider (/dev/eth0, mini-DLPI)                      |
| `cmd/dhcpagent.c`              | Userland DHCP client over raw datalink (docs/DLPI.md)             |
| `cmd/ntpd.c`, `cmd/date.c`     | `ntpd` keeps the clock right with a time server; `date` shows the time and sets it |
| `lib/libc/src/calendar.c`      | Dates, time zones and summer time                                 |
| `/home` on NVMe                | When a controller is present, `/home` is mounted off `nvme0n1p1` and persists across reboots (AWS.md stage F.1) |
| `tools/pad_pe.py`              | Pad `kernel.img` to PE SizeOfImage so EDK II accepts the load     |
| `uts/os/core/pmm.c`            | 4 KB-page freelist allocator (spinlocked for SMP)                 |
| `uts/os/core/kmem.c`           | Slab allocator, `kmalloc`, and `kmem_reap`, which gives pages back (lock order: kmem → pmm) |
| `uts/os/proc/sched.c`          | Per-CPU dispatcher, wait queues, reap path                        |
| `uts/os/proc/eevdf.c`          | The scheduling class EEVDF: the same CPU time for each thread (ADR-0034) |
| `uts/os/proc/signal.c`         | DEC/BSD reliable signals (sigaction, sigsuspend, sigprocmask)     |
| `uts/os/io/streams.c`          | mblk_t / dblk_t / queue_t / putq / getq / service procs           |
| `uts/os/io/stream_head.c`      | Stream head, drivers (loop/null/console/klog), pipes              |
| `uts/os/io/cdevsw.c`           | SVR4 character-device switch keyed by major number                |
| `uts/os/io/tty.c`              | tty / ldterm line discipline                                      |
| `uts/os/fs/vfs.c`              | In-memory dentry/inode tree, fd table, vnode v_count              |
| `uts/os/fs/kfs.c`              | "kappara filesystem" — bitmap, inodes with extents, directories   |
| `uts/os/fs/ramdisk.c`          | Block device backing kfs                                          |
| `uts/os/fs/procfs.c`           | `/proc/*` STREAMS chrdevs (`docs/PROCFS.md`)                      |
| `uts/os/net/ipv4.c`            | IP multiplexor (`/dev/ip`), per-proto fan-out                     |
| `uts/os/net/{icmp,udp,tcp}.c`  | Pushable TPI modules above IP                                     |
| `uts/os/net/lo.c`              | Loopback driver underneath IP                                     |
| `uts/os/core/ftrace.c`         | ftrace: which functions of the kernel run                         |
| `uts/os/proc/syscall.c`        | Syscall table + dispatcher                                        |
| `uts/os/core/kallsyms.c`       | Symbol-name lookup, frame-pointer backtrace                       |
| `uts/os/user/user.c`           | EL0 setup, `sys_execve`, per-thread user stacks                   |
| `uts/os/main.c`                | `kmain` orchestration                                             |
| `user/init.c`                  | Userspace shell (ksh) — runs at EL0                               |
| `user/syscall.h`               | User-side syscall numbers + inline asm wrappers                   |
| `models/`                      | Where the language model comes from, and the checksums of its file |
| `cmd/`                         | `/usr/bin` programs: `ps`, `ping`, `ifconfig`, `netstat`, `test`, `nm`, `ldd`, `objdump`, ...; `tellme`, `teach`, `man` and `status` in `/bin` |
| `cmd/bigmodel.h`, `cmd/maths.h` | The language model and its arithmetic                           |
| `cmd/wording.h`, `cmd/rules.h`, `cmd/manual.h` | What the model is asked and told, and the format of the texts and their index (ADR-0028, ADR-0029) |
| `cmd/modeld.c`, `cmd/completions.h` | The language model for other machines, over HTTP (`docs/BENCHMARK.md`) |
| `cmd/tpi.h`                    | TCP for programs, shared by `ftpd` and `modeld`                  |
| `cmd/load.c`                   | `load`: a test for each part of the system, under load, which checks every answer (`man load`) |
| `cmd/dispadmin.c`              | `dispadmin`: which scheduler the programs use, now and after a restart (ADR-0034, ADR-0036) |
| `cmd/mknod.c`, `cmd/strsetup.c` | `mknod` makes a device file in `/dev`; `strsetup` shows the drivers and makes or removes their device files (ADR-0018) |
| `uts/os/io/modeldev.c`         | `/dev/weights`: the language model, mapped by programs; the module `model` |
| `man/`                         | The manual pages, which `man` shows and the model reads (`docs/TELLME.md`) |
| `lib/libc/`                    | Freestanding libc: crt0, printf, malloc, FILE*, string, io        |
| `lib/libm/`                    | `<math.h>`: Sun's fdlibm, a part of `libc.so`                     |
| `lib/ld-kappara/`              | User-space dynamic linker (relocates DT_NEEDED + DT_HASH)         |
| `lib/libdltest/`               | Sample shared library exercised by `test dl`                      |
| `attic/raspi3b/`               | Retired Raspberry Pi 3 sources; the iPhone app's green terminal uses their letters |
| `tools/gen_kallsyms.sh`        | nm + awk producing the symbol-table .S after pass-1 link          |
| `tools/kappara-cc.in`          | `kappara-cc`, the compiler command of the SDK                     |
| `tools/index-manual.c`         | Packs `man/` and the documents, and lets the model make the index of them; the build runs it |
| `tools/convert-model.py`, `join-model.py`, `ask-model.c` | Make the model's file, put it behind the kernel, try it on a PC |
| `tools/get-model.sh`, `model-parts.sh` | Download Google's weights; the file as the two parts that are published |
| `tools/serve-model.c`, `test-modeld.py`, `run-benchmark.py` | The server of `modeld` on a PC, the test for both, and the benchmarks |
| `ios/emu/`                     | Our own emulator, for the iPhone app (`docs/APP.md`)               |
| `tools/test-emulator.py`       | Compares it with QEMU, instruction by instruction                 |
| `tools/test-emu-model.py`      | Asks kappara in it, with the model as a device                    |
| `tools/test-big.py`            | Asks kappara in QEMU, with the model behind the kernel (`make smoke-big`) |
| `tools/ask-questions.py`, `tellme-questions.txt` | Asks `tellme` a list of questions in the emulator and counts what was found (`docs/BENCHMARK.md`) |
| `tools/test-loops.c`           | Do the model's loops for this machine compute the same?           |
| `tools/make-utm.py`            | Packs the iPhone virtual machine for `make phone`                 |
| `docs/`                        | Reference documentation                                            |

## Docs

| File                     | What's in it                                              |
|--------------------------|-----------------------------------------------------------|
| `docs/SHELL.md`          | Every `ksh` command, with examples                        |
| `docs/KED.md`            | The tiny ed-like editor                                   |
| `docs/VI.md`             | The modal vi-lite editor                                  |
| `docs/PROCFS.md`         | What every `/proc/*` and `/dev/*` exposes                 |
| `docs/ADR.md`, `docs/adr/` | The decisions that are hard to take back: the list, and one file for each |
| `docs/ARCHITECTURE.md`   | Kernel internals: boot, MMU, scheduler, STREAMS, VFS, signals |
| `docs/BUILDING.md`       | Toolchain, build flags, run modes, QEMU quirks            |
| `docs/TELLME.md`         | `tellme`, `teach` and `man`: asking the system, and writing pages |
| `docs/BENCHMARK.md`      | How good and how fast the language model is                  |
| `docs/PHONE.md`          | Running on an iPhone in UTM SE (`make phone`)             |
| `docs/APP.md`            | kappara as an iPhone app of its own: the plan, and the emulator |
| `docs/APPSTORE.md`       | A version for the App Store: its build, the steps at Apple, the texts |
| `docs/PRIVACY.md`        | What the app keeps, and what goes over the network        |
| `docs/DEVELOP.md`        | Writing a program for kappara: the SDK, the C library, copying it in, running it |
| `docs/FTPD.md`           | The FTP server: getting files onto a running kappara      |
| `docs/DLPI.md`           | ARP, `/dev/eth0` and DHCP in user space                   |
| `docs/FTRACE.md`         | ftrace: which functions of the kernel run                 |
| `docs/AWS.md`            | Staged path from QEMU virt to AWS EC2 Graviton via UEFI   |
| `docs/DYNAMIC.md`        | Dynamic linking roadmap (libc PIC → ld-kappara → dlopen)  |
| `docs/INDIE.md`          | Running a simple program made for Linux: what works, and the old roadmap |

## License

MIT.  You may use kappara, change it, publish it and sell it, as long as the copyright line and the
text of the licence stay with it.  [`LICENSE`](LICENSE) has the exact words.  [`NOTICE`](NOTICE) names
the parts that others made, which keep their own licences.
