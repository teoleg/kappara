# kappara

[![Kernel](https://github.com/teoleg/kappara/actions/workflows/kernel.yml/badge.svg)](https://github.com/teoleg/kappara/actions/workflows/kernel.yml)
[![Linux QEMU](https://github.com/teoleg/kappara/actions/workflows/linux.yml/badge.svg)](https://github.com/teoleg/kappara/actions/workflows/linux.yml)
[![Mac](https://github.com/teoleg/kappara/actions/workflows/mac.yml/badge.svg)](https://github.com/teoleg/kappara/actions/workflows/mac.yml)
[![iPhone app](https://github.com/teoleg/kappara/actions/workflows/iphone.yml/badge.svg)](https://github.com/teoleg/kappara/actions/workflows/iphone.yml)
[![AMI deploy](https://github.com/teoleg/kappara/actions/workflows/deploy.yml/badge.svg)](https://github.com/teoleg/kappara/actions/workflows/deploy.yml)

**An operating system you can talk to.**

```
kappara:/# tellme why does kappara have two schedulers
kappara has two schedulers because it is designed to allow
comparison between different scheduling behaviors for
programs. [...] the command `load sched nap` shows the
difference in 5 seconds, indicating that with TS, one
thread gets more time than others, while with EEVDF, it
does not. [...]
(read for this: cmd/load.c; uts/os/proc/sched.c; man
dispadmin; and 2 more)
```

No cloud answered that.  There is a language model *inside* the system, and it had just read the
kernel's own source code.

**And it is here to teach.**  Most systems hide how they work.  This one shows off:

| | |
|---|---|
| **Ask it** | `tellme what happens when I press a key` |
| **Watch it** | the scheduler in slow motion: every thread, every queue, every interrupt |
| **Change it** | `push upper` puts a module into a running stream, and `hello` comes back as `HELLO` |
| **Break it** | `test segv` writes to address 0.  You get the registers, and your prompt back |
| **Read it** | all 67,000 lines are on the machine, in `/usr/src` |

It is a Unix-like system for 64-bit ARM, in C and assembly, and it runs on an iPhone.  The whole thing:
kernel, TCP/IP, file system, shell and the model.

| ![The scheduler](docs/pictures/scheduler.png) | ![The files](docs/pictures/files.png) | ![The streams](docs/pictures/streams.png) |
|---|---|---|
| The scheduler, step by step | One `read()` on its way to the disk | The open streams, now |

## Start it

On Linux (and [on a Mac](docs/BUILDING.md)):

```
sudo apt-get install gcc-aarch64-linux-gnu qemu-system-aarch64
make        # builds the kernel
make run    # starts it in QEMU, in this terminal
```

Three seconds later you are at `kappara:/#`.  Type `help`, or `man kappara`.  `halt` switches it off.

To talk to it you need the model too, 3 GB: `make fetch-model`, and then `make run-big`.  QEMU thinks
slowly.  In the [iPhone app](docs/APP.md) the same model writes faster than you can read.

## Play with it

Open a device that sends back what it gets.  Then put a module into the stream *while it is open*:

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

Neither end noticed.  The terminals, the pipes and the whole network are built from the same parts.

Guess first, then type:

| Type | What happens, and why | Then read |
|---|---|---|
| `load sched nap` | One thread naps now and then, and gets nearly twice as much of the processor as the busy ones.  Now `dispadmin -d EEVDF`, and again | `man scheduler` |
| `test segv` | What a crash looks like from the inside | `man crash` |
| `load cpu -t 60`, Ctrl-Z, `bg`, `fg` | Who stops a program, and who wakes it | `man jobs` |
| `load streams pipe` | A fast writer does not fill the memory | `man streams` |
| `load net open &`, `cat /proc/tcp` | A connection, from the first packet to the last | `man tcp` |
| `load fs write`, `cat /proc/mounts` | The way of a file to a disk | `man filesystem` |
| `load proc fork` | One program becomes two | `man processes` |
| `mknod /dev/mine c 2 0`, `ll /dev` | A device is a name and two numbers | `man mknod` |

Then write [a program of your own](docs/DEVELOP.md), in C.

## How does it know?

The manual, the documents and the source code are cut into pieces, and Gemma 4, a small model from
Google, reads them all while kappara is built.  For each question the nearest pieces are put in front of
it, and it answers in its own words.  It can be wrong.  So the files that it read stand under every answer.

You can teach it too:

```
kappara:/# teach what do zebras like = Zebras like jazz.
kappara:/# tellme which music do zebras enjoy
Zebras like jazz. [...]
```

The model is no app on top.  The kernel hands it to programs as a device, the way Unix hands out a
disk or a terminal ([more](docs/TELLME.md)).

## What is inside

**Linux was not its model.  The whole history of Unix is.**  kappara takes from each system what it
did best, and where they differ, System V's way comes first:

| From | |
|---|---|
| Research Unix | files as bytes, `fork` and `exec`, pipes, device files, the buffer cache, STREAMS, `/proc` |
| BSD | signals that one can rely on, and job control |
| SunOS | vnodes: one layer above every kind of file system |
| System V, Release 3 and 4 | terminals and network as streams, clone devices, scheduling classes, shared libraries |
| Solaris | the slab allocator, and a network that a program sets up |
| Linux | ftrace, which shows what the kernel does while it runs.  The one exception, and Solaris had that first, in DTrace |

All of it is written from scratch: the kernel, TCP/IP, the file system, the C library, the dynamic
linker, the shell, the programs, the emulator of the iPhone app, and the code that computes the model.
Only `<math.h>` and the model itself come from others.
[Where the ideas come from](docs/ARCHITECTURE.md#where-the-ideas-come-from) has the years and the
details.

## Where it runs

| | |
|---|---|
| **iPhone and iPad** | an app, with a dashboard that draws the running kernel ([`APP.md`](docs/APP.md)) |
| **Any iPhone or iPad** | in the free app UTM SE, with [one link](docs/PHONE.md) that you may pass on.  Without the model |
| **QEMU**, on Linux or a Mac | for development ([`BUILDING.md`](docs/BUILDING.md)) |
| **AWS Graviton** | as an image of its own.  It has run there, with a `/home` that survived restarts ([`AWS.md`](docs/AWS.md)) |

## Find your way

| Directory | |
|---|---|
| `uts/os/` | the kernel: `core`, `proc`, `io`, `fs`, `net`, `user` |
| `uts/aarch64/`, `uts/virt/` | what belongs to the processor, and to the machine |
| `lib/`, `user/`, `cmd/` | the C library and the dynamic linker, the shell, the programs |
| `man/` | the manual |
| `ios/` | the app, and its emulator |
| `tools/`, `models/` | building and testing, and where the model comes from |

Each file says in its first line what it is for.  This prints the whole map:
`grep -hm1 " -- " uts/*/*.c uts/os/*/*.c cmd/*.c`

| To learn about | read |
|---|---|
| how the kernel works | [`ARCHITECTURE.md`](docs/ARCHITECTURE.md), [`PROCFS.md`](docs/PROCFS.md), [`FTRACE.md`](docs/FTRACE.md), [`DLPI.md`](docs/DLPI.md), [`DYNAMIC.md`](docs/DYNAMIC.md) |
| why it is made this way | [`ADR.md`](docs/ADR.md): each decision, with what was turned down |
| the commands | [`SHELL.md`](docs/SHELL.md), the editors [`VI.md`](docs/VI.md) and [`KED.md`](docs/KED.md), [`FTPD.md`](docs/FTPD.md) |
| the language model | [`TELLME.md`](docs/TELLME.md), [`BENCHMARK.md`](docs/BENCHMARK.md) |
| building and testing | [`BUILDING.md`](docs/BUILDING.md), [`AWS.md`](docs/AWS.md) |
| your own programs | [`DEVELOP.md`](docs/DEVELOP.md), [`INDIE.md`](docs/INDIE.md) for those made for Linux |
| the app | [`APP.md`](docs/APP.md), [`PHONE.md`](docs/PHONE.md), [`APPSTORE.md`](docs/APPSTORE.md), [`PRIVACY.md`](docs/PRIVACY.md) |

## License

MIT.  You may use kappara, change it, publish it and sell it, as long as the copyright line and the
text of the licence stay with it.  [`LICENSE`](LICENSE) has the exact words.  [`NOTICE`](NOTICE) names
the parts that others made, which keep their own licences.

*No soup for you, only streams.*
