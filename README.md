# kappara

[![Linux QEMU](https://github.com/teoleg/kappara/actions/workflows/build.yml/badge.svg?branch=claude%2Fcustom-os-build-kUWVJ)](https://github.com/teoleg/kappara/actions/workflows/build.yml)
[![AWS image](https://github.com/teoleg/kappara/actions/workflows/aws.yml/badge.svg?branch=claude%2Fcustom-os-build-kUWVJ)](https://github.com/teoleg/kappara/actions/workflows/aws.yml)
[![Mac](https://github.com/teoleg/kappara/actions/workflows/mac.yml/badge.svg?branch=claude%2Fcustom-os-build-kUWVJ)](https://github.com/teoleg/kappara/actions/workflows/mac.yml)
[![iPhone app](https://github.com/teoleg/kappara/actions/workflows/iphone.yml/badge.svg?branch=claude%2Fcustom-os-build-kUWVJ)](https://github.com/teoleg/kappara/actions/workflows/iphone.yml)
[![AMI deploy](https://github.com/teoleg/kappara/actions/workflows/deploy.yml/badge.svg?branch=main)](https://github.com/teoleg/kappara/actions/workflows/deploy.yml)

The first four say whether the last push to the development branch passed its tests where
kappara runs: in QEMU on a Linux PC, as the image for AWS, on a Mac, and in the iPhone app
([`docs/BUILDING.md`](docs/BUILDING.md), "What a push starts at GitHub").

kappara began as a small SVR4-flavored Unix-like operating system for AArch64, written from
scratch.  It still is one.

**Linux was not its model.  The whole history of Unix is**: Research Unix from Bell Labs, BSD,
System V Release 4, SunOS and Solaris.  Each of them answered some question better than the
others, and kappara takes from each the answer that its author judges the best: STREAMS and the
scheduling classes of SVR4, the buffer cache of the first Unix, the signals of BSD, the vnodes of
SunOS, the slab allocator of Solaris.

The whole list of what kappara took from which Unix system is in
[Where the ideas come from](docs/ARCHITECTURE.md#where-the-ideas-come-from).

By now it is a second project as well:

- **Embedding a language model in an operating system.**  The model is not an app on top.  The
  kernel hands it to programs as devices, `/dev/weights` to map it and `/dev/model` to ask it, and
  the system answers questions about itself with it.  The arithmetic is done by kappara itself, or
  by the machine under it: on an iPhone, by the phone's chip.  See
  [AI inside the operating system](#ai-inside-the-operating-system).
- **Model discovery.**  Which model is good enough to answer and still fits a phone?  How many
  bits for a weight, which instructions of the processor, how much memory?  Each step is
  measured and written down as a decision ([`docs/ADR.md`](docs/ADR.md)).  See
  [The way to this model](#the-way-to-this-model).

It runs

- **on an iPhone**, which is where it is used today: as an app of its own, with a
  dashboard and the model on the phone's chip (`docs/APP.md`), or in the free UTM SE
  app (`docs/PHONE.md`);
- **in QEMU** `virt` (`qemu-system-aarch64 -M virt,gic-version=3 -cpu
  cortex-a72`), for development;
- **on AWS Graviton**.  The image from `make ami` has booted real
  EC2 instances, with network, telnet from the internet and a `/home`
  that survived reboots.  This is parked, and today's larger kernel no longer
  fits its disk layout; see the warning at the top of `docs/AWS.md`.

## AI inside the operating system

kappara has **one language model**, Gemma 4 E2B, which Google made.  It runs on the
device itself: no cloud, no API key, no network, no GPU and no AI library, on an iPhone too.

**Ask the system about itself.**  `tellme` answers from the manual with live numbers, from
the documents, from the comments in kappara's own source, and from `/proc`:

```
kappara:/# tellme how do i delete a folder
To delete a folder, you use the command `rmdir`. This command removes a directory, but it
must be empty. For example, you would use `rmdir work`.
(man mkdir; man rm; man cd; uts/os/fs/kfs.c, line 309; uts/os/fs/kfs.c, line 426)

kappara:/# teach what do zebras like = Zebras like jazz.
kappara:/# tellme which music do zebras enjoy
Zebras like jazz.
```

It works in two steps, and only the second one writes:

| | 1. Find the texts | 2. Answer |
|---|---|---|
| Who | a search index, made with the small neural network [all-MiniLM-L6-v2](models/minilm/README.md) | the language model, [Gemma 4 E2B](models/gemma4/README.md) |
| What it does | compares the meaning of the question with that of about 3600 passages | writes the answer itself: what is about kappara from the passages that were found, general ideas of computing from what it learned |
| Can it write? | no, it only turns a text into 384 numbers | yes, an answer to every question; the passages it used are named under it |
| Size | 22 MB, in every kernel | 3 GB at 4 bits per weight, 1.2 GB of it in memory; in the iPhone app |
| Code | `cmd/meaning.h`, `cmd/maths.h` | `cmd/bigmodel.h`, `cmd/wording.h`, `/dev/weights`, `/dev/model` |

Without the language model, as after a plain `make`, `tellme` shows the passage as it is.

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

How it works:

- **About kappara it answers from kappara's texts, not from memory.**  The model gets the
  passages that the search found, with the live numbers filled in, and answers every question
  ([ADR-0027](docs/adr/0027-the-model-answers-every-question.md)).  Where they are from stands
  under the answer.  General ideas of computing it explains from what it learned, and when the
  search finds nothing near a question, a grey line under the answer says that it is from what
  the model learned.
- **Nobody lists questions.**  Every build collects the documents and the source comments and
  works out what each passage means.  A better comment in the source is a better answer.
- **It learns from you.**  `teach` adds an answer, which also serves other questions that
  mean the same.
- **It is written from scratch in C**: about 500 lines for the search and 1300 for the language
  model.  The innermost loops use the vector instructions of the CPU: SVE, or NEON as on the
  iPhone's chip.
- **It is an ordinary program.**  It runs in user mode, and the kernel gives it what it
  needs: files mapped into memory, and floating point registers that are saved only for
  threads that use them ([ADR-0002](docs/adr/0002-fp-state-allocated-on-first-use.md),
  [ADR-0004](docs/adr/0004-sve-state-allocated-on-first-use.md)).

The search is not perfect: of 62 test questions about the source code, 32 got the
right text.  The numbers, what was tried and how to teach it are in
[`docs/TELLME.md`](docs/TELLME.md).

## How it is built

The same `build/kernel.img` boots two ways:

- `qemu-system-aarch64 -kernel build/kernel.img` (dev loop, fast): QEMU
  consumes the Linux ARM64 Image header at offset 0.
- UEFI / AAVMF (Graviton, AAVMF in QEMU): the same 64 bytes double as a
  PE32+ DOS header (`MZ` is an AArch64 `add x13, x18, #0x16`), the rest
  of the PE/COFF + section table is laid out by `uts/virt/boot.S`, and
  EDK II jumps to our `efi_pe_entry`.

The kernel uses SVR4 STREAMS for all character I/O — pipes, ttys, /dev/loop,
/dev/klog, /proc/*, the network stack — with module push/pop, queues, and
message blocks matching the AT&T conventions (mblk_t / qinit / streamtab).
Drivers are discovered via `cdevsw[major]`.  The device files in `/dev` are
made with `mknod` and removed with `rm`, as since Research Unix, and
`strsetup`, after Digital UNIX, shows the drivers and makes their files
again (`man mknod`, `man strsetup`).  Inode lifecycle follows vnode
`v_count` and `vop_inactive`.  Signals are reliable (DEC/BSD-style:
persistent handlers, sigmask, sigaction).  Numbering is POSIX
(SIGTERM=15, SIGKILL=9, ...).

Networking is a STREAMS multiplexor: ip is the mux, ICMP / UDP / TCP are
pushable modules above it, lo0 / virtio-net / ENA are stream
drivers I_LINKed underneath.  Network configuration is userland-driven,
the Solaris way: drivers are dumb datalinks exposing a mini-DLPI raw
device (`/dev/eth0`), a userland `dhcpagent` runs the lease exchange
over raw frames and plumbs the result with `SIOCSIF*` ioctls, ARP lives
in a shared kernel cache (`/proc/arp`, with a BSD-style one-packet hold
queue), and `/dev/tcp` & friends are SVR4 clone devices -- every open
mints its own minor and stream.  See `docs/DLPI.md`.  TCP is the RFC 793 full state
graph (LISTEN through TIME_WAIT) with a multi-accept backlog, RFC 6298 RTT estimation,
exponential-backoff retransmit, and real receive-window advertisement
driven by STREAMS backpressure.  It keeps its connections in one list and finds the one
that a segment is for by its four numbers, as 4.2BSD did.  See `docs/ARCHITECTURE.md` for
the TCP phase table.

Userspace boots through a small freestanding libc (`lib/libc/`) and an
in-tree dynamic linker (`lib/ld-kappara/`) — `cmd/*` programs run from
the in-RAM kfs as PIE ELFs, dlopen works against `lib/libdltest`, and
Linux-ABI static-pie binaries built with raw aarch64 syscalls run
unmodified on top of the syscall shim.

**You can write programs for it.**  A program is C, linked against that one small shared
library, which is its way to the files, the devices, `/proc` and the network.  `make sdk` gives
the compiler command `kappara-cc`; the file goes into `/home` over FTP and runs with `exec`.
[`docs/DEVELOP.md`](docs/DEVELOP.md) has every step, with examples that the tests run.

User programs can use floating point, NEON and SVE.  A thread gets FP state at
its first FP instruction, so everything else switches as cheaply as
before; the kernel itself stays integer-only (`docs/adr/0002-*`).

kappara uses up to four CPU cores.  The first runs the kernel, the others run
programs that calculate (`docs/ARCHITECTURE.md`, "SMP").

No soup for you.

## Quick start

Install cross toolchain + QEMU:

```
sudo apt-get install gcc-aarch64-linux-gnu qemu-system-aarch64
```

Build and run:

```
make            # produces build/kernel.img
make run        # boot under QEMU virt, headless, on stdio
```

You'll get the `kappara:/#` shell.  Type `help` to see commands.  Boot
to prompt is ~3 seconds on QEMU TCG.

To install it on an iPhone, open the link in `docs/PHONE.md`; `make phone`
builds the same package here.

To quit, type `halt`.  If the shell doesn't answer:
- **QEMU stdio escape:** `Ctrl-A` then `x` — note that if you're in
  `screen` or `tmux`, those eat `Ctrl-A` by default; use `Ctrl-A a x`
  in screen, or the tmux prefix to escape it.
- **Last resort:** `make stop` from another terminal kills any running QEMU.

To verify the tree is healthy:

```
make test       # smoke-ftp + smoke-sdk + smoke-linux + smoke-linux-mmap + smoke-tcp + smoke-telnet + smoke-loss + smoke-tellme + smoke-disk + smoke-files + smoke-load + smoke-model + smoke-emu
                # + cmd/test all 30/30.  ~1 minute, all from one make.
```

## Targets

| Target            | What it does                                                       |
|-------------------|--------------------------------------------------------------------|
| `make`            | Build `build/kernel.img` (single arch: QEMU virt → AWS Graviton)   |
| `make run`        | Boot under default QEMU args (virt, gic v3, cortex-a72, headless)  |
| `make run-telnet` | Boot with telnetd reachable on `localhost:2323`                    |
| `make run-ftp`    | Boot, then open an `ftp` session to `/home`                        |
| `make test`       | Full regression: 7 smoke tests + `cmd/test` (18 cases)             |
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
| `docs/adr/`              | Architecture Decision Records: one file per hard-to-reverse choice |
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
