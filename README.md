# kappara

[![Linux QEMU](https://github.com/teoleg/kappara/actions/workflows/build.yml/badge.svg)](https://github.com/teoleg/kappara/actions/workflows/build.yml)
[![AWS image](https://github.com/teoleg/kappara/actions/workflows/aws.yml/badge.svg)](https://github.com/teoleg/kappara/actions/workflows/aws.yml)
[![Mac](https://github.com/teoleg/kappara/actions/workflows/mac.yml/badge.svg)](https://github.com/teoleg/kappara/actions/workflows/mac.yml)
[![iPhone app](https://github.com/teoleg/kappara/actions/workflows/iphone.yml/badge.svg)](https://github.com/teoleg/kappara/actions/workflows/iphone.yml)
[![AMI deploy](https://github.com/teoleg/kappara/actions/workflows/deploy.yml/badge.svg)](https://github.com/teoleg/kappara/actions/workflows/deploy.yml)

**An operating system that you can ask how it works.**

kappara is a Unix-like operating system for 64-bit ARM, written from scratch: the kernel, the
file system, TCP/IP, the shell and the C library, in fewer than 60,000 lines of C and assembly.
And it has a language model inside.  The kernel hands Google's Gemma 4 to programs as a device,
the way Unix hands out a disk or a terminal.  So you can type a question in plain words, and the
system answers from its own manual, its own source and its own live numbers:

```
kappara:/# tellme how do i delete a folder
To delete a folder, you use the command `rmdir`. This command removes a directory, but it
must be empty. For example, you would use `rmdir work`.
(man mkdir; man rm; man cd; uts/os/fs/kfs.c, line 309; uts/os/fs/kfs.c, line 426)
```

Nothing outside the machine wrote that answer: no cloud, no API key, no GPU, no AI library.
And the machine can be an iPhone.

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

Where they differ, SVR4's way comes first.  The whole list, with the years and with what Linux
and the others do instead, is in
[Where the ideas come from](docs/ARCHITECTURE.md#where-the-ideas-come-from).

### A language model inside the system

kappara began as a small operating system.  It still is one, and by now it is a second project
as well: embedding a language model in an operating system.  The model is not an app on top.
The kernel hands it to programs as two device files.  `/dev/weights` is for a program that maps
the weights and computes by itself.  `/dev/model` is a stream to a machine that computes, built
like `/dev/tcp`, with a module on a driver.  The code that computes Gemma is 1300 lines of C
written for kappara, and it gets the same numbers on a PC, in QEMU and on a phone, to the last
bit.  More under [AI inside the operating system](#ai-inside-the-operating-system).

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
| `tellme what is a stream` | an answer of the system |
| `halt` | the machine switched off |

After a plain `make` the language model is not in the file, and `tellme` shows the passage that
it found, as it is.  `make fetch-model` takes the published model, 3 GB, and `make run-big` boots
kappara with it ([`docs/BUILDING.md`](docs/BUILDING.md)).  QEMU computes the model slowly, about
four tokens a second; the iPhone app is where it is fast.

If the shell does not answer, `Ctrl-A` and then `x` ends QEMU.  Inside `screen` that is
`Ctrl-A a x`, and inside tmux its own prefix comes first.  `make stop` in another terminal ends
every QEMU that runs.

To check that the tree is healthy:

```
make test       # 13 smoke tests, then the 30 self-tests of cmd/test
```

It ends with the line `==> ALL TESTS PASS`.

## Where it runs

- **On an iPhone**, which is where it is used today: as an app of its own, with a dashboard and
  the model on the phone's chip ([`docs/APP.md`](docs/APP.md)), or in the free UTM SE app.  For
  UTM SE, open the link in [`docs/PHONE.md`](docs/PHONE.md); `make phone` builds the same package
  here.
- **In QEMU**, for development: the machine `virt` with a Cortex-A72
  (`qemu-system-aarch64 -M virt,gic-version=3 -cpu cortex-a72`).
- **On AWS Graviton.**  The image from `make ami` has booted real EC2 instances, with network,
  telnet from the internet and a `/home` that survived reboots.  This is parked, and today's
  larger kernel no longer fits its disk layout: see the warning at the top of
  [`docs/AWS.md`](docs/AWS.md).

## AI inside the operating system

kappara has **one language model**, Gemma 4 E2B, which Google made.  It runs on the device
itself: no cloud, no API key, no network, no GPU and no AI library, on an iPhone too.

`tellme` is the command that asks it.  It answers from the manual with live numbers, from the
documents, from the comments in kappara's own source, and from `/proc`.

### How an answer comes about

It takes two steps, and only the second one writes:

| | 1. Find the texts | 2. Answer |
|---|---|---|
| Who | a search index, made with the small neural network [all-MiniLM-L6-v2](models/minilm/README.md) | the language model, [Gemma 4 E2B](models/gemma4/README.md) |
| What it does | compares the meaning of the question with that of about 3600 passages | writes the answer itself: what is about kappara from the passages that were found, general ideas of computing from what it learned |
| Can it write? | no, it only turns a text into 384 numbers | yes, an answer to every question; the passages it used are named under it |
| Size | 22 MB, in every kernel | 3 GB at 4 bits per weight, 1.2 GB of it in memory; in the iPhone app |
| Code | `cmd/meaning.h`, `cmd/maths.h` | `cmd/bigmodel.h`, `cmd/wording.h`, `/dev/weights`, `/dev/model` |

Without the language model, as after a plain `make`, `tellme` shows the passage as it is.

- **About kappara it answers from kappara's texts, not from memory.**  The model gets the
  passages that the search found, with the live numbers filled in, and answers every question
  ([ADR-0027](docs/adr/0027-the-model-answers-every-question.md)).  Where they are from stands
  under the answer.  General ideas of computing it explains from what it learned, and when the
  search finds nothing near a question, a grey line under the answer says that it is from what
  the model learned.
- **Nobody lists questions.**  Every build collects the documents and the source comments and
  works out what each passage means.  A better comment in the source is a better answer.
- **It learns from you.**  `teach` adds an answer, which also serves other questions that mean
  the same:

  ```
  kappara:/# teach what do zebras like = Zebras like jazz.
  kappara:/# tellme which music do zebras enjoy
  Zebras like jazz.
  ```
- **It is written from scratch in C**: about 600 lines for the search and 1300 for the language
  model.  The innermost loops use the vector instructions of the CPU: SVE, or NEON as on the
  iPhone's chip.
- **It is an ordinary program.**  It runs in user mode, and the kernel gives it what it needs:
  files mapped into memory, and floating point registers that are saved only for threads that
  use them ([ADR-0002](docs/adr/0002-fp-state-allocated-on-first-use.md),
  [ADR-0004](docs/adr/0004-sve-state-allocated-on-first-use.md)).

The search is not perfect: of 62 test questions about the source code, 32 got the right text.
The numbers, what was tried and how to teach it are in [`docs/TELLME.md`](docs/TELLME.md).

### Where the model sits

`tellme` is an ordinary program.  The kernel gives it the model through two device files, in one
of two ways, and the program finds out by itself which one it has:

```
  tellme: search, notes, rules, checks, text <-> tokens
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
| Results | the same numbers, to the last bit | the same |

The stack, what depends on what, and the code at each step are in
[`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md#the-language-model-in-the-system).

### The way to this model

| Step | What came of it |
|---|---|
| A story model of 15 million weights, as a program of kappara | It ran, and could say nothing about kappara.  Removed |
| Search by meaning with all-MiniLM-L6-v2 | It stays: it finds the texts.  It cannot write |
| SmolLM2-1.7B at 4 bits, mapped from the kernel file ([ADR-0005](docs/adr/0005-model-in-the-kernel-file.md)) | It could only say one text again in other words |
| The model as a device, computed by the machine ([ADR-0007](docs/adr/0007-own-emulator-and-ai-device.md)) | 24 seconds for an answer became 1.7 on the iPhone |
| Seven models on the same questions, then three kinds of Gemma 4 ([ADR-0014](docs/adr/0014-the-model-answers-in-its-own-words.md)) | Gemma 4 E2B at 4 bits, which writes its own answers from the texts that were found |

Not there yet: training the model on kappara's own texts, a conversation that is remembered, and
a model that chooses commands for kappara to run.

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
and sets the address with `SIOCSIF*` calls.  ARP is one cache in the kernel (`/proc/arp`) that
holds one packet back while it asks, as BSD does.  See [`docs/DLPI.md`](docs/DLPI.md).

**TCP is whole.**  It has every state of RFC 793 from LISTEN to TIME_WAIT, a backlog of callers
who wait for `accept`, the round-trip estimate of RFC 6298, retransmission that backs off, and a
receive window that follows the back-pressure of STREAMS.  It keeps its connections in one list
and finds the one that a segment is for by its four numbers, as 4.2BSD did.
[`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) has the table of what was built when.

**Files and signals follow the classics.**  An inode lives as a vnode does, by `v_count` and
`vop_inactive`.  Signals are reliable as in 4.2BSD, with handlers that stay and a mask, and
`sigaction` and the numbers are those of POSIX (`SIGTERM` is 15, `SIGKILL` is 9).

**Programs are ordinary ELF files.**  They are linked against one small C library (`lib/libc/`)
by kappara's own dynamic linker (`lib/ld-kappara/`), `dlopen` works, and a simple program that
was made for Linux and linked statically runs unchanged, on the few system calls of Linux that
kappara understands ([`docs/INDIE.md`](docs/INDIE.md)).

**You can write programs for it.**  A program is C, linked against that one small shared
library, which is its way to the files, the devices, `/proc` and the network.  `make sdk` gives
the compiler command `kappara-cc`; the file goes into `/home` over FTP and runs with `exec`.
[`docs/DEVELOP.md`](docs/DEVELOP.md) has every step, with examples that the tests run.

**Floating point costs only those who use it.**  Programs can use floating point, NEON and SVE.
A thread gets its floating point state at its first such instruction, so all the others switch
as cheaply as before.  The kernel itself computes with whole numbers only
([ADR-0002](docs/adr/0002-fp-state-allocated-on-first-use.md)).

**Up to four cores.**  The first runs the kernel, the others run programs that calculate
([`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md), "SMP").

No soup for you.

## Targets

| Target            | What it does                                                       |
|-------------------|--------------------------------------------------------------------|
| `make`            | Build `build/kernel.img` (single arch: QEMU virt → AWS Graviton)   |
| `make run`        | Boot under default QEMU args (virt, gic v3, cortex-a72, headless)  |
| `make run-telnet` | Boot with telnetd reachable on `localhost:2323`                    |
| `make run-ftp`    | Boot, then open an `ftp` session to `/home`                        |
| `make test`       | The whole test: 13 smoke tests, then `cmd/test` (30 cases)         |
| `make phone`      | Pack the kernel as an iPhone virtual machine (`docs/PHONE.md`)     |
| `make phone-run`  | Boot that virtual machine here, with the phone's settings          |
| `make sdk`        | Headers, libc and `kappara-cc` for building programs elsewhere     |
| `make stop`       | `pkill` any running QEMU process                                   |
| `make clean`      | Remove `build/`                                                    |
| `make TRACE=1 ...`| Build with the ftrace cyg-profile hooks enabled                    |
| `make ami`        | Produce `build/kappara-ami.img` -- a GPT+ESP raw disk suitable for EC2 Graviton AMI import (AWS.md stage G) |
| `make ami-run`    | Smoke-boot the AMI image under QEMU + AAVMF (UEFI), with a blank `/home` NVMe namespace attached |

## What's inside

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
| `uts/virt/gic.c`               | GIC v3 distributor + redistributor + sysreg CPU interface         |
| `uts/virt/virtio_net.c`        | virtio-mmio network driver                                        |
| `uts/virt/virtio_blk.c`        | virtio-mmio disk driver: `/home` in the iPhone bundle             |
| `uts/virt/virtio_model.c`      | driver under `/dev/model`, for a machine that computes the big model: the iPhone app |
| `uts/virt/efi_main.c`          | UEFI entry: ACPI 2.0 RSDP lookup + ExitBootServices               |
| `uts/virt/acpi.c`              | Walk RSDP → XSDT → MADT/MCFG/GTDT/FADT (AWS.md stage C)           |
| `uts/virt/pcie.c`              | ECAM bus enumeration; identifies AWS ENA + NVMe (AWS.md stage D)  |
| `uts/virt/nvme.c`              | NVMe 1.4 block driver (polled, 512 B LBAs) (AWS.md stage F)       |
| `uts/virt/ena.c`               | ENA network driver (AWS Nitro; verified on Graviton)              |
| `uts/os/net/arp.c`             | Shared ARP cache (/proc/arp)                                      |
| `uts/os/net/dl.c`              | Raw datalink provider (/dev/eth0, mini-DLPI)                      |
| `cmd/dhcpagent.c`              | Userland DHCP client over raw datalink (docs/DLPI.md)             |
| `/home` on NVMe                | When a controller is present, `/home` is mounted off `nvme0n1p1` and persists across reboots (AWS.md stage F.1) |
| `tools/pad_pe.py`              | Pad `kernel.img` to PE SizeOfImage so EDK II accepts the load     |
| `uts/os/core/pmm.c`            | 4 KB-page freelist allocator (spinlocked for SMP)                 |
| `uts/os/core/kmem.c`           | Slab allocator + `kmalloc` size caches (lock order: kmem → pmm)   |
| `uts/os/proc/sched.c`          | Per-CPU dispatcher, wait queues, reap path                        |
| `uts/os/proc/signal.c`         | DEC/BSD reliable signals (sigaction, sigsuspend, sigprocmask)     |
| `uts/os/io/streams.c`          | mblk_t / dblk_t / queue_t / putq / getq / service procs           |
| `uts/os/io/stream_head.c`      | Stream head, drivers (loop/null/console/klog), pipes              |
| `uts/os/io/cdevsw.c`           | SVR4 character-device switch keyed by major number                |
| `uts/os/io/tty.c`              | tty / ldterm line discipline                                      |
| `uts/os/fs/vfs.c`              | In-memory dentry/inode tree, fd table, vnode v_count              |
| `uts/os/fs/kfs.c`              | "kappara filesystem" — bitmap, inodes with extents, directories   |
| `uts/os/fs/ramdisk.c`          | Block device backing kfs                                          |
| `uts/os/fs/procfs.c`           | `/proc/*` STREAMS chrdevs (see list below)                        |
| `uts/os/net/ipv4.c`            | IP multiplexor (`/dev/ip`), per-proto fan-out                     |
| `uts/os/net/{icmp,udp,tcp}.c`  | Pushable TPI modules above IP                                     |
| `uts/os/net/lo.c`              | Loopback driver underneath IP                                     |
| `uts/os/core/ftrace.c`         | Per-CPU function tracer (`make TRACE=1`)                          |
| `uts/os/proc/syscall.c`        | Syscall table + dispatcher                                        |
| `uts/os/core/kallsyms.c`       | Symbol-name lookup, frame-pointer backtrace                       |
| `uts/os/user/user.c`           | EL0 setup, `sys_execve`, per-thread user stacks                   |
| `uts/os/main.c`                | `kmain` orchestration                                             |
| `user/init.c`                  | Userspace shell (ksh) — runs at EL0                               |
| `user/syscall.h`               | User-side syscall numbers + inline asm wrappers                   |
| `models/`                      | The search model's weights, built into the kernel image, and where the big model comes from |
| `cmd/`                         | `/usr/bin` programs: `ps`, `ping`, `ifconfig`, `netstat`, `test`, `nm`, `ldd`, `objdump`, ...; `tellme`, `teach`, `man` and `status` in `/bin` |
| `cmd/meaning.h`, `cmd/maths.h` | The neural network of `tellme` and its arithmetic                |
| `cmd/bigmodel.h`, `cmd/wording.h`, `cmd/rules.h` | The big model, what `tellme` lets it say, and what it is told (ADR-0014) |
| `cmd/modeld.c`, `cmd/completions.h` | The big model for other machines, over HTTP (`docs/BENCHMARK.md`) |
| `cmd/tpi.h`                    | TCP for programs, shared by `ftpd` and `modeld`                  |
| `cmd/load.c`                   | `load`: puts the cores, memory, files, TCP and programs under load, and checks every answer (`man load`) |
| `cmd/mknod.c`, `cmd/strsetup.c` | `mknod` makes a device file in `/dev`; `strsetup` shows the drivers and makes or removes their device files (ADR-0018) |
| `uts/os/io/modeldev.c`         | `/dev/weights`: the big model, mapped by programs; the module `model` |
| `man/`                         | The manual pages, which `man` and `tellme` show (`docs/TELLME.md`) |
| `lib/libc/`                    | Freestanding libc: crt0, printf, malloc, FILE*, string, io        |
| `lib/ld-kappara/`              | User-space dynamic linker (relocates DT_NEEDED + DT_HASH)         |
| `lib/libdltest/`               | Sample shared library exercised by `test dl`                      |
| `attic/raspi3b/`               | Retired Raspberry Pi 3 sources (kept for history)                 |
| `tools/gen_kallsyms.sh`        | nm + awk producing the symbol-table .S after pass-1 link          |
| `tools/kappara-cc.in`          | SDK wrapper compiler used by `smoke-sdk`; `--fp` allows float/NEON |
| `tools/collect-knowledge.py`   | Collects documents and source comments for `tellme`; the build runs it |
| `tools/index-manual.c`         | Packs these and `man/` for `tellme`; the build runs it            |
| `tools/convert-model.py`, `join-model.py`, `ask-model.c` | Make the big model's file, put it behind the kernel, try it on a PC |
| `tools/get-model.sh`, `model-parts.sh` | Download Google's weights; the file as the two parts that are published |
| `tools/serve-model.c`, `test-modeld.py`, `run-benchmark.py` | The server of `modeld` on a PC, the test for both, and the benchmarks |
| `ios/emu/`                     | Our own emulator, for the iPhone app (`docs/APP.md`)               |
| `tools/test-emulator.py`       | Compares it with QEMU, instruction by instruction                 |
| `tools/test-emu-model.py`      | Asks kappara in it, with the model as a device                    |
| `tools/test-big.py`            | Asks kappara in QEMU, with the model behind the kernel (`make smoke-big`) |
| `tools/ask-questions.py`, `tellme-questions.txt` | Asks `tellme` 50 questions in the emulator and writes down what it showed (`docs/BENCHMARK.md`) |
| `tools/test-loops.c`           | Do the model's loops for this machine compute the same?           |
| `tools/convert-minilm.py`      | Turns the `tellme` model's weights into 1-byte numbers            |
| `tools/make-utm.py`            | Packs the iPhone virtual machine for `make phone`                 |
| `docs/`                        | Reference documentation                                            |

### `/proc` entries

| File              | What it shows                                                  |
|-------------------|----------------------------------------------------------------|
| `/proc/ps`        | Threads: tid, state, priority, sched class, name               |
| `/proc/meminfo`   | pmm free pages + slab totals                                   |
| `/proc/slabinfo`  | Per-size-cache: name, obj_size, free / total                   |
| `/proc/streams`   | STREAMS modules by name, drivers by number, open streams       |
| `/proc/ftrace`    | Ring dump (read); `on`/`off`/`reset` (write)                   |
| `/proc/cpuload`   | Per CPU: busy or idle, queue length, current thread            |
| `/proc/mounts`    | Mounted disks: device, mountpoint, type                        |
| `/proc/netif`     | Registered network interfaces + IP/netmask                     |
| `/proc/arp`       | ARP cache: IP, MAC, interface, age                             |
| `/proc/tellme`    | What became of the questions to `tellme`: answered by the model with kappara's texts, or from what it learned (read); one word per question (write) |
| `/proc/slip`      | "not initialised": the SLIP driver needs a Raspberry Pi 3      |
| `/proc/tcp`       | Every TCP stream: state, ports, srtt, cwnd, ...                |
| `/proc/acpi`      | ACPI RSDP / GIC bases / CPU MPIDRs / PCIe ECAM / timer GSIVs   |
| `/proc/pci`       | PCIe enumeration: BDF, vid:did, class, header, MSI-X cap, BARs |
| `/proc/efi`       | EFI memory map: type, physical_start, pages, end               |
| `/proc/nvme`      | NVMe controller summary: vid, model, sn, fw, ns1 size          |

The last four are populated only under the UEFI boot path; on
`-kernel` they print a one-line "not present" stub.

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
| `docs/BENCHMARK.md`      | How good and how fast the big model is                    |
| `docs/PHONE.md`          | Running on an iPhone in UTM SE (`make phone`)             |
| `docs/APP.md`            | kappara as an iPhone app of its own: the plan, and the emulator |
| `docs/DEVELOP.md`        | Writing a program for kappara: the SDK, the C library, copying it in, running it |
| `docs/FTPD.md`           | The FTP server: getting files onto a running kappara      |
| `docs/DLPI.md`           | ARP, `/dev/eth0` and DHCP in user space                   |
| `docs/FTRACE.md`         | Per-CPU function tracer (`make TRACE=1`)                  |
| `docs/AWS.md`            | Staged path from QEMU virt to AWS EC2 Graviton via UEFI   |
| `docs/DYNAMIC.md`        | Dynamic linking roadmap (libc PIC → ld-kappara → dlopen)  |
| `docs/INDIE.md`          | Running a simple program made for Linux: what works, and the old roadmap |

## License

Public domain / unlicensed.  Hack it up however you like.
