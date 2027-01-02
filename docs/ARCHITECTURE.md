# kappara architecture

A guide to the pieces and how they fit together.  Written in dependency
order, so each section assumes only the layers above it.

kappara is two things by now.  It is an operating system, and it is a place where a language
model runs as a part of that system: the kernel hands the model to programs as a device, and
`tellme` answers questions with it.  The last section,
[The language model in the system](#the-language-model-in-the-system), shows that part from the
command down to the processor: the stack, the two ways in which the model is computed, what each
depends on, and the code.

## Big picture

```
                +-----------------------------------------+
                |  user/init.c (ksh)                      |   EL0
                |  sys_open/read/write/spawn/kill/... ----|---svc #0--+
                +-----------------------------------------+           |
                                                                      v
                +-----------------------------------------+
                |  vectors.S  trap_dispatch  syscall.c    |   EL1 entry
                +-----------------------------------------+
                                  |
       +--------------------------+-------------------------+
       |                                                    |
   +-------+    +--------+    +-----------+    +---------+ |
   | sched |    | signal |    | streams + |    |  vfs +  | |
   | wait  |    | kill   |    |  STREAMS  |    |  inode  | |
   | yield |    | check  |    |  modules  |    |  vnode  | |
   +-------+    +--------+    +-----------+    +---------+ |
                                  |                  |     |
                                  v                  v     |
                            +-----------+     +---------+  |
                            | cdevsw[]  |     | kfs     |  |
                            +-----------+     +---------+  |
                                                 |        |
                                                 v        |
                                            +---------+   |
                                            |ramdisk  |   |
                                            +---------+   |
                                                          v
                +-----------------------------------------+
                |  pmm + kmem + mmu + timer + uart         |   the floor
                +-----------------------------------------+
```

## Where the ideas come from

**Linux was not the model for kappara.  The whole history of Unix is.**  Unix was built and
rebuilt for more than twenty years before Linux began, by Bell Labs, Berkeley, AT&T and Sun, and
each of them answered some question better than the others.  kappara takes from each the answer
that its author judges the best for a small system.

```
 when      system                      what kappara took from it
 --------  --------------------------  ---------------------------------------------------
 1971-79   Research Unix, to V7        files as bytes, inodes, fork and exec, pipes,
           (Bell Labs)                 the device switch and mknod, the buffer cache of
                                       the disk, process numbers that come round again
 1983      4.2BSD and after            reliable signals, the cache of file names, one
           (Berkeley)                  list of TCP's connections, searched by the four
                                       numbers of a segment
 1984-85   Research Unix, 8th Edition  STREAMS, and /proc: the state of the system as files
           (Bell Labs)
 1985      SunOS                       vnodes: one layer above every kind of file system
           (Sun)
 1987-89   System V Release 3 and 4    STREAMS for the network and the terminals, TPI and
           (AT&T, with Sun)            DLPI, clone devices, scheduling classes, ELF, one
                                       shared C library with a dynamic linker
 1988      POSIX                       sigaction
 1992-     Solaris 2                   the slab allocator, the network set up by a program
           (Sun)                       (dhcpagent)
 1990s     Digital UNIX                strsetup: the STREAMS drivers as a table, and their
           (DEC)                       device files made from a list
 the first Unix systems with           one CPU runs the kernel, the others run programs
 two processors
```

Where these Unix systems differ, SVR4's way comes first in kappara, and another one only when
SVR4's is more complicated and brings too little.

Linux is in the table below as one of the others to compare with.  kappara understands 13 of
Linux's system calls, so that a simple program made for Linux can be tried
([`INDIE.md`](INDIE.md)); FreeBSD and Solaris run Linux programs in the same way.  Running Linux
programs is a courtesy to programs that exist.  kappara's ideas do not come from Linux.  One part
follows Linux: ftrace, which shows the functions of the kernel while they run.  Solaris had that
first, in DTrace.

`man compare` tells where kappara's ideas come from in more words, for `tellme`.

| Part | kappara | From | Others |
|---|---|---|---|
| Network, terminals | STREAMS modules that pass messages; TPI and DLPI | SVR4 | Linux, BSD: sockets and direct calls.  Solaris 10 joined TCP and IP |
| Setting up the network | `dhcpagent` over the raw card, then plumbing | Solaris | Linux: a program too, with packet sockets |
| Devices | `cdevsw[major]`, clone devices; `mknod` and `strsetup` for the files in `/dev` (ADR-0018) | the first Unix for the switch and `mknod`; SVR4 for STREAMS drivers in it, clone devices and the arguments of the `mknod` call; Digital UNIX for `strsetup` | Linux: `file_operations` for each device, and `/dev` filled by the kernel (devtmpfs) and `udev` |
| Scheduler | 64 priorities, one queue for all CPUs, three classes.  Programs are in TS or in EEVDF, and all of them change over at once with `dispadmin` (ADR-0034), and `/etc/scheduler.conf` keeps the choice (ADR-0036) | SVR4 for the classes, TS and `priocntl`; Solaris for `dispadmin`; EEVDF is a rule of Stoica and Abdel-Wahab, 1995 | Solaris: a queue per CPU, and a class FSS that gives shares to groups of programs.  Linux: since 2023 a class of its own by the idea of EEVDF |
| Numbers of threads | count up to 29999 and begin again, one in use is skipped; what a thread ended with is kept until `wait` asks (ADR-0020) | Research Unix (`newproc`); the 30000 is of its Seventh Edition, and SVR4 kept it | SVR4: finds a number through a chain, kappara through one place.  Linux: counts up and begins again too |
| CPUs in the kernel | the first only (ADR-0006) | the first Unix systems with two CPUs | Linux, Solaris: all, with many locks |
| Files | inodes that live like vnodes, and a cache of names | SVR4, BSD | Linux: inodes and dentries |
| Disk | buffer cache, `bread`/`bwrite`, written at once | Unix, SVR4 | Linux, Solaris: page cache, written later |
| Small pieces of memory | slabs: a cache for each kind of thing that STREAMS and TCP need, and eight general sizes (ADR-0024) | SunOS 5.4; the caches of STREAMS as in Solaris | Linux: slab too |
| `fork`, memory | copies all; no swap | Unix before copy-on-write | nearly all: copy-on-write, swap |
| Memory from `mmap` | the kernel picks the addresses in one window of 128 MB; any part can be given back and is taken again (ADR-0021) | SunOS 4, planned in 4.2BSD; SVR4 took it over | they keep a list of segments for each program, for shared memory and mapped files |
| Signals | reliable, `sigaction` | BSD, POSIX | the same |
| A program waits for several files | `poll` is a system call, and `select` a function of the C library on top of it (ADR-0044) | System V Release 3 for `poll`; 4.2BSD for `select`; Solaris for one on top of the other | BSD, Linux: both are system calls, and they have a third one for thousands of files |
| The time of day | one clock, in UTC, which programs turn into local time; `adjtime` corrects it without a jump; `/etc/TIMEZONE` (ADR-0041) | the first Unix for the clock and `stime`; 4.3BSD for `adjtime`; System V for the time zone | BSD, Linux: the time zone is a file, made from the list of all zones of the world |
| `/proc` | text, each file a STREAMS device | Unix 8th Edition; text as in Plan 9 | SVR4, Solaris: binary data.  Linux: text too, in a file system with a directory per process |
| Programs | ELF, one shared C library, a dynamic linker ([`DEVELOP.md`](DEVELOP.md)) | SVR4 | Solaris, BSD, Linux: the same |
| Programs of another system | 13 system calls of Linux ([`INDIE.md`](INDIE.md)) | FreeBSD, Solaris | they run Linux programs so too |

## Boot

`uts/virt/boot.S` holds two entry points, because the same `kernel.img`
boots two ways:

- **`-kernel`** (QEMU, and UTM on a phone): QEMU jumps to `_start`.  The
  code steps down from EL3 or EL2 to EL1 if it was entered there (UTM
  enters at EL2), clears `.bss`, sets the stack and calls `kmain`.
- **UEFI** (AWS Graviton, or QEMU with AAVMF): the firmware calls
  `efi_pe_entry`.  `efi_main` saves the ACPI pointer and the memory map,
  leaves boot services and continues at `kmain`.  It skips the `.bss`
  clearing, which would wipe what it just saved.

`halt` switches the machine off with the PSCI firmware call
(`uts/virt/psci.c`): HVC when the kernel was entered at EL1, SMC when it was
entered at EL2.

Any core other than core 0 that comes this way parks in `.Lpark` at WFI (see
commit `aa8759f` for why not WFE).  Normally the firmware keeps the others
switched off until `kmain` asks for them; see [SMP](#smp).

`kmain` (in `uts/os/main.c`) runs a fixed init sequence:

1. `uart_init`, `trap_init` — PL011 ready for prints, `msr vbar_el1`.
2. `mmu_init` — build the identity-map tables, set TTBR0/TCR/MAIR, enable
   M+C+I in SCTLR.
3. `acpi_init`, `pcie_init` — read the ACPI tables and list PCIe devices.
   Both do nothing on `-kernel`, where there is no ACPI.
4. `tod_init` — the clock chip says what time it is.  `model_find(fdt_ram_end())`, then `pmm_init` — put the memory between `__kernel_end`
   and the end, or the model, on the page freelist.
5. `kmem_init` — set up the slab allocator's eight general caches.
6. `gic_dist_init` — before `user_init`, which remaps a 2 MB window that
   may hold the interrupt controller on Graviton.
7. `buf_init`, `vfs_init` — buffer cache, root dentry/inode.
8. `streams_head_init`, `proc_init` — set up the caches of STREAMS and
   register its modules, create `/dev` and `/proc/*`.
9. `user_init` — copy the shell (`user/init.c`) into its 2 MB EL0 region
   and map it.
10. `ramdisk_init`, `ramdisk_home_init` — zero the kfs backing stores.
    They must precede `exec_space_init`, which fills `/usr/bin`; the other
    order silently wipes it.
11. `nvme_init` — probe for a disk (needs PCIe, so UEFI only); then
    `virtio_blk_init`, the disk of the iPhone bundle, and `virtio_model_init`, a machine that
    computes the model, except on Graviton.
12. `exec_space_init` — create `/bin`, `/etc`, `/lib` and `/usr/share` from
    blobs in the kernel image, copy the cmd ELFs into a kfs on `/usr/bin`,
    and mount `/home` from the NVMe disk, the virtio disk, or `ramdisk1`.
    `/etc` gets its place on the same disk.
13. `process_init`, `sched_init` (make `main` tid 0), `timer_init(100)`.
14. Self-tests for the tty, buffer cache, multiplexor, UDP and TCP, with
    `ip_init` in between, and the threads `tcp_rtx` and `kmem_reap`.
15. `ena_init` or `virtio_net_init` — `eth0`; then `telnetd_init`.
16. Spawn `uart_rx` and one `user-init-N` kthread per `/dev/ttyN` (8 shells).  Each
    enters EL0 with x0 = N so its `_start` can open
    `/dev/ttyN` as fds 0/1/2.  `uart_rx_main` routes UART bytes only to the
    active tty, so the other shells sleep in `sys_read`: tty1..tty3
    until `Ctrl-X N` switches to them, tty4..tty7 until telnetd feeds them.  The
    shell on tty0 starts `dhcpagent` and `ftpd`, and `dhcpagent` starts `ntpd`.
17. `smp_start_cpus` switches on the other CPUs.  Then `kmain` becomes the idle loop of
    the first one, `sched_idle_loop`: take a thread if one is ready, otherwise sleep in
    WFI.

`kmain` still asks for a framebuffer and draws a splash if there is one;
on `virt` the framebuffer functions are stubs that say there is none.

## Memory

### Physical (pmm)

A freelist of 4 KB pages.  Each free page stores the next pointer in
its first 8 bytes.  Alloc pops the head, frees push.  O(1) both ways,
no metadata table.

Pages that were never used are not on the list.  `fresh[]` has the start and end of each
range, and alloc takes the next page from there when the list is empty.  So free memory is not
touched, and the host of a virtual machine does not have to provide it.

`pmm_init(start, end)` is told two boundaries:
- `start` = `__kernel_end` (linker symbol, page-aligned past BSS)
- `end` = where the RAM ends, or the language model starts

`fdt_ram_end()` (`uts/virt/fdt.c`) reads the end from the device tree, `PLAT_RAM_END` (256 MB
from `0x40000000`) if there is none.  The tree is where `x0` points at the start, or at
`0x40000000`, where QEMU puts it for an ELF kernel.  It does that only when there is a gap of 1 MB before
the kernel, which is why the kernel is linked at `0x40200000`.  `ram_bytes` keeps the size
for `/proc/meminfo`.

**The language model** (`uts/os/io/modeldev.c`, ADR-0005; there is only one) is loaded by QEMU
at `0x60000000`, as a second segment of the kernel file.  `model_find` knows it by a header with a magic number, the size
and a checksum of the header, and then everything from there on is kept from pmm.  Without
the header there is no model and pmm gets all memory below 2 GB.  A model can have 4 GB
(`MODEL_MAX`).  Gemma 4 E2B takes 2826 MB there, so that QEMU needs `-m 3584` for the kernel file
with the model: 512 MB for kappara and the rest for the model (`make run-big`).  Programs map it
from `/dev/weights`, which is there only with a model.  The whole picture, with both ways side by
side, is in "The language model in the system" at the end.

**Or the machine computes it** (`uts/virt/virtio_model.c`, ADR-0007).  In the iPhone app
the emulator has a virtio device with the number `0x4b41`.  `virtio_model_init` finds it and makes
`/dev/model`, a stream of two pieces as `/dev/tcp` is one: `strhead -> model -> virtio_model`
(ADR-0019).  A request is a message: `putmsg()` sends a `struct model_req` as its control part, and
`getmsg()` gives the `struct model_ans` (`include/kappara/io/model_req.h`).  "Read these 1 or 4
tokens", "what follows this one, and how likely is that one" and "which token is the n-th most
likely next" are all that `cmd/bigmodel.h` needs.  The module `model`, which the kernel pushes at the open, knows what a program may say: it
lets one request of a file through at a time, and answers what is no request itself.  The driver
`virtio_model` knows the machine: it copies the request to a place that the machine reads, and the
interrupt sends the answer up the stream.  The queue to the machine has 32 places, and one more
request waits on the driver's queue.  `/dev/model` is a clone node, so every program that opens it
has a stream and a text of its own.  The machine computes for one text at a time, and a request
for another text waits for its turn (ADR-0015).  The weights are at the same address, but not in
RAM; programs map them from `/dev/weights` for the list of tokens.  The second part of the file,
what each layer is told about each token, is not there at all: the emulator reads its rows from
storage (ADR-0014).  How a program finds out: `/dev/model` is in `/dev` only where a machine
computes, and the first request there is `MODEL_HELLO`.

**The monitor** (`uts/virt/virtio_console.c`).  The dashboard of the iPhone app shows what `/proc`
says.  Its question comes over a virtio console, a line with the name of a file, and the kernel
thread `monitor` opens `/proc/NAME` and sends back what it reads.  The last piece of an answer is one 0
byte, and no other piece is that.  `halt` instead of a name switches the machine off, `ts` and `eevdf` change
the scheduler, and a line that begins with `ftrace` is a command of ftrace: its answer is what was wrong with it.
`trace_pipe_raw` gives what ftrace has written down, as it lies in the buffer, because that can be 200,000 steps
in a second (ADR-0074).  Nothing outside `/proc` can be read.  The thread sleeps until the interrupt of a
question.  Without a virtio console there is no such thread.  The same device says how big the app's window is ("The size of the window").

The user windows need no holes in this range: their virtual addresses are
all below 1 GB, where `virt` has no RAM.  `pmm_add_range(start, end)` can
add further ranges.

Every page is zeroed when it is handed out, so the speed of `kmemset`
matters: `exec` allocates the 2 MB stack up front, and `tellme` maps
megabytes.  `kmemset` and `kmemcpy` (`uts/os/core/string.c`) work 8 bytes
at a time when everything is aligned, as pages always are.  The kernel may
not use wider registers, because it is built integer-only.

The freelist + counter are guarded by a single `pmm_lock`.  Without
it, two CPUs racing in `pmm_alloc` could pop the same head and hand
out the same 4 KB page as two different kernel stacks — exactly the
class of corruption that produced the "saved callee-saved registers
full of `/proc/ps` text" instruction-abort panic before the lock
landed.

### Slab (kmem)

A slab is one 4 KB page, divided into objects of one size.  A cache
(`struct kmem_cache`) has the slabs for one kind of object.  The things that
STREAMS and TCP need all the time come from caches of their own (ADR-0024):

| Cache | One object is | Taken in |
|---|---|---|
| `mblk` | a message block, its data block and room for 64 bytes, `struct mdbblock` (ADR-0039) | `allocb`, `dupb` |
| `databuf_128`, `databuf_264`, `databuf_576`, `databuf_1352`, `databuf_2024`, `databuf_2048` | the bytes of a longer message | `allocb` |
| `queue` | the two queues of a stream head, a module or a driver | `allocq` |
| `stream_head` | the head of a stream, `struct stdata` | `shalloc` |
| `tcp_tcb` | what TCP knows of a connection, `struct tcp_tcb` | `tcp_qopen` |

Everything else comes from eight general caches of 16, 32, 64, 128, 256,
512, 1024 and 2048 bytes: `kmalloc(n)` takes an object of the smallest one
that fits.  `kfree(p)` gives an object of any cache back.

The slab header lives at the start of the page; a 32-bit magic number in it lets
`kfree` validate the pointer.

A cache keeps its slabs in order: the full ones first, then those with
room, the wholly free ones last, and a pointer leads to the first with
room.  So no allocation looks at a full slab, and the slabs at the end stay
free when less is needed.  The thread `kmem_reap` looks every 15 seconds and
gives pages back to `pmm`: from each cache as many slabs as were wholly free
all the time since it looked last.  What a burst of traffic took comes back
after 15 to 30 seconds, and a cache in use keeps what it needs.

The slab allocator is from SunOS 5.4 (1994), with this order of the slabs.
There `kmem_reap` runs when memory gets low, here by the clock.

Unlike pages, slab objects are **not zeroed** on alloc.  Callers that need clean
memory (struct kthread, sometimes new_inode) explicitly `kmemset`.
This is the bug from earlier in the project's history — see commit
`983e1c2` for why we now zero struct kthread.

A single coarse `kmem_lock` guards every cache's lists and counts and the
`grow_cache` slab-page install path.  Lock order is **kmem → pmm**:
`grow_cache` calls `pmm_alloc` while still holding `kmem_lock`; no
path acquires them in the reverse order, so deadlock is impossible.

### MMU

Single TTBR0 covering 0..2 GiB by default, as an identity map of 2 MB
blocks: L1[0] through one L2 table covers 0..1 GiB, and L1[1] through a
second one covers 0x40000000..0x80000000, where `virt` has its RAM.  RAM is
Normal cacheable inner-shareable; the peripheral window
(`PLAT_PERIPH_BASE`..`PLAT_PERIPH_END`, 0x08000000..0x40000000) is
Device-nGnRE.

`mmu_map_user_2mb(va, pa)` overrides one L2 block with user-accessible
attributes (AP[2:1] = 01).  That's the shells' 2 MB at VA
0x10000000.  Everything started with `exec` has page tables of its own; see
"Processes" below.

`mmu_map_device_1gb(va)` installs a 1 GB Device-nGnRE L1 block for
high-mem MMIO outside the default 0..2 GB window -- e.g. QEMU virt's
highmem PCIe ECAM at 0x4010000000, or any AWS Graviton MCFG entry
above 2 GB.  AWS.md stage D's `pcie_init` uses it before the first
ECAM read.  TCR_EL1.IPS is 44-bit (16 TB PA) so addresses that high
don't trip an Address Size Fault at the L1 walk.

### User address space layout

```
VA              Size    Purpose
0x10000000      2 MB    init binary (user_storage BSS + mmu_map_user_2mb),
                        shared by all shells and the threads they spawn.  Only
                        the boot table has it, not those of programs (ADR-0008)
                        Stack top = 0x10200000, 64 KB per thread
0x20000000     16 MB    exec code + data   (EXEC_VA)
0x21000000      2 MB    exec stack         (EXEC_STACK_VA)
                        Stack top = 0x21200000, 64 KB per thread once there
                        is more than one, at 32 places (ADR-0021)
0x21200000      4 MB    exec heap          (EXEC_HEAP_VA)
                        Grows up, controlled by SYS_brk
0x22000000    128 MB    anonymous mmap     (ANON_VA, INDIE.md stage 3)
                        One bit per page says which are taken (ADR-0021)
0x2000000000  up to 4 GB  /dev/weights, read-only  (MODEL_VA, ADR-0005)
                        `tellme` keeps its model here
0x30000000      1 MB    ld-kappara.so      (LD_VA, ET_EXEC loader,
                        DYNAMIC.md stage 5 -- only mapped for ET_DYN apps)
0x38000000      2 MB    libc.so            (LIBC_VA, ET_DYN shared C library,
                        DYNAMIC.md stage 6 -- only mapped for ET_DYN apps)
0x39000000      2 MB    dlopen             (DLOPEN_VA, DYNAMIC.md stage 7 --
                        four slots of 512 KB per process)
```

A program's L2 table starts as a copy of the kernel's, but with these windows empty
(`vmap_dup_kernel_l2`).  Where the program has no memory the kernel therefore faults as well,
instead of finding the identity mapping of a device.

All of it except `/dev/weights` is below 1 GB, in one L2 table.  The model gets L2 tables
of its own (`mmu_vmap_map_ro_2mb`).

### ELF loader (sys_execve)

`sys_execve_impl` in `uts/os/user/user.c`:

1. Opens the VFS path via `read_file_kernel` (bypasses the fd table so
   the 256 KB static `elf_read_buf`, the limit for a program's file, can be
   filled with `kread`, which reads into the kernel's memory).
2. Validates the ELF64 header: magic, ELF64 class, LE, `EM_AARCH64`,
   `ET_EXEC` or `ET_DYN` (PIE).
3. Picks `load_base`: `EXEC_VA` for ET_DYN (cmd/* are static PIE since
   docs/DYNAMIC.md stages 3+4), `0` for ET_EXEC (only `/bin/hello`).
4. Copies each PT_LOAD segment from `elf_read_buf` into pages allocated
   at `p_vaddr + load_base` via `vmap_alloc_pages` + `vmap_copyin`.
   Segments whose relocated VA falls outside `[EXEC_VA, EXEC_VA+EXEC_SIZE)`
   are rejected.
5. For ET_DYN: copies `ld-kappara.so` to `LD_VA = 0x30000000` and
   `libc.so` to `LIBC_VA = 0x38000000` in the same vm_map.  ld.so is itself
   `ET_EXEC` (deliberately not PIE -- it's the bootstrap).  The kernel
   applies no relocations; ld.so does that in user space
   (docs/DYNAMIC.md stage 8).
6. Allocates the whole 2 MB stack.
7. `dsb ish; ic ialluis; dsb ish; isb` — D→I cache coherence.
8. Builds the exec stack with POSIX shape: argv strings packed from
   `EXEC_STACK_TOP` downward, then:
   ```
   [auxv AT_NULL    ]   16 bytes
   [auxv AT_HWCAP2=26]  16 bytes (CPU features user code may use: SVE2, SVE I8MM)
   [auxv AT_HWCAP=16]   16 bytes (the other features)
   [auxv AT_ENTRY=9 ]   16 bytes (a_val = app's e_entry + load_base)
   [auxv LIBC_BASE  ]   16 bytes (0x101, AT_KAPPARA_LIBC_BASE)
   [auxv APP_BASE   ]   16 bytes (0x100, AT_KAPPARA_APP_BASE)
   [envp[0] = NULL  ]    8 bytes (there is no environment yet)
   [argv[argc] = NUL]    8 bytes
   [argv[argc-1]    ]
   ...
   [argv[0]         ]
   [argc            ]   <-- SP, 16-byte aligned
   ```
   That is `120 + 8*argc` bytes from SP up to the strings; pad 8 when argc
   is even to keep SP 16-byte aligned (AArch64 ABI at call boundaries).
   At most 32 arguments.
9. Spawns a kthread named after the program with `kthread_inherit_fds` (so
   fd 0/1/2 are the shell's tty) and calls `aarch64_enter_userspace(entry, sp, 0)`,
   where `entry` is ld.so's `_start` (`LD_VA`) for ET_DYN and the app's
   `e_entry` for ET_EXEC.  ld.so reads `auxv[AT_ENTRY]` and tail-calls
   the application; the app's `crt0.S` sees the same `argc`/`argv`
   layout it always did.

`crt0.S` calls `main(argc, argv, envp)`.  A program finds the auxv behind
`envp` with `getauxval_from(envp, type)` from `<sys/auxv.h>`; that is how
`tellme` learns whether the CPU has SDOT.  EL0 cannot read the CPU's ID
registers itself.

Where the programs come from:

| Path | Backing | Contents |
|------|---------|----------|
| `/usr/bin` | kfs on `ramdisk0`, filled at boot from `uts/aarch64/usrblobs.S` | the `cmd/*` programs |
| `/bin` | blobs in the kernel image | `hello`, `modeld`, `load`, `mknod`, `strsetup`, `dispadmin`, `vi`, `ked`, and `tellme`, `teach` and `man` (one program with three names) |
| `/usr/share/man` | blobs | `manual`: the manual pages, the documents and the source code, packed.  `index`: the model's index of their pieces, 4 MB (`docs/TELLME.md`) |
| `/usr/src` | blobs | the source code and the documents that this kernel was made from, each file in its place (`docs/BUILDING.md`, "The source in the image") |
| `/lib` | blobs | shared libraries |
| `/etc` | the directory `etc` of the disk of `/home`, and three blobs | settings: `scheduler.conf`, `TIMEZONE`, `ntp.conf`; the blobs are `motd`, `readme` and `strsetup.conf` |

A blob is a read-only file served straight from the kernel image through
`blob_fops`, without a copy, so it takes no room in the ramdisk of `/usr/bin`.  The exec loader doesn't care which kind it
is reading: `read_file_kernel` goes through `f_ops->read`, which ends in
`blob_read` or in kfs's `regfile_read`.

Each shell opens its `/dev/ttyN` three times at startup to fill fds 0
(stdin), 1 (stdout), and 2 (stderr).  Exec'd programs inherit these so
`sys_write(1, ...)` works without the exec'd binary needing to open
anything itself.

Exec-space programs can call `sys_spawn` to create sub-threads.
`sys_spawn_impl` detects the entry-point range and chooses the correct
stack pool:

- Entry in `[0x10000000, 0x10200000)` → a place in the 2 MB of the shells,
  noted in `init_vm_map.stack_used`.  The eight shells have the first eight
  places for ever, so their workers have 24.
- Entry in `[0x20000000, 0x21000000)` → a place in the process's own 2 MB
  exec stack, noted in its `vm_map.stack_used`.  Place 1 gets SP =
  `0x211F0000`, place 2 `0x211E0000`, etc.

There are 32 places of 64 KB, and a bit for each says whether it is taken.
Place 0 is the first thread's.  `sys_spawn_impl` takes the lowest free place
and notes it in the thread (`t_ustack`); `sys_exit_impl`, through which every
end of a user thread goes, gives it back.  So a program has 31 threads beside
its first at one time, and any number one after the other (ADR-0021); with all
places taken `sys_spawn` answers -1.  The note belongs to the process: a new
program starts with all places free, and the child of a `fork` with the place
of the thread that forked, since it is that thread and no other.  Nothing
stands between two stacks: one that grows past its 64 KB writes into the next.

### lib/libc — freestanding C library

Source: `lib/libc/`.  Built as a shared library, `/lib/libc.so`, which
every `cmd/*` program uses (docs/DYNAMIC.md stage 6).  Uses `-ffreestanding -nostdlib`
so it has no host-OS dependencies.

| Module                  | What it provides                                             |
|-------------------------|--------------------------------------------------------------|
| `aarch64/crt0.S`        | `_start`: loads argc/argv/envp from exec stack, calls `main`, then `sys_exit`. |
| `aarch64/internal.h`    | `__syscall1/__syscall3`, syscall numbers, `ssize_t`.          |
| `src/string.c`          | `strlen`, `strcmp`, `strncmp`, `strcpy`, `strncpy`, `strcat`, `strncat`, `strchr`, `strrchr`, `strstr`, `strdup`, `strtok`, `memcpy`, `memset`, `memmove`, `memcmp`, `memchr`. |
| `src/printf.c`          | The formatting, `vprintf` and `vsnprintf`.  With whole numbers only: it takes a `double` as 64 bits out of the argument list. |
| `src/varargs.c`         | `printf`, `fprintf`, `sprintf`, `snprintf`.  Compiled twice, for programs without and with floating point; `<stdio.h>` chooses (ADR-0031). |
| `src/decimal.c`, `src/strtod.c` | All decimal digits of a `double`, exactly, for `printf` and `strtod`; `atof`. |
| `src/stdlib.c`          | `exit`, `_exit`, `atoi`, `atol`, `strtol`, `abs`, `labs`, `qsort` (insertion sort), `bsearch`, `getenv` (stub). |
| `../libm/`              | The functions of `<math.h>`: fdlibm, which Sun wrote in 1993, as FreeBSD has corrected it, and `tgamma` from 4.4BSD.  `one.c`, `float.c` and `c99.c` are kappara's own.  The only part with floating point, beside `strtod.c`. |
| `src/ctype.c`           | `isdigit`/`isalpha`/`isalnum`/`isspace`/`isupper`/`islower`/`isxdigit`/`isprint`/`iscntrl`/`ispunct` + `toupper`/`tolower`. |
| `src/errno.c`           | Global `int errno;`, one for all threads of a program (TLS deferred).  `read`, `write`, `pipe`, `fcntl`, `putmsg`, `getmsg`, `rename`, `waitpid`, `poll`, `select` and the calls of `<time.h>` set it from what the kernel answers; the other calls do not. |
| `src/time.c`            | `clock_gettime`, `clock_settime`, `adjtime`, and on top of them `time`, `stime`, `gettimeofday`. |
| `src/calendar.c`        | `gmtime`, `localtime`, `mktime`, `strftime`, `asctime`, `ctime`, `tzset` (see "The time of day"). |
| `src/malloc.c`          | `malloc`, `free`, `calloc`, `realloc` — free-list allocator backed by `SYS_brk`.  `heap_grow()` calls `brk(0)` + `brk(cur+n)` (rounded up to 4 KB) to extend the heap on demand. |
| `src/file.c`            | `FILE*` layer: `fopen/fclose/fread/fwrite/fgets/fputs/fputc/fgetc`, `vfprintf`, `puts/putchar/getchar`, `getline`, `perror`, `fflush` (no-op).  `stdin/stdout/stderr` backed by fd 0/1/2. |
| `src/dlfcn.c`           | `dlopen`, `dlsym`, `dlclose`, `dlerror`.                      |
| `src/signal.c`          | `sigaction`, `sigprocmask`, `sigsuspend`, `kill` wrappers.    |
| `src/resolv.c`          | `dns_lookup`, `host_to_ip`: DNS over `/dev/udp`.              |
| `src/io.c`              | `read`, `write`, `open`, `close`, `fcntl`, `pipe`, `rename`, `_exit` and the others that are one system call. |
| `src/poll.c`            | `poll`, and `select` on top of it (see "Waiting for several files"). |
| `src/proc.c`            | `proc_cat`: print a file of `/proc`, fitted to the window (`PROCFS.md`). |
| `aarch64/setjmp.S`      | `setjmp`/`longjmp` — saves x19-x30, SP and d8-d15 (see "FP/SIMD state"). |
| `include/`              | `<stdio.h>`, `<stdlib.h>`, `<string.h>`, `<ctype.h>`, `<errno.h>`, `<setjmp.h>`, `<time.h>`, `<unistd.h>`, `<fcntl.h>`, `<poll.h>`, `<signal.h>`, `<stropts.h>`,
`<netdb.h>`, `<dlfcn.h>`, `<termios.h>`, `<math.h>`, `<sys/types.h>`, `<sys/time.h>`, `<sys/select.h>`, `<sys/mman.h>`, `<sys/auxv.h>`;
`<stddef.h>` and `<stdarg.h>` come from the compiler. |

The malloc heap lives in a 4 MB user-VA window at
`EXEC_HEAP_VA = 0x21200000`.  `SYS_brk(addr)` moves the break inside it,
allocating and freeing pages as it goes; every program starts with an empty
heap.  Anything bigger uses `mmap` with `MAP_ANONYMOUS` (128 MB window).

`FILE*` wraps an `int fd` and delegates to the raw `read`/`write`
syscall wrappers in `io.c`.  It has no knowledge of STREAMS; the
STREAMS machinery is transparent at the syscall boundary.

### Processes

Each exec'd process owns its own vm_map (L0/L1/L2/L3 page
tables) with EXEC_VA/EXEC_STACK_VA/EXEC_HEAP_VA mapped 4 KB at a
time onto PMM-allocated pages.  User VA space except `/dev/weights` lives under 1 GB
(L1[0]); `mmu_vmap_create` inherits every boot L1 entry above
it (L1[1] = RAM, L1[2+] = the 1 GB device blocks
`mmu_map_device_1gb` wires for ACPI-discovered MMIO) plus every
high-mem L0[1+] entry.  Both copies matter: AWS Nitro places the
NVMe/ENA BARs at 0x80000000 (L1[2]) while local AAVMF places them
at 0x8000000000 (L0[1]) -- missing either one means kernel code on
a syscall path from an exec'd process data-aborts on the first
MMIO doorbell write (seen as an L1 translation fault in
`nvme_io_submit_and_wait` during the mmap test on Graviton).  There is no
fixed slot pool; the number of concurrent processes is bounded by PMM size and the
thread table, which has 256 places for the threads of one moment (every exec consumes 2 MB
of stack + the program + its own copy of `ld-kappara.so` and `libc.so` + L3/L2/L1/L0
tables).  `sys_execve` allocates code pages while copying PT_LOAD
bytes and the full 2 MB stack range upfront.  `sys_fork` walks the
parent's L3 tables and allocates a fresh PMM page for each
already-mapped user page, kmemcpying parent->child before installing
the mapping in the child's L3.  Same EL0 VAs, different physical
pages -- real Unix fork semantics.  `vm_map_put` -> `mmu_vmap_destroy`
walks the L3 tables and `pmm_free`'s every user page on the last
reference.

`sys_brk` lives in the kernel's per-process `vm_map.heap_brk`.
Growing the break allocates PMM pages and installs 4 KB mappings;
shrinking unmaps + frees them.  malloc and friends just call
`brk(0)` / `brk(addr)` as before; the libc layer is unchanged.

`sys_mmap` gives whole pages from the 128 MB window at `ANON_VA`.  Which of
them are taken is noted for each process in `vm_map.anon_map`: one bit for a
page, so one page of 4 KB for the window, taken from PMM at the first `mmap`.
`mmap` takes the lowest free stretch that is long enough (`anon_take`).
`munmap` unmaps and frees every page of its stretch and clears their bits
(`anon_give`), also for a part of what one `mmap` gave; its address has to
be the start of a page, as in System V.  `fork`
copies the note with the pages, and `vm_map_put` frees it.  A call that fails
gives back what it took, and one that asks for more pages than PMM has free
is refused before it takes the first (ADR-0021).  `mmap` and `munmap` in this
shape are from SunOS 4 (planned in 4.2BSD), and System V Release 4 took them
over.  There an address space is a list of segments, which shared memory and
really mapped files need.  kappara copies a file into the memory, so one
window with a bit for each page does the same.

The init window (USER_VA at 0x10000000) is still mapped once at
boot as a single shared 2 MB block (all eight shells share
`user_storage`).  fork is only available to exec'd processes; init
shells trying to fork get rejected.  A shell waits (`sys_wait`)
for a program, or for all programs of a pipeline, before it accepts the
next command.

## Scheduling

`struct kthread` lives in `include/kappara/proc/sched.h`.  Each has:

- `sp` — saved kernel SP (resumed by `context_switch`)
- `stack_base` — the kernel stack, `KSTACK_SIZE` (16 KB) from `kstack_alloc`
- `name`, `comm[32]` — display name for `/proc/ps` and `kprintf`.  `name` always points into the embedded `comm` field; `kthread_create` copies the caller's string in so the source can be a short-lived buffer (e.g. `sys_execve_impl`'s resolved program basename).
- `state` — READY / RUNNING / BLOCKED / DEAD.  `/proc/ps` calls a blocked thread SLEEP.  A stopped
  one is BLOCKED and has `t_stopsig`; there it is STOP
- `next` — link in whatever queue we're on (ready, wait queue, to_reap)
- `sig_pending`, `waiting_on` — signal bookkeeping
- `t_pri`, `t_cid` — dispatch priority and scheduling class
- `t_proc` — the process it belongs to, and so its page tables
- `t_session`, `t_pgrp` — session and process group
- `t_fp` — saved FP registers, if it ever used them; `t_sve` the same for SVE
- `fdt[KT_FD_MAX]` — per-thread fd table (POSIX fork-style inherit)

A kernel stack was one page until `modeld` came.  An interrupt runs on the stack
of the thread it interrupts, and one that brings a packet goes through IP and TCP and
sends the answer there: 4656 bytes at the deepest point measured.  What is below the
stack was overwritten, in that case a user's stack.  The lowest word now holds a mark, and
`switch_to_next` panics with "kernel stack overflow" when it has gone.  Four pages in a
row come from `pmm_alloc_run`, which takes them from memory never used before; a free
stack goes to a list for the next thread, not back to pmm.

The highest priority runs first, and within a priority the thread that came first; the
queues and the scheduling classes, which have exceptions from that, are described under
[SMP](#the-queue-and-the-classes).  `kthread_yield()`
puts the running thread back on its queue and `switch_to_next` picks the
next one, switching page tables too when the process differs.

**A thread in the kernel is not interrupted by another one.**  Who puts a more
urgent thread into the queue sets `cpu_runrun` (SVR4's `runrun`), and so does an
interrupt that finds another reason to switch.  When the interrupt is over,
`intr_end` switches at once if the thread was in user mode.  Otherwise
`sched_leave_kernel` does it before a program goes on.  So kernel code
is alone until it sleeps or yields, and only what an interrupt handler also
touches needs a lock.  The other side of it: a kernel thread must not loop
for long without `kthread_yield` or a sleep.

`context_switch` (in `uts/aarch64/switch.S`) saves callee-saved regs
plus DAIF, swaps SP, restores callee-saved + DAIF from the new
thread.  Per-thread DAIF is critical (commit `0929814`): without it, a
thread that slept with IRQs masked would resume into whoever's DAIF
state the waker happened to have.

### Wait queues (sleepq)

`kthread_sleep_on(wq)` marks BLOCKED, threads onto `wq->head`,
yields without re-queuing.  `kthread_wake_all(wq)` walks the queue,
marks each READY, pushes to ready queue.

Used by `read` and `getmsg` for blocking I/O, by signal delivery to
surgically unlink a sleeper from its queue, and by pipe close to wake
the peer's reader with EOF.

**A sleep with an end** (ADR-0044) is `kthread_sleep_sig_until(wq, flags, until)`, as
`cv_timedwait_sig(9F)`.  It says why it is over: somebody woke the queue (1), a signal came (0), or
the clock since the start says `until` (-1).  The threads whose sleep has an end stand in one more
list as well, the earliest first.  Every clock tick of the first CPU looks at the first of them, and
takes those whose time is over off their wait queues (`time_over`).  So a wait lasts at least as long
as was asked for, and up to one tick of 10 ms longer.  When nobody waits for a time, the tick makes
one comparison.  The kernel's own threads do not listen to signals.  `telnetd`, which gives a caller
ten seconds, puts the two halves around its sleep itself: `kthread_timeout` and `kthread_untimeout`.

**SMP discipline (Solaris sleepq, Phase 5).**  `struct wait_queue`
carries a `sq_lock` that the sleeper holds **across `context_switch`'s
save phase**.  Mechanism: `kthread_sleep_on` acquires `sq_lock`,
links itself, then passes `&sq_lock` to `switch_to_next` as
`extra_release`.  `switch_to_next` stashes the pointer in
`cpu_pending_release_lock`; the **incoming** thread releases
`sq_lock` after `context_switch` returns, before releasing
`cpu_thread_lock`.

A waker therefore cannot acquire `sq_lock` until the sleeper's `sp`
has been committed by the save phase.  Without this, a waker that
ran between `wq->head = t` and `context_switch`'s `str x2,[x0]`
could move `t` to the dispq and let another CPU take `t` with
its `sp` field still holding the previous value — the same
steal-mid-save race that Phase 2 closed for the yield path, just
reached via the wake side instead of `dispq_push`.

### Reaping

`kthread_exit` parks the dying thread on `to_reap`.  The next
`switch_to_next` runs the reap loop **after** the context_switch — so
we're on a different stack, safe to put the dying thread's stack on the list for the
next thread (`kstack_free`) and `kfree` its struct.

**SMP discipline (Phase 5b).**  `kthread_exit` acquires
`to_reap_lock` and **does not release it** before calling
`switch_to_next(0, &to_reap_lock)` — the lock is carried across the
switch the same way sleepers carry `sq_lock`, via
`cpu_pending_release_lock` released by the incoming thread.  This
prevents a `to_reap` drain on another CPU (only the first CPU drains the list, in
`switch_to_next`) from giving away the dying thread's stack **while save phase is still
writing to it**.
The freed page would otherwise be reallocated immediately by slab
or another stack alloc, corrupting either the freelist or the
register save area.

### FP/SIMD state

User programs may use floating point and NEON; the kernel may not (it is
built `-mgeneral-regs-only`).  So v0..v31 always hold the running
thread's user values, even in the middle of a syscall.  Policy and
reasoning: `docs/adr/0002-fp-state-allocated-on-first-use.md`.

- EL0 FP starts out trapping (`CPACR_EL1.FPEN = 01`).  A thread's first
  FP instruction raises exception class 0x07; `fpsimd_first_use`
  (`uts/aarch64/fpsimd.c`) allocates a zeroed 528-byte
  `struct fpsimd_state` as `kthread::t_fp`, turns access on, and the
  instruction is retried.
- `switch_to_next` calls `fpsimd_switch(prev, next)` right before
  `context_switch`: save prev's registers if it has a `t_fp`, load next's
  if it has one, and set FPEN to match next.  FPEN is open exactly when
  `curthread->t_fp` is non-NULL.
- fork copies the live registers, exec'd programs and new threads start
  with none, and the reaper frees `t_fp`.
- Code that puts *new* values in the registers or in `t_fp` (first use,
  sigreturn) runs with IRQs masked.  Code that only reads them out
  (fork, sendsig) does not need to: a preemption saves and reloads the
  same values.

**SVE** registers are up to 2048 bits wide, and v0..v31 are their low 128
bits.  They are a second step of the same kind
(`docs/adr/0004-sve-state-allocated-on-first-use.md`):

- SVE starts out trapping too (`CPACR_EL1.ZEN`, exception class 0x19).
  `sve_first_use` allocates a `struct sve_state` as `kthread::t_sve`: two
  pages for z0..z31, and p0..p15 and FFR.  The thread keeps its v0..v31.
- `fpsimd_switch` saves and loads it after the FP state, because loading
  v0..v31 zeroes the rest of z0..z31.
- `sve_save` always needs IRQs masked: it reads FFR through p0.
- Boot sets the widest vectors the CPU has (`ZCR_EL1`, and `ZCR_EL2` when
  entered at EL2).  `/proc/cpuload` shows the width.
- Programs find SVE in `AT_HWCAP`.  `tellme` and `modeld` use it, and `test sve` checks it.

### Signal interlock (phase 6)

Every `struct kthread` carries a per-thread `sigwait_wq`.
`sys_sigsuspend_impl` takes `sigwait_wq.sq_lock` around BOTH the
mask install AND the `(sig_pending & ~sig_mask)` check, then sleeps
via `kthread_sleep_on_locked(&t->sigwait_wq, flags)` -- same
extra-release pattern phase 5 introduced for sq_lock and phase 5b
for to_reap_lock.

`kthread_signal` takes the target's `sigwait_wq.sq_lock` around the
`sig_pending |= SIGBIT(sig)` OR, so the check-then-sleep window
inside sigsuspend is closed: either the signaler sets the bit
before sigsuspend's check (which then sees it and returns without
sleeping), or sigsuspend gets sq_lock first and the signaler spins
until sigsuspend has slept -- at which point the signaler surgically
removes the thread from sigwait_wq under the same lock it already
holds.  A target NOT in sigsuspend pays a single uncontended
acquire (the wq is per-thread, nobody else touches its sq_lock).

If the target is parked on some OTHER wait queue (stream_read,
sys_wait, ...), the signaler then takes THAT queue's sq_lock and
does the existing surgical-remove + dispq_push.  Lock order is
`sigwait_wq.sq_lock` outer, peer wq sq_lock inner -- consistent
because nothing else acquires those two together.

**CPU time.**  `switch_to_next` adds the time since the last switch on this CPU, in ticks of
`CNTPCT_EL0`, to the thread that leaves (`t_time`).  `kthread_cpu_ms()` gives it, with the
running turn, for `/proc/ps`.  How long a CPU has worked, in `/proc/cpuload`, is the time since it
was switched on without that of its idle thread.  The time of an interrupt is no thread's
([below](#from-an-interrupt-to-its-handler)).

### What the kernel counts

`/proc/cpuload`, `/proc/tcp` and `/proc/mounts` end with counts since the start;
[`PROCFS.md`](PROCFS.md) says what each line means.  The dashboard of the app reads them twice
and shows what happened in between.

| Count | Counted in | Kept in |
|---|---|---|
| switches to another thread | `switch_to_next` | `cpu_pswitch` of the CPU |
| system calls | `trap_sync` | `cpu_syscall` of the CPU |
| interrupts of each kind, and the time of their handlers | `intr_begin`, `intr_end` | `cpu_intr` and `cpu_intr_time` of the CPU |
| time in user mode | `sched_user_ends`, `sched_user_begins` | `cpu_user` of the CPU |
| TCP segments in, out and sent again | `tcp_input`, `tcp_ip_send`, `tcp_resend` | `tcp_seg_counts` |
| blocks read and written, for each disk | `strategy_and_wait` | `bio_counts` in `uts/os/io/buf.c` |

None of the counts has a lock.  A CPU counts its own in `struct cpu` with interrupts masked,
and `sched_get_counts` adds the CPUs up.  TCP and the buffer cache run on the first CPU only
(ADR-0006).  TCP is entered from interrupts as well, so it masks them while it counts.  The
disks are counted beside the buffer cache and not in `bdevsw`, whose shape other files depend
on.  Only real transfers count: a block that the cache still has makes none.

What a CPU worked and was not in user mode is the kernel's time.  `trap_dispatch` reads the clock
of the CPU (`cntpct_el0`) when a program leaves user mode and when it goes back, and so does
`enter_userspace`, the first way into a program.  The other way of counting, to look at each clock
interrupt what the CPU does, would not work here: a CPU that goes idle switches its clock off, and
with many short pieces of work it hardly ever comes.  A system call costs about 85 ns more for the
exact way, measured in the app's emulator on a PC.  A child of `fork` comes to user mode through
`fork_trampoline`, which does not say so: up to its first interrupt or system call it is counted as
in the kernel, and then that is put right.

The load average is how many threads ran or were ready to, averaged over the last 1, 5 and 15
minutes.  Every five seconds `sched_tick` on the first CPU calls `loadav`, which counts the
threads in the queue and the CPUs that are not on their idle thread.  It does so before the
tick wakes the kernel's threads that only look for work, or those would always be counted.
Each average then moves a part of the way to the count: `1 - exp(-5/60)` of it for the minute,
and less for the longer ones.  The kernel has no floating point, so the averages are whole
numbers with 16 bits behind the point.

The clock of Research Unix looked whether it had interrupted a process in user mode or in the
kernel (`u_utime`, `u_stime`), and that of System V does so for the CPU: `%usr` and `%sys` of
`sar -u`.  Solaris counts at each change, as kappara does, since version 10 (microstate
accounting).

BSD counts switches, system calls and interrupts for `vmstat` (`struct vmmeter`).  System V
counts switches and system calls for `sar` (`struct sysinfo`), and Solaris counts all three
for each CPU by itself (`cpu_sysinfo`), which is the shape here.  Interrupts by device are
`vmstat -i` of BSD, and with their time `intrstat` of Solaris.  The load average is BSD's,
which `uptime` and `w` show; 4.4BSD computes it with 11 bits behind the point.  TCP's counts
are those of BSD's `struct tcpstat`, which `netstat -s` prints.  Research Unix counted the
transfers of each disk for `iostat`, and System V shows them with `sar -d`.

## STREAMS

SVR4 vocabulary, intentionally.

### Message structure

```
      up to 64 bytes                 more
   +------------------+          +------------------+
   |  mblk_t          |          |  mblk_t          |
   |  b_next, b_cont  |          |  b_next, b_cont  |
   |  b_rptr, b_wptr  |          |  b_rptr, b_wptr  |
   |  b_datap ------+ |          |  b_datap ------+ |
   +----------------|-+          +----------------|-+
   |  dblk_t  <-----+ |          |  dblk_t  <-----+ |
   |  db_ref, db_type |          |  db_ref, db_type |     an object of a
   |  db_base, db_lim |          |  db_base, db_lim |     cache databuf_N
   |          |       |          |          |       |      +-----------+
   +----------|-------+          |          +------------->|  N bytes  |
   |  64 bytes <      |          +------------------+      +-----------+
   +------------------+          |  not used        |
                                 +------------------+
```

`allocb` takes the message block, its data block and room for 64 bytes in one
piece, a `struct mdbblock`, as System V does (ADR-0039).  More bytes lie apart.
`b_rptr` is the first byte to read and `b_wptr` the next to write.  `b_cont`
chains continuation pieces of the **same message**.  `b_next` chains messages in
a queue's deferred list.  `dupb` makes a new mblk that shares the dblk (db_ref
counts the sharing).  `freeb` frees one mblk, and the last one gives the data
block and the bytes back, whichever of them that is; `freemsg` frees a whole
chain.

### Queues

Each module/driver direction is a `queue_t`.  Modules expose a
`qinit` per direction with `qi_putp` (called when a message arrives)
and an optional `qi_srvp` (service procedure, called from
`streams_run`).

`putq(q, mp)` enqueues onto a queue's deferred list.  `getq(q)` pops.
`putnext(q, mp)` is `q->q_next->q_qinfo->qi_putp(q->q_next, mp)`.

A module that wants to be called later puts the message on its own queue
and calls `qenable(q)`.  That puts the queue on the first CPU's list of
service procedures, and `streams_run` works the list off before any program
goes on, as System V has it: in `sched_leave_kernel`, which is on every way
to user mode, and before the CPU rests (ADR-0044).  For the time that a
thread of the kernel runs, the clock tick does it too, 100 times a second.

**Who finds a queue full is called when there is room** (ADR-0044).  A
queue is full (`QFULL`) from its high-water mark on, until `getq` has
brought it down to the low-water mark.  A writer asks `canputnext(q)`.
It looks at the next queue that has a service procedure, because one
without keeps nothing, or at the last queue of the stream.  When that one
is full, it marks it with `QWANTW`.  `getq` sees the mark and calls
`backenable`, which puts the nearest queue behind it that has a service
procedure on the list.  That is a module, which sends on what it kept, or
the stream head, which wakes the writers that sleep on `sd_writewait`.  A
service procedure that finds no room puts its message back (`putbq`) and
returns, as in `srv(9E)`; the module `delay` shows it.  `putq`, `getq` and
`putbq` take no lock, so a module that keeps messages calls them between
`splstr` and `splx`: a packet or the clock tick may use the queue too.

The two queues of a head, a module or a driver are a pair, and a pair is
one object of the slab cache `queue`: the read queue first and the write
queue behind it, as in System V.  `WR(q)`, `RD(q)` and `OTHERQ(q)` find the
other queue by its place, so no pointer joins the two.  `QREADR` in
`q_flag` marks the read queue; `RD` and `WR` take either queue of a pair,
as in Solaris.  `allocq` takes a pair from the cache and `freeq` gives it
back (`uts/os/io/streams.c`).

`SAMESTR(q)` says whether the queue after `q` still belongs to the same
stream: it does not at the end of a stream, and not where the write side
of a pipe goes over into the read side of its other end.

### A module or driver goes on a stream and off (qattach, qdetach)

System V puts a module or driver on a stream with one function,
`qattach`, and takes it off with one other, `qdetach`.  kappara has the
two in `uts/os/io/stream_head.c`, and the open, `I_PUSH`, `I_POP` and the
close all go through them.  Nothing else makes or frees a queue
(ADR-0023).

`qattach(qp, st, drv)` gets a pair (`allocq`), links it in right below
the stream head, whose read queue is `qp`, and calls the open routine,
`qi_qopen` of the read side.  When the routine answers below zero, or
memory is missing, the pair is taken off again without a call of the
close routine, and the caller hears -1.  So `I_PUSH` answers -1 when a
module says no, and the stream is as it was.  When a push that the
kernel makes itself at an open fails (`ldterm` on a terminal, `icmp`,
`udp`, `tcp`), the open fails.

`qdetach(rq, clmode)` takes a pair off, in this order:

1. the close routine, `qi_qclose` of the read side, when the open
   happened (`clmode` 1);
2. both queues leave the list of service procedures
   (`remove_runlist`);
3. the messages that still wait on them are freed, and who waited for
   room in them is called (`backenable`);
4. the two neighbours are pointed at each other (`backq` finds them),
   and the pair is freed.

From the first line on the pair has `QWCLOSE` in `q_flag`, the flag
Solaris has for it: `qenable` does not put such a queue on the list, and
`streams_run` does not call its service procedure.  A clock tick can come
while the close routine runs, and what the service procedure works with
may be gone by then.  Steps 2 to 4 run with interrupts off, which is
what System V does at `splstr`.

Before, four places did this by hand, and each left something out.  A
queue that was closed or popped while it waited for its service
procedure stayed on the list, and the next tick called a function
through freed memory.  `I_POP` called no close routine.  `I_PUSH` did not
look at the module's answer.  And the other end of a pipe went on
pointing at the queues of an end that was closed.

`stream_destroy` takes a whole stream apart, as System V's `strclose`
does: as long as something of the stream lies below the head
(`SAMESTR`), the top of it goes, the driver last; then the head's own
pair, with `clmode` 0, and the stream itself.

Not done, and System V does it: its close waits up to 15 seconds for
each module and driver whose write queue still holds messages.  kappara
frees them at once.

### Stream head

The top of every open stream.  `sh_rq_putp` queues incoming messages
for `sys_read`; `sh_wq_putp` forwards downstream.  M_HANGUP from below
sets `SD_EOF` on the stdata.

### cdevsw

`cdevsw[major]` is the SVR4 character-device switch.  Each driver
registers via `cdev_register(major, name, streamtab*, flags)`.  Inodes carry
a `dev_t` (encoded `(major<<24)|minor`); `vfs_lookup` + open uses
MAJOR(rdev) to find the streamtab and build a stream around it.  No
Linux-style "f_ops on every inode" — drivers live in cdevsw, not on
the inode.

`flags` is what the driver says about itself: `CDEV_CLONE` when it takes
clone opens, and `CDEV_OPEN_EXCL` when every open of its node gets a
stream of its own (see "Clone devices" below).

**Mapping a device.**  A driver can have SVR4's `d_mmap(dev, offset)`, set with `cdev_set_mmap`,
which returns the physical address behind an offset or -1.  `mmap` on such a device maps that
memory itself: nothing is copied, `fork` shares it, and `exit` frees only the page tables.  So
far only `/dev/weights` has it, the weights of the language model (ADR-0019).  For a clone node
`mmap` finds the driver in the node's minor, as `open` does.  The mapping is read-only in the page
tables, in 2 MB blocks, at `MODEL_VA`,
and `mmap` refuses `PROT_WRITE` and lengths past the end.  System calls that check
pointers (`user_ptr_ok`) refuse pointers into it: a program copies what it wants to
`write`.

### Clone devices (clone(7))

`/dev/tcp`, `/dev/udp`, `/dev/icmp`, `/dev/loop`, `/dev/klog`,
`/dev/ksyms`, `/dev/model` and every `/proc` snapshot are **clone nodes**: their
major is `CDEV_MAJ_CLONE` and their minor names the target driver.
Opening one allocates a fresh minor on the target (framework-side
bitmap in `cdev_entry` -- SVR4 lets the driver's qopen pick, our
documented divergence keeps `qi_qopen` one-arg) and builds a fresh
stream, so every open is an independent instance: concurrent
`cat /proc/ps` readers each get their own one-shot snapshot,
every TCP client its own TPI instance, every program at
`/dev/model` its own text (ADR-0015).  The minor returns to the
bitmap on last close.

Non-clone devices get the SVR4 default: opens of the same
(major, minor) **share one stream**, refcounted -- init's three
opens of `/dev/ttyN` are one stream with `refs=3` (this
generalized the old tty-only special case out of existence).
`CDEV_OPEN_EXCL` opts a driver out: `/dev/eth0`'s node names the
device, so per-open fresh streams stand in for `DL_ATTACH`.

`/proc/streams` shows the resolved `dev=major,minor` per stream.

**A device file can have any numbers** (ADR-0018), because `mknod` makes it
without a look at them, as Unix does.  So `stream_open` checks them, and
the open fails in three cases:

- No driver has the major: `cdev_lookup` finds nothing.
- The node is a clone node and the driver did not register with
  `CDEV_CLONE`.  loop, klog, ksyms, icmp, udp, tcp, model and the `/proc`
  drivers have it.  null, console, fbcon, tty and dl do not: a clone open
  takes a fresh minor from the bitmap, beginning with 0, and for tty that
  is the first terminal, which the new stream would take away from the
  console.  SVR4 passes `CLONEOPEN` to the driver's open routine, which
  may refuse; kappara's `qi_qopen` has one argument, so the driver says it
  once, at registration.
- The driver's `qi_qopen` returns below zero: tty for a terminal past the
  eighth, dl for an interface that is not there.  `qattach` then takes
  the driver's pair off again, and `stream_build` frees the stream it
  began and returns NULL.  Before, it went on with
  `q_ptr` still pointing at the stream head's data, which the driver later
  took for its own: a write and a close stopped the kernel.

The driver's `qi_qclose` is not called for an open that it refused.

### Multiplexors (I_LINK / I_UNLINK)

A STREAMS multiplexor is a driver that talks to **multiple lower
streams** as a single logical entity.  IP is the canonical example:
one IP driver, many netifs (lo0, slip0, eth0) joined under it, and
many upper protocols (UDP, ICMP, TCP) joined above it.

`ioctl(upper_fd, I_LINK, lower_fd)` joins the lower stream beneath
the upper stream's driver.  Mechanically:

1. Stream head allocates a muxid (1..MUX_MAX).  `upper` and `lower` go into `muxtab[]`
   once the driver has said yes.
2. Builds an M_IOCTL{`I_LINK`} carrying a `struct linkblk { l_qtop,
   l_qbot, l_index }` -- `l_qbot` is the lower stream's head write
   queue, used by the mux driver later for "putnext into the lower
   stream's top".
3. `putnext`'s the M_IOCTL down the upper stream's write side.  The
   mux driver's `wput` recognises I_LINK, stores `l_qbot` and the
   muxid in its per-instance state, flips db_type to M_IOCACK and
   `putnext`s back up.
4. On ack, the stream head **rewires the lower stream's read-side
   chain**: the queue whose `q_next` was the lower head's `sd_rq`
   now points at the **upper driver's** `drv_rq`.  After this,
   data going up from the lower driver (via `putnext`) lands in the
   upper driver's `rput`, which can demux on protocol byte (IP) or
   whatever it tracks.

`I_UNLINK` is symmetric: M_IOCTL{I_UNLINK} to the upper driver, on
ack the saved `q_next` is restored.

The in-kernel API (`stream_ilink` / `stream_iunlink`, taking stdata
pointers directly) is what built-in mux drivers use; the ioctl path
just resolves fds and calls through.  `mux_selftest` (runs at boot)
exercises the full round trip with a tiny `mux_demo` driver as upper
and the existing `loop` driver as lower.

This is what lets us build the network stack as **real STREAMS
modules** -- IP is a multiplexor with lo0/slip0/eth0 linked under,
UDP/ICMP/TCP linked over -- rather than a direct-call protocol stack
sandwiched between STREAMS endpoints.

### Pipes

`sys_pipe` takes two stream heads (`shalloc`, as an open does) and
cross-wires `a->sd_wq->q_next = b->sd_rq` (and vice versa).  Each end has
`sd_peer` pointing at the other.  Closing one end signals
`SD_EOF` on the peer and wakes its readers and its writers.

**A full pipe makes its writer wait** (ADR-0037).  What is written stands
in the read queue of the other end, and that is full with 16 KB.  The next
`write` or `putmsg` then sleeps until a reader has left 8 KB or less in it.
A long `write` goes in pieces of 4096 bytes (`PIPE_BUF`), and each piece
needs room.  A piece never has bytes of another writer in it.

The program decides whether its calls wait.  `O_NONBLOCK` stands in the open
file: `open` sets it, or the system call `fcntl` (50).  `read`, `write`,
`getmsg` and `putmsg` then answer `EAGAIN` where they would wait, on every
stream.  A signal ends the wait with `EINTR`.  When nobody can read the pipe
any more, a writer gets `EPIPE` and the signal `SIGPIPE`.  All this is System
V's: `write(2)`, `read(2)`, `fcntl(2)`, and `getq(9F)` for the waking.
`fcntl` has four of its commands: `F_GETFL`, `F_SETFL`, `F_GETFD` and
`F_SETFD`.

In kappara `execve` gives the new program all open files of its starter.  So
the shell marks both ends of the pipe in `a | b` with `FD_CLOEXEC`: with a
copy of the reader's end of its own, `a` would wait for ever after `b` has
ended.

The end that is closed takes its own pair off with `qdetach`, and that
is where the other end stops pointing at it.  Before ADR-0023 the other end
went on pointing at the freed queues, and a write into it stopped the kernel.
A module that was pushed on one end goes with that end, and the other end
cannot pop it.

### Waiting for several files (poll)

`poll` (system call 53, ADR-0044) asks each file what is true now, and sleeps when none has anything.
The file operations have an entry for that, `poll`, with the arguments of System V's `chpoll(9E)`:

1. The file says which of the events are true.  When none is, it hands out its `struct pollhead`,
   and the thread is put on that list in the same moment.
2. When all files have been asked and none has anything, the thread sleeps, with an end if the
   program wants one.
3. Whoever brings something calls `pollwakeup(9F)` for the list.  Then the thread leaves all lists and
   asks again.

`pollwakeup` also leaves a mark, and with the mark the thread does not sleep.  So nothing is missed that
comes between the asking and the sleep, for example a packet.  The stream head calls it where data
comes, at a hangup, when the other end of a pipe is closed, and in `sh_wq_srvp`, when there may be
room to write.  A file without the entry is always ready: files on a disk, the disks, and the files
that lie in the kernel.

What the call has to remember stands on the thread's own kernel stack, 16 files at most, so memory
cannot be missing.  A file cannot go away meanwhile, because every thread has a table of open files of
its own.  The code is `uts/os/io/poll.c`; `select` is in the C library, on top of `poll`.

### Stream-read interlock (phase 7)

`read` and `getmsg` wait in one function, `wait_for_message`.  A
signal ends the wait, and then they say `EINTR`.  The function
takes `sd_readwait.sq_lock` across the whole
`(getq + SD_EOF check + sleep_on)` window and hands the lock to
`kthread_sleep_on_locked`.  `sh_rq_putp` and the pipe-close path
take the same lock around `putq(sd_rq, mp)` and the
`sd_flags |= SD_EOF` mutation.  Same-shape fix as phases 5c
(`sys_wait`) and 6 (`sigsuspend`): a writer that arrives "just
before" the reader sleeps either grabs sq_lock first (in which
case the reader's later `getq` sees the data and never sleeps),
or spins until the reader is fully on the wq (in which case
`kthread_wake_all` after the writer's release surgically wakes it).

`sq_lock` also doubles as the queue mutation lock for `sd_rq` --
nothing else serialised concurrent `putq` / `getq` / `putbq`
calls.  It is released before the bytes are copied to the user
(no spinlock across uaccess) and taken again briefly around
the leftover `putbq` on partial reads.

## VFS

In-memory dentry/inode tree.  Each `dentry` has name + parent +
sibling + child + inode; each `inode` has type + fops + i_private +
i_rdev + i_count (= vnode v_count).

The dentry layer is more BSD-flavored than the SVR4 vnode-only model
because we have a separate name-cache; but the **lifecycle** is pure
SVR4: `vfs_iget` bumps the count, `vfs_iput` drops it, and when the
last reference goes the FS's `vop_inactive` callback releases
i_private and the inode is freed.

`sys_open` does `vfs_iget(ino)` before assigning to the file;
`file_put` (last close) does `vfs_iput`.  An `unlink` between open
and close removes only the name, and so does a `rename` that gives the
name to another file; the inode hangs around until the last close drops
the count — matching Unix removed-but-open semantics.

### Types of file systems: `vfssw[]`

VFS has System V's table of file systems
([ADR-0055](adr/0055-vfs-has-system-vs-table-of-file-systems.md)).  `vfssw[]` in `uts/os/fs/vfs.c` has a
row for each type: its name, and the functions that VFS calls.  Today there is one, kfs.

```
 vfs_mount("kfs", disk, directory)     exec_space_init, when kappara starts
      |
 vfssw[]                               the row with this name
      |
 kfs_mount                             checks the disk, puts its files into the tree
      |
 rootvfs                               a struct vfs for this disk, at the end of the list
```

`/proc/mounts` walks along `rootvfs`, and `/proc/vfssw` shows the table, so no name of a file system is
written in either of them.  A new type needs its functions and a line in `vfssw[]`.

Reading and writing a file does not touch the table: an open file has the functions of its own kind of file
in `f_ops`.

### Which file system a file is in: `i_vfsp`

```
 read(fd, buf, n)
      |
 sys_read_impl        VFS: takes the functions of the open file, f_ops
      |
 regfile_read         kfs: which block of the disk is that?
      |
 bread                the buffers: is this block still in memory?
      |               if not:
 vioblk_strategy      the driver of the disk, its row in bdevsw[]
```

`i_vfsp` of an inode is System V's `v_vfsp`: the `struct vfs` of the disk that the file is on
([ADR-0056](adr/0056-proc-layers-says-what-a-read-goes-through.md)).  A new file takes it from its directory
(`new_dentry`).  The directory on which a disk is mounted gets it from `vfs_mount`, and `/etc` from
`kfs_show_as`, because its files are on the disk of `/home`.

Devices, `/proc` and the files inside the kernel are in no file system here, so they have NULL there.  In
System V they are file systems of their own.  What kappara calls them stands in their table of functions,
`name` in `struct file_ops`: `STREAMS`, `blkdev`, `kernel`.

A read does not need `i_vfsp`.  `/proc/layers` does: it walks over the tree of names with `vfs_next`, and all
files with the same functions and the same `i_vfsp` are one kind.

### Device files: `mknod`, `unlink`, and the kernel's own list

A directory says what can be done in it through the directory-side entries
of its `file_ops`: `creat`, `mkdir`, `unlink`, `rmdir`, `rename` and `mknod`.  The
system call looks the directory up and calls the entry, as SVR4 calls the
vnode operation of the directory (`VOP_CREATE`).  kfs has all but `mknod`.
`/dev` has `mknod` and `unlink` and nothing else (`devdir_fops` in
`uts/os/fs/vfs.c`), so device files are made and removed there only
(ADR-0018).

```
 mknod("/dev/t", S_IFCHR, makedev(30, 19))          system call 46
      |
 sys_mknod_impl      the directory of the path must have a mknod entry
      |
 dev_mknod           the name is free, the kind is S_IFCHR or S_IFBLK;
      |              the two numbers are not looked at
 new_devfile         an inode with i_rdev = the numbers, and a dentry
                     whose name is a copy on the heap
```

`unlink` asks `dev_unlink`, which agrees for a device file, and then
`vfs_remove_child` takes the dentry out and frees its name.  That is why
`new_devfile` copies the name: the kernel's own device files are made from
string literals.  The inode stays while a file has it open.

`vfs_mknod_chrdev` and `vfs_mknod_blkdev`, which the kernel and its drivers
call, also note name, kind and numbers of what they make in `/dev`
(`devnote_add`, at most 40).  `vfs_devtab_text` writes these notes as
text, and `/etc/strsetup.conf` is that text: a file of `blob_fops` in
`uts/os/user/user.c` whose text is written anew at every open, because a
driver can make its file after `/etc` is there, as `dl` makes `/dev/eth0`
when the network card is found.  `strsetup -i` reads the list and makes
what is missing with `mknod`.

The two numbers are packed as 8 bits for the driver and 24 for the device,
where SVR4 has 14 and 18.  A program uses `makedev`, `major` and `minor`
from `<sys/mkdev.h>`, so only that header knows it.

### Reference counting (`f_refs`, `i_count`)

Today only the first CPU runs the kernel, so nothing races here.  The counters are
atomic for the day when several CPUs do: both are then reached from multiple CPUs the
moment two threads share an fd: parent and exec'd / spawned child each touch `f_refs`,
and either of them dropping the last reference races the inode
`i_count` drop in `file_put`.  Concurrent `++` / `--` on a plain `int`
on different CPUs loses updates — the canonical SMP refcount bug
that surfaces as either a leak (count stays positive forever) or a
double free (two CPUs both think they did the last drop).

The fix is the universal Unix refcount idiom: a lock-free atomic
counter, the same way Solaris's `atomic_inc_uint` / `atomic_dec_uint_nv`,
Linux's `refcount_inc` / `refcount_dec_and_test`, and FreeBSD's
`refcount_acquire` / `refcount_release` all do it.

Our primitives live in `include/kappara/core/atomic.h`:

- `atomic_inc(int *p)` — increment with ACQUIRE (LDAXR / STLXR loop).
- `atomic_dec_and_test(int *p)` — decrement with RELEASE; returns 1 if
  the caller drove the count to zero (and is therefore the unique
  cleanup observer); emits a `dmb ishld` on that path so the
  subsequent cleanup reads see every other CPU's prior RELEASE drop.

Both are hand-rolled inline asm in the same style as
`include/kappara/core/spinlock.h` rather than C11 `__atomic_*` builtins.
Reason: AArch64 GCC ≥ 10 lowers `__atomic_*` to libgcc "outline
atomics" helpers that internally call `__getauxval` to pick between
LSE and LL/SC at runtime.  Freestanding kernels don't have glibc, and
dragging libgcc into the trust boundary for a 32-bit counter add is
the wrong trade.  The inline asm is one cache-line touch and three
instructions in the uncontended case, with no symbol dependency
outside the kernel.

The discipline: refcounts are ONLY touched through chokepoint helpers
(`file_get` / `file_put` / `vfs_iget` / `vfs_iput`).  Plain `++` /
`--` is a bug; CLAUDE.md's hot-bug list calls this out.  Initial
stores at struct-creation time are plain because no other CPU has
the pointer yet.

## Block I/O (SVR4 bdevsw + buffer cache)

Block devices flow through the canonical SVR4 path:

```
   filesystem code (kfs)
        |
   bread(dev, blkno)   -- buffer cache (uts/os/io/buf.c)
   bwrite(buf)
        |  on a cache miss
        v
   bdevsw[major].d_strategy(minor, struct buf *bp)
        |
        v
   ramdisk_strategy / nvme_strategy / vioblk_strategy / bram_strategy
        |
   biodone(bp)  -- sync drivers call inline before returning;
                   async drivers call from a completion IRQ
```

Driver entry is `d_strategy(unsigned minor, struct buf *bp)`,
registered via `bdev_register(major, &entry)`.  `struct buf`
carries the request: `b_dev`, `b_blkno`, `b_bcount`, `b_addr`,
direction (`B_READ` / `B_WRITE`), and `b_iodone` for async
completion.  Sync drivers set `B_DONE` + (on failure) `B_ERROR`
and call `biodone(bp)` before returning from strategy; the
sync-vs-async distinction never leaks above the buffer cache.

The buffer cache is a fixed `BUF_POOL_SIZE`-slot LRU keyed by
`(dev, blkno)` hash.  `getblk` returns a buf marked `B_BUSY`;
`brelse` puts it back on the LRU.  `bdwrite` marks a dirty buf
for delayed write-back (no bdflush yet -- next refactor).

### What is in the buffers

While kappara works it only counts: `getblk` in each buffer how often its block was asked for (`b_uses`), and
`bread` all blocks that it was asked for.  What is in a block is noted nowhere.  When somebody reads `/proc/buf`,
the kernel asks the file systems, and they answer from memory
([ADR-0057](adr/0057-proc-buf-says-what-is-in-the-buffers.md)):

| Function | In | The question |
|---|---|---|
| `bmap` | `struct file_ops` | where on its disk is block `lbn` of this file or directory, and how many more of its blocks follow there in one piece?  BSD has it as `VOP_BMAP` |
| `vfs_area` | `struct vfsops` | what is this block for, and how many more of the same kind follow it?  The answer is `file`, or one of the file system's own words, `vfs_areas` |
| `getattr` | `struct file_ops` | which number has the inode of this file, and how many bytes does the file have?  `ll` asks this too.  System V has it as `VOP_GETATTR`, which answers 15 questions |
| `vfs_itod` | `struct vfsops` | which block has the inode with this number?  V7 has a macro of this name, `itod`, inside its file system |

So `/proc/buf` walks over the tree of names with `vfs_next`, as `/proc/layers` does, and looks for each piece of
each file whether a buffer has a block of it.  `/proc/extents` asks all four questions and prints what it hears:
`vfs_area` from the first block of each disk to its last, and for every file and directory first `bmap`, and then
`getattr` and `vfs_itod` ([ADR-0059](adr/0059-proc-extents-says-which-blocks-are-whose.md),
[ADR-0063](adr/0063-snapshot-shows-one-file-and-its-blocks.md)).

What programs do with files is written down only when somebody wants to see it
([ADR-0062](adr/0062-calls-shows-one-read-from-top-to-bottom-and-back.md)).  A look at `/proc/bio` begins a record
(`bio_begin`).  From then on `sys_read_impl` and `sys_write_impl` note each call that is for a file (`bio_call`,
`bio_return`), and `bread`, `bwrite` and `bflush` note each block that such a call needs: its number, its buffer, and
how long the driver took (`bio_note`).  What a block is for is asked when the call returns, as for `/proc/buf`.  When
the record is full, `bio.on` is 0 again.  BSD has such a record in `bread` and `bwrite`, and a system call, `vtrace`,
switches it on.

### Disks and their drivers

`struct block_device` (in `kappara/fs/blkdev.h`) is the
high-level handle filesystems carry: name + nblocks + dev_t.
It has no function pointers.  All I/O goes through the buffer
cache and bdevsw -- the analog of a vnode for a disk.

A program that opens a block device file comes through `blkdev_open`
(`uts/os/fs/vfs.c`).  Since `mknod` can give such a file any numbers
(ADR-0018), the open fails when `bdevsw` has no driver for the major, and
when the driver's `d_open(minor)` says that it has no such disk: ramdisk
has 0 and 1, bram and vioblk have 0, nvme has 0 and, when the disk is big
enough, 1.  File systems do not come this way; they hold a
`struct block_device`.

Majors:
- `BDEV_MAJ_RAM` (1) -- bram, the buffer-cache selftest disk
- `BDEV_MAJ_RAMDISK` (3) -- ramdisk minors 0 (/usr/bin), 1 (/home)
- `BDEV_MAJ_NVME` (4) -- nvme minors 0 (whole disk), 1 (`/home`, from 32 MB on)
- `BDEV_MAJ_VIOBLK` (5) -- vioblk minor 0 (`/home` in the iPhone bundle)

`uts/virt/virtio_blk.c` does one request of 4 KB at a time and waits for it.  When
`bwrite` returns, the host has the block, so nothing is lost when iOS ends the app.  But a
disk may keep a block back for a while and take blocks in another order, and when the
phone itself stops, that shows.  So a driver can have an entry `d_flush`: it returns when
everything written so far is safe.  `bflush` (`uts/os/io/buf.c`) writes what `bdwrite` has
put off and then calls it (ADR-0035).  SVR4 has no such entry, because its disks kept
nothing back; Solaris asks its disks with the ioctl `DKIOCFLUSHWRITECACHE`.  A ramdisk
needs none.  `uts/virt/nvme.c` has none yet, so there kfs has no say in the order.

## kfs

Version 3, decided in [ADR-0003](adr/0003-kfs-v3-extents-and-4k-blocks.md).  In blocks of 4 KB:

```
block 0    superblock: number of blocks, where the other parts are
           bitmap: one bit per block, one block of it for 128 MB of disk
           inode table: 128 bytes per file or directory
           data
```

An inode has the size and up to 12 extents, runs of blocks side by side.  A file that grows gets its
next blocks behind the last ones if they are free.  It gets some more than it needs, so that two files
written at the same time do not end up in many pieces, and the last `close` gives the rest back.  A
directory is a file of 32-byte entries: inode number and name, up to 27 letters.

Limits: 64 GB of a disk, one inode per 8 KB of disk and at most 32768, 12 extents per file.

**Order of writing.**  Something is on the disk before anything points to it: data and bitmap, inode,
directory entry.  kfs calls `bflush` where that matters: before an inode leads to new data, before a
name leads to a file, and before the blocks of a file that went away get into another one.  When kappara
stops in between, blocks may be marked that nobody has.  `kfs_repair` takes them back at the next mount.
A file that is removed while a program has it open keeps its blocks until the last close.

**Another name** (`rename`, system call 49, ADR-0035) takes three writes: the old name gets the mark
`KFS_LEAVES`, the new name leads to the file, the old name goes.  So the file has a name at every
moment.  When kappara stops in between, the next mount ends it: the marked name goes when the file has
the new one, and stays when it has not.  What had the new name before goes, a file for a file and an
empty directory for a directory.  A name on another disk is refused with `EXDEV`, as in every Unix, and
`mv` copies the file then.

**Mounting** follows everything from the top directory (`kfs_check`) and only reads.  A disk that
contradicts itself, or holds something else, is refused and not changed; `/home` is then in memory, and the
console says so.  The same goes for a disk of which not every name can be shown, because the memory ends or
a block cannot be read: no disk is mounted with files missing.  Only a disk that starts with 64 KB of
zeros is formatted.  `mkfs` writes those zeros.

**`/etc` is a directory of the same disk** (ADR-0036).  After the mount `kfs_show_as` takes the
directory `etc` out of the tree at `/home`, or makes it, and hangs what is in it into `/etc`, beside
the three files that the kernel has there.  From then on `/etc` is a directory of kfs like any other.
Nobody can make a file with the name of one of the kernel's three, or a second `etc` in `/home`
(`taken`).

**A v2 disk** (512-byte blocks, 32 KB per file) is converted by `kfs_convert`: the new filesystem is
built behind the 2 MB that v2 uses, and the superblock is written last.

`tools/test-kfs.c` (`make check-kfs`) runs this same file on a PC: random changes against a list of what
should be there, a disk that stops after every single write, one that took the last writes in any order,
conversion, a mount with too little memory, and damaged disks.

`kfs_mkimage` is data-driven: callers pass a `struct kfs_payload[]`
of `{name, data, size}` tuples and mkimage lays them out at root
level.  `exec_space_init` builds such a table from the cmd-ELF
blob symbols and mounts the result at `/usr/bin`.  `/home` is a second
mount, on the NVMe disk when there is one.

## Networking

Pure SVR4 STREAMS: IP is a real multiplexor driver, each netif is a
leaf STREAMS driver `I_LINK`ed underneath, and the data path is
`putnext` end-to-end.  No direct calls between layers in the kernel
hot path -- everything is queue-to-queue.  Why?  "If the protocol
stack isn't actually composable then there's no reason to use STREAMS
at all."

```
┌─────────────────────────────────────────────────────────┐
│ user: cmd/ping  (open /dev/icmp, write req, read rep)   │
├─────────────────────────────────────────────────────────┤
│ stream head                                              │
├─────────────────────────────────────────────────────────┤
│ icmp module  (uts/os/net/icmp.c, struct icmp_streamtab)  │
│   qopen: alloc state, auto-assign icmp_id, putnext       │
│          M_PROTO{IP_T_BIND_REQ, proto=1} down            │
│   wput:  M_DATA{icmp_ping_req}: stamp our icmp_id, build │
│          ICMP header and the program's 8 bytes, putnext  │
│          M_PROTO{IP_T_SEND_REQ}+M_DATA(payload) down     │
│   rput:  M_PROTO{IP_T_BIND_ACK} → bound=1                │
│          M_PROTO+M_DATA: filter by icmp_id; 8 auto-reply │
│          via putnext(WR(q), ...); type=0, every answer:  │
│          putnext UP icmp_ping_rep with the 8 bytes       │
│   qclose: putnext UNBIND_REQ down, free state            │
├─────────────────────────────────────────────────────────┤
│ IP multiplexor (uts/os/net/ipv4.c, struct ip_streamtab)  │
│   wput: M_IOCTL{I_LINK/I_UNLINK}: lower-side bookkeeping │
│         M_PROTO{IP_T_SEND_REQ}+M_DATA: build header,     │
│           route via netmask in ip_lowers[], putnext      │
│           into lower->qbot                               │
│         M_PROTO{IP_T_BIND_REQ/IP_T_UNBIND_REQ}: register │
│           (proto, key, upper_rq) in ip_uppers[]; ACK     │
│           back UP via putnext(OTHERQ)                    │
│   rput: validate IPv4, strip, demux via ip_uppers[];     │
│         multicast via dupmsg when N matches              │
│         (cross-stream delivery uses put(), not putnext)  │
├─────────────────────────────────────────────────────────┤
│ Netif leaf STREAMS drivers (one stream each):           │
│   lo0 (loopback): wput putnexts OTHERQ(q) -- the I_LINK  │
│         rewire points its q_next at IP's drv_rq          │
│   eth0 (virtio-net or ENA): adds the Ethernet header,    │
│         asks the ARP cache for the MAC address           │
└─────────────────────────────────────────────────────────┘
```

### Network bring-up (DLPI shape)

Since docs/DLPI.md landed, network configuration is userland-driven,
the Solaris way: drivers register their netif UNPLUMBED (ip=0) and a
raw datalink cdev (`/dev/eth0`, mini-DLPI: DL_INFO/DL_BIND over
putmsg/getmsg, then raw M_DATA frames).  init spawns
`/usr/bin/dhcpagent`, which runs the DHCP exchange over the raw
datalink and plumbs the lease with SIOCSIF* ioctls on /dev/udp
(answered by the IP multiplexor's wput).  Then it starts `ntpd`.  `ip_route()` treats a
netif with a plumbed gateway as the default route.  ARP lives in a
shared kernel cache (`uts/os/net/arp.c`, `/proc/arp`): drivers call
`arp_input` on RX and `arp_resolve_hold` per TX packet, which keeps a packet until the
answer comes (on-subnet dst
directly, off-subnet via the gateway).

### virtio-net: sending and the used ring

Each place in the send ring has one buffer for good.  A sender that
finds the ring full waits up to 10 ms for the device and then drops the
packet, as Ethernet may.  The index of the used ring is read through
`used_idx()`, a volatile read between barriers: the interrupt handler
must acknowledge first and look at the ring after that.  The other way
round, a packet that comes in between stays unseen until the next one.

### IP M_PROTO primitives

Every inter-layer interaction between an upper module and the IP
driver is an M_PROTO message tagged by a `prim` byte at offset 0
of the M_PROTO mblk's b_rptr (the SVR4 TPI / DLPI shape).  IP
recognises:

| Primitive            | Direction       | Carries                                    |
|----------------------|-----------------|---------------------------------------------|
| `IP_T_SEND_REQ`      | upper → IP      | `ip_send_meta{dst_ip, proto}` + M_DATA b_cont |
| `IP_T_BIND_REQ`      | upper → IP      | `ip_bind_meta{proto, key}`                 |
| `IP_T_BIND_ACK`      | IP → upper      | `ip_bind_meta{proto, key}` (matches request) |
| `IP_T_BIND_NAK`      | IP → upper      | `ip_bind_meta{proto, key}` (slot full / dup) |
| `IP_T_UNBIND_REQ`    | upper → IP      | `ip_bind_meta{proto, key}`                 |
| `IP_T_UNBIND_ACK`    | IP → upper      | `ip_bind_meta{proto, key}`                 |
| `IP_T_UNITDATA_IND`  | IP → upper      | `ip_unitdata_ind{proto, src_ip, dst_ip}` + M_DATA b_cont (the demuxed payload after IP-header strip) |

The `key` is a protocol-specific demux discriminator that IP
itself doesn't interpret -- ICMP leaves it 0 (binding by proto
alone); UDP will populate it with the local port.

### Multi-bind multicast demux

`ip_uppers[]` is a fixed-size table of up to 16 active bindings.
On incoming packet, IP's rput walks the table looking for entries
matching the packet's proto byte and collects all matches; then
`dupmsg` for all but the last delivery and `put(upper_rq, mp)` to
each match.  Cross-stream delivery uses `put` (the SVR4 primitive
that invokes a queue's own `qi_putp` directly without following
`q_next`) because the rput's source stream and the upper bind's
stream are not in the same `q_next` chain -- `putnext` would walk
the wrong way.

TCP has one binding in that table for all its streams (ADR-0022).  A stream that the kernel
opens at boot (`tcp_input_start`) binds protocol 6, so IP hands every TCP packet over once,
and TCP finds the stream that the segment is for; see "TCP" below.  The 16 places are for
`ping` and UDP.

Each ICMP module instance gets a 16-bit `icmp_id` auto-assigned
at `qopen` time from a global counter (skipping zero).  Outgoing
echo requests are stamped with this id; incoming demuxed packets
that arrive at the module's `rq_putp` are filtered by id and
dropped if they don't match.  Two concurrent `cmd/ping`s get
distinct ids, each filters by its own, both work.  Same shape
Solaris uses for raw-ICMP endpoints.

### Stream tear-down for STREAMS modules

`stream_close` (and `stream_destroy_kernel`) take the pushed modules
off top-down with `qdetach`, which calls each one's `qi_qclose` on its
**read-side** qinit before it frees the queues.  SVR4 convention.
`I_POP` does the same for the one module on top.
The icmp module's `qclose` is what fires the `IP_T_UNBIND_REQ`
that releases the bind slot in IP -- without that call, sequential
opens of `/dev/icmp` would silently leak `ip_uppers[]` entries and
hit the duplicate-bind check.

### `/dev/icmp` autopush

`/dev/icmp`'s cdev entry maps to `ip_streamtab`.  On open, `stream_open`
detects `MAJOR(rdev) == CDEV_MAJ_ICMP` and `do_ipush`es the `"icmp"`
module on top of the freshly-built IP stream.  Same mechanism as
`ldterm` autopush on `/dev/tty*`.  When the push fails, the open fails.
The icmp module's qopen runs after
the push completes (all q_next wiring is in place) so its first
`putnext(WR(rq), bind_mp)` reaches the IP wput cleanly.

### Boot wiring

`ip_init()` runs from `main.c` *after* `sched_init` (not from
`streams_head_init`) because `stream_ilink` blocks on `sd_ioc_wq`
which derefs `curthread`.  It:
1. Calls `lo_init()` to register the lo0 netif in the registry.
2. Builds the kernel-only IP control stream `ip_ctl_sd`.  All
   in-kernel `ip_send(...)` calls go through this stream; users
   open separate `/dev/icmp` streams that get demuxed cross-stream.
3. Walks `netif_for_each`, builds one kernel stream per netif from
   its `streamtab`, `stream_ilink`s each under `ip_ctl_sd`, and
   calls `ip_lower_register(muxid, nif)` so the netif identity is
   available for routing.

### UDP module (`uts/os/net/udp.c`)

Same shape as ICMP: a pushable STREAMS module, not a driver.
`/dev/udp`'s cdev entry maps to `ip_streamtab`; `stream_open`
autopushes `"udp"` on top.  Per-open state lives in `struct
udp_state` (local_port, bound flag).

The user ABI is the SVR4 TPI primitive set, delivered via
`putmsg` / `getmsg`:

| Primitive       | Direction       | Carries                                |
|-----------------|-----------------|----------------------------------------|
| `T_BIND_REQ`    | user → kernel   | `t_bind_req{port}` (port=0 → ephemeral) |
| `T_BIND_ACK`    | kernel → user   | `t_bind_ack{port}` (actual port bound) |
| `T_BIND_NAK`    | kernel → user   | `t_bind_nak{reason}`                   |
| `T_UNITDATA_REQ`| user → kernel   | `t_unitdata_req{dst_ip,dst_port}` + M_DATA payload |
| `T_UNITDATA_IND`| kernel → user   | `t_unitdata_ind{src_ip,src_port}` + M_DATA payload |

UDP's wput on `T_BIND_REQ` records `local_port` and sends
M_PROTO{IP_T_BIND_REQ, proto=17, key=local_port} down to IP.  IP
records the binding in `ip_uppers[]` (proto=17, key=port).  The
`key` is the protocol-specific demux discriminator; IP itself does
not look at the UDP header to extract the port -- it just keeps
the binding indexed by (proto, key, upper_rq).  Nothing stops two programs from binding
the same port: IP refuses only the same queue binding the same (proto, key) twice, or a
full table.  Both then receive every datagram.

UDP's wput on `T_UNITDATA_REQ` validates the bind, copies the
M_DATA payload into a fresh mblk with `IP_HDR_LEN + UDP_HDR_LEN`
headroom, prepends the UDP header (`src_port = local_port`,
`dst_port` and length from the request, checksum 0), wraps in
M_PROTO{IP_T_SEND_REQ, proto=17, dst_ip}, and `putnext`s down to
IP.  IP prepends the IP header in the further-reserved headroom
and routes via netmask.

UDP's rput receives demuxed M_PROTO{IP_T_UNITDATA_IND}+M_DATA from IP (via cross-stream
`put`), parses the UDP header, **filters by dst_port** matching
`local_port`, strips the UDP header, and wraps the body in
M_PROTO{T_UNITDATA_IND, src_ip, src_port} for `putnext` UP to the
stream head.  The filter is here (not at IP demux) because IP
multicasts to all proto=17 bindings regardless of key -- key is
only kept so that the same queue does not bind twice.  Real
SVR4 IP does the same; UDP filtering at the transport is correct
encapsulation.

### Device major assignments (network):

| Major | Name  | Source              | Purpose                                  |
|-------|-------|---------------------|------------------------------------------|
| 16    | icmp  | `ip_streamtab` + autopush `"icmp"` module | ICMP raw-echo endpoint     |
| 18    | udp   | `ip_streamtab` + autopush `"udp"` module  | UDP TPI datagram endpoint  |
| 19    | tcp   | `ip_streamtab` + autopush `"tcp"` module  | TCP TPI connection endpoint                  |

### TCP

Same architectural shape as UDP: a STREAMS module above IP with a
TPI user ABI delivered via putmsg/getmsg.  Different from UDP, IP does not know TCP's
ports (ADR-0022).

**How a segment finds its stream.**  TCP keeps all its streams, the connections and the
listeners, in one list without a fixed length (`tcp_tcbs`).  A stream comes in at its open
and goes out at its close.  IP hands every TCP packet over once, to a stream that the kernel
opens at boot (`tcp_input_start`), and `tcp_input` looks through the list (`tcp_lookup`):

1. the connection whose four numbers fit the segment: its own address and port, the other
   side's address and port;
2. else the listener on the port;
3. else nobody, and a SYN is answered with a RST.

That is `in_pcblookup` of 4.2BSD.  A port has one owner, the stream that bound it: a second
`T_BIND_REQ` for it gets `T_BIND_NAK`.  An outgoing connection gets a port from 49152 to
65535 that no living stream has.  The list is changed only with interrupts masked
(`tcp_list_lock`), because `tcp_input` also runs in an interrupt; those who read it do not
lock, since a thread in the kernel is not interrupted by another thread (ADR-0006).  How
many connections there can be depends on memory and on open files, 16 for a thread.  For
every packet TCP walks the list once; BSD did so until its lists got long, and then added
a hash.

Different from System V Release 4, and it stays: there TCP is one driver linked above IP.
In kappara `tcp` is a module on every stream to `/dev/tcp`.

It was built in phases, all done, whose names appear in the code's comments
and below.  The TPI primitives are in `include/kappara/net/tcp.h`:

| Phase | Status | Primitives                                                       |
|-------|--------|------------------------------------------------------------------|
| T1a   | ✓ done | T_BIND_REQ / T_BIND_ACK / T_BIND_NAK (a port has one owner)      |
| T1b   | ✓ done | T_CONN_REQ / T_CONN_CON + 3-way handshake (active + passive)     |
| T1c   | ✓ done | T_DATA_REQ / T_DATA_IND (in-order seq/ack; no retransmit yet)    |
| T1d   | ✓ done | T_LISTEN_REQ + T_CONN_IND/T_CONN_RES (deferred SYN-ACK on accept)|
| T1d.5 | ✓ done | multi-accept backlog; T_CONN_RES carries a responding fd        |
| T1e   | ✓ done | T_ORDREL_REQ / T_ORDREL_IND (FIN handshake) + T_DISCON_REQ/IND   |
| T1f   | ✓ done | retransmit timer + RTT estimation (SYN/FIN; data is T1g)         |
| T1g   | ✓ done | cmd/test `tcp` and `tcpmulti` subcommands end-to-end             |
| T1h   | ✓ done | real receive-window advertisement; cap data_req by peer's wnd   |
| T1i   | ✓ done | TIME_WAIT + CLOSING (RFC 793 full graph); 2*MSL via tcp_tick    |
| T1j   | ✓ done | RFC 5681 cwnd: slow start, CA, RTO-driven MD; MSS segmentation  |
| T1k   | ✓ done | RFC 5681 fast retransmit + fast recovery (3-dup-ACK trigger)    |
| T1l   | ✓ done | MSS option negotiation on SYN/SYN-ACK; mss tracks per-route MTU |
| T1m   | ✓ done | RFC 7323 window scale option; symmetric "echo to enable" semantics |

T1h flow control: outbound segments advertise
`TCP_RCV_WND_MAX - upstream_q_count` instead of a hardcoded constant,
so the peer throttles when the user is slow draining the stream
head's read queue.  `T_DATA_IND` is now delivered upward BEFORE the
ACK goes out so the advertised window already reflects the
just-queued bytes (otherwise the peer reads a stale, too-large
window).  Inbound segments update `s->snd_wnd` from the wire; `handle_data_req` takes
data up to `TCP_SND_BUF_MAX`; `snd_wnd` and `cwnd` limit in `tcp_try_send_pending` how
much of it is on the way at once.  `/proc/tcp` shows both as `swnd=N rwnd=M`.

A program that sends faster than the network takes it waits in
`putmsg`, as in SVR4.  What TCP has taken lies in `snd_buf` and not on
its queue, so `tcp_flow` does what `putq` and `getq` do for others: it
sets `QFULL` when more than 32 KB are in `snd_buf`, and at 16 KB it clears
it and calls who waits.  TCP's service procedure has nothing to do.  It is
there so that `canputnext` stops at TCP, also below a module on top of it.
Kernel callers do not go through `putmsg`.  telnetd sleeps in
`stream_wait_room` until there is room; past 64 KB a caller still gets
`T_DISCON_IND{PROTOERR}`.  Data may be sent in CLOSE_WAIT too, because
a peer that has finished sending still listens.  A `T_ORDREL_REQ` while
bytes wait in `snd_buf` sets `fin_wanted`, and the FIN goes out after
the last of them.

`putmsg` and `write` split data into blocks of 1 KB (`STR_BLOCK`),
because `kmalloc` has nothing above 2 KB: one chain below an M_PROTO, a
message for each block without one.

T1i state machine completion -- the RFC 793 close graph is there except for the way out
of CLOSING:

```
   ESTABLISHED ---(user T_ORDREL_REQ; send FIN)--> FIN_WAIT_1
       |                                              |
       |                                  +-----------+-----------+
       |                                  |                       |
       |                              peer ACK              peer FIN (no ACK)
       |                                  v                       v
       |                              FIN_WAIT_2              CLOSING
       |                                  |                       |
       |                              peer FIN                peer ACK
       |                                  v                       v
   CLOSE_WAIT ---(user T_ORDREL_REQ)--> LAST_ACK            TIME_WAIT
       |                                  |                       |
       |                              peer ACK              2*MSL expires
       |                                  v                       v
       |                                CLOSED                  CLOSED
       v
   (user T_ORDREL_REQ)
```

CLOSING is the simultaneous-close midpoint -- our FIN crossed the
peer's FIN in flight; we move there from FIN_WAIT_1 when a peer FIN
arrives before the ACK for our own FIN.  That ACK then leads to TIME_WAIT.

After our FIN the peer may go on sending, and the program goes on reading, in FIN_WAIT_1 and
FIN_WAIT_2.

TIME_WAIT is the 2*MSL sweep -- the active closer absorbs any
retransmitted FIN from the peer (in case our final ACK was lost) and
holds the 5-tuple so stray late packets find it.  It lasts only while the program keeps
the file open, because `close` frees the TCB at once, and `bind` does not look for
connections in TIME_WAIT.  2*MSL is `TCP_TIME_WAIT_TICKS` (1 s, since
everything is local; bump for non-loopback peers).  The retransmit
kthread drives the clock: at each tick it checks every TCB with
`state == TIME_WAIT` and flips to CLOSED on expiry.  TIME_WAIT also
ignores spurious RTO arms; the only thing in flight is potential
peer-FIN-retransmits, which we re-ACK without resetting the 2*MSL
deadline.

`tcp_qclose` skips the parting RST for CLOSING / TIME_WAIT / CLOSED
since both sides already FIN'd.  LAST_ACK still sends RST if the
user closes before our final ACK lands -- otherwise the peer's
unACK'd FIN would retransmit into the void.

Closed-port RST (RFC 793 §3.4).  A SYN that `tcp_lookup` finds nobody for is answered with
a RST made from the incoming header alone (`tcp_rst_closed`, no TCB needed), so the peer
gets "connection refused" at once instead of a timeout.  One caller gets no answer, as in
4.3BSD: the caller of a port that a stream has bound and does nothing with yet, because
that stream will listen or connect soon.  A RST is never sent in reply to a RST, and a
segment without SYN that is for nobody is dropped.
The other way round, a RST that confirms our SYN ends the attempt, and the program gets
`T_DISCON_IND{REFUSED}`.  A listener that goes away refuses those in its queue the same way.

T1j congestion control (RFC 5681).  Three new TCB fields drive the
shape:

- `mss` -- segment size cap.  Held at 536 (RFC 879 conservative
  default) until the SYN handshake completes; `tcp_negotiate_mss`
  then resolves it to `min(local netif MSS, peer-advertised MSS)`.
- `cwnd` -- congestion window in bytes.  Starts at `2*MSS` (RFC 5681)
  before MSS is known, then grows to RFC 6928 IW10 at handshake
  completion: `min(10*MSS, max(2*MSS, 14600))`.  For an Ethernet
  link with MSS=1460 that's 14600 bytes -- a short HTTP-style
  reply fits in one RTT instead of three.  Caps in-flight bytes
  alongside `snd_wnd`.
- `ssthresh` -- slow-start threshold.  Starts at 65535 (effectively
  unlimited) so we stay in slow start until the first loss event.

`handle_data_req` no longer sends the user's payload as a single
segment.  Instead it appends to `snd_buf` and calls
`tcp_try_send_pending`, which loops MSS-sized chunks out the wire
until cwnd or snd_wnd run out.  snd_buf may hold more bytes than
snd_nxt has sent: the segmenter walks from `snd_buf_seq +
(snd_nxt - snd_buf_seq)` forward.

`tcp_try_send_pending` counts a chunk as sent (`snd_nxt`) and starts the timer
before it hands the segment to IP, as 4.2BSD's `tcp_output` does, and as kappara
does for a SYN and a FIN (ADR-0026).  When the send fails, the bytes stay counted,
and the timer sends them like a segment that got lost.

A segment that confirms more than `snd_nxt` is dropped, as 4.2BSD's `tcp_input`
does at `dropafterack` (RFC 793; ADR-0026).  Nothing of it is taken, not its window
either.  When it has data or a FIN, TCP answers with an ACK that says where it is;
an empty one gets no answer (ADR-0010).  The one byte with which TCP asks a full
receiver is not in `snd_nxt`, and its confirmation is still taken (ADR-0012).

Every ACK that advances snd_una calls `tcp_cwnd_on_ack`:

- Below ssthresh, `cwnd += MSS` per ACK -> cwnd doubles per RTT
  (slow start).
- At or above ssthresh, `cwnd += MSS*MSS/cwnd` (rounded) per ACK
  -> ~ +1 MSS per RTT (congestion avoidance).

After the cwnd update the trim path calls `tcp_try_send_pending`
again so the freed cwnd room ships any bytes queued behind it.  The
helper is reentrancy-guarded (`s->in_send`) because lo0's
synchronous loopback drives ACK -> trim -> try_send chains back
into us inside a single emit call; the outer loop picks up after
the recursion unwinds.

On RTO expiry the kthread calls `tcp_cwnd_on_rto` BEFORE re-sending:
`ssthresh = max(flight/2, 2*MSS)`, `cwnd = MSS`.  Slow start ramps
us back up once the first retransmit lands and gets ACK'd.  The
retransmit itself is also capped at one MSS now (was the whole
snd_buf).

T1k fast retransmit + fast recovery (RFC 5681 sec 3.2).  A
duplicate ACK -- `seg_ack == snd_una`, no payload, no SYN/FIN, the same window,
outstanding data on our side -- bumps `dup_ack_count`.  On the
third dup ACK we treat the head-of-snd_buf segment as confirmed
lost without waiting for the RTO:

- `ssthresh = max(flightsize/2, 2*MSS)`
- `cwnd = ssthresh + 3*MSS` -- the "3" accounts for the three
  segments that left the network (each dup ACK signals one).
- Send the oldest MSS of `snd_buf` again (`tcp_resend`).

Each additional dup ACK while in fast recovery inflates cwnd by
one MSS so we keep pushing fresh segments into the pipe.

**More than one lost** (NewReno, RFC 6582).  At a loss, `recover` notes what had been sent by
then.  An ACK that confirms only a part of it means that the next segment is missing too, and
`tcp_resend` sends that at once.  Without this each further one waited for the timer, twice as long
every time, and a file of 90 KB could take half a minute.  Every new ACK also ends the doubling of
the timer.  The FIN is part of it: when all data is confirmed and the FIN is not, the timer goes on.

**What a receiver says** (ADR-0010, RFC 793 p. 69).  A segment with data or a FIN that does not contain
the next byte gets an ACK with the byte we wait for.  A late one: our ACK got lost.  An early
one: something is missing, and we drop it, because there is no place for early data; the third such ACK
makes the sender repeat.  Of a segment that is partly new the new part is taken.  A SYN in an existing
connection gets an ACK as well, or in SYN_RECEIVED the SYN+ACK again.  A segment without data gets no
answer, or two sides could answer each other for ever.  The ACK that ends the handshake may get lost: the
data after it carries one too, and is taken at once.

**A receiver without room** (ADR-0012, RFC 1122 sec. 4.2.2.17).  With data waiting, nothing on the way and
window 0, `tcp_try_send_pending` starts the timer and sets `probing`.  Each time it ends, one byte goes out,
after 1, 2, 4 and up to 60 seconds.  `snd_nxt` does not count this byte until it is confirmed.  Every answer
sets the number of tries back, so a peer that is full but alive never loses the connection.  When the
window opens, sending goes on at once.  In the other direction, an empty segment one byte before the next one
gets an ACK, because Linux and BSD ask that way, also whether an idle connection is still alive.

`make smoke-loss` tests this with `tools/test-loss.py`, which stands between kappara and the network.
It plays another computer with single segments, and then copies files while it drops 5 % of the
packets and swaps 10 %.  In 24 such rounds with 5 % lost every file arrived, in 4.5 seconds on
average; before, it took 12, one file in five was cut off, and one connection ended.

T1l MSS option negotiation (RFC 793 + RFC 1122).  Before this MSS
was hardcoded to 536, so segmentation ignored the actual link
capacity (lo0 carries 1500-byte frames; SLIP carries 296).  Now
every outbound SYN/SYN-ACK carries the standard 4-byte MSS option
(`kind=2, len=4, mss_hi, mss_lo`); the advertised value is `netif_route(remote_ip)->mtu
- IP_HDR_LEN - TCP_HDR_LEN_MIN`.  For an address beyond the router `netif_route` gives
the interface that has a router, as IP does.

On the receive side `tcp_parse_syn_options` walks the TLV stream between
the fixed header and the data, looking for kind=2.  Unknown
options are skipped via their length byte; END/NOP are handled
inline.

The effective MSS for a connection is
`min(local_mss(outgoing_route), peer_advertised_mss)`, clamped
to RFC 879's 536 floor in case both endpoints under-advertise.
For an active opener the negotiation happens in the SYN_SENT
handler when the SYN-ACK arrives.  For a passive opener the
peer's MSS is stashed in `pending_q[].peer_mss` at SYN time, and
`tcp_accept_into` consumes it when the user `T_CONN_RES`s.  The
helper also sets `cwnd` to the initial window for that MSS
(`tcp_rfc6928_iw`, RFC 6928).

T1m window scale (RFC 7323 sec 2).  Adds the 3-byte WSCALE option
(`kind=3, len=3, shift`) alongside MSS on SYN segments.  Total
SYN option block is now 8 bytes when WS is active: `02 04 hi lo
01 03 03 shift` -- MSS then NOP then WSCALE, 4-aligned for the
data_off field.

Symmetric "echo to enable" semantics per the RFC:

- Active opener always sets `ws_active = 1` at `handle_conn_req`
  time and emits the option in its SYN.  If the peer's SYN-ACK
  comes back without WS, we clear `ws_active` so subsequent
  segments don't ship the option.
- Passive opener stashes peer's WS shift in
  `pending_q[].peer_wscale` at SYN-receive time.
  `tcp_accept_into` sets `child->ws_active = pending.has_wscale`
  before sending the SYN-ACK, so we only echo WS if peer offered.

We advertise shift = 0 (`TCP_LOCAL_WSCALE`) since
`TCP_RCV_WND_MAX = 65535` fits in 16 bits.  The shift exists in
the wire to let a peer with huge buffers scale ITS advertised
window past 64 KB; we record their shift in `snd_wnd_shift` and
apply it on every post-handshake segment: `s->snd_wnd = (h->window
<< snd_wnd_shift)`.  `snd_wnd` widened from `uint16_t` to
`uint32_t` to hold the scaled product.

Once we have buffers larger than 64 KB on our side, bump
`TCP_LOCAL_WSCALE` and `TCP_RCV_WND_MAX`; the receive path is
already plumbed to advertise an unscaled value while the peer
applies whatever shift they observed.

Options beyond MSS + WSCALE (SACK, timestamps / PAWS) are still
TODO.  When they land they share `tcp_parse_syn_options`'s
walker and the SYN-emit path's option-write block.

T1d.5 multi-accept: the listener stays in LISTEN across accepts.  Each
inbound SYN gets queued in an 8-slot backlog ring on the listener's
TCB and fires a `T_CONN_IND` carrying the peer's (ip, port).  The user
opens a fresh `/dev/tcp` for each connection and passes its fd in
`T_CONN_RES.responding_fd`; the kernel pops the head pending SYN,
grafts its state onto that responder's TCB, and sends SYN-ACK from
it.  The child has the listener's local port without owning it.  It is in TCP's list like
every stream, and its segments find it by its own four numbers (`tcp_lookup`), not through
the listener.  So the listener can be closed while its connections go on, and another
stream can then bind the port (ADR-0022).  Taking a caller into a second open stream is
`t_accept` of System V's TLI.

A peer without an answer sends its SYN again, and that is still one connection: the
listener ignores a SYN from a peer that is in the ring, and a child answers its own.  An RST
takes a peer out of the ring, and ends a child in SYN_RECEIVED.  Without this, those who
waited left connections behind that did not exist, and `telnetd` waited ten seconds for
each of them.

Backlog overflow drops the SYN silently; the peer's SYN_SENT will
retransmit until either room frees up or the peer gives up.  Backlog
depth surfaces in `/proc/tcp` as `backlog=N` for any LISTEN row whose
ring is non-empty.

Critical lo0 detail: state transitions are updated BEFORE the
synchronous `tcp_send_segment` call, not after.  lo0's tx loops
back into IP demux on the calling thread's stack, which re-enters
`tcp_input` with the response before the calling function has
returned.  If the state hasn't been updated by then, the recursive
callback sees stale state and drops the response.  Same shape ICMP
already had to work around in N2c (`icmp_wq_putp` sets `ping_armed` before it sends).

The data path follows this rule since ADR-0026.  Before, data was counted as sent
after the send.  To itself the peer's confirmation came back inside the send, of
bytes that were not counted yet; TCP took it, saw `snd_una` and `snd_nxt` differ,
and started its timer, which then ran on with nothing on the way.  After a second
of rest such a connection was cut to one segment (`ssthresh` 2920, `rto` 2000 ms),
and after a minute it was closed.  `test tcpidle` rests a connection for 3 seconds
and looks at both numbers.

(Major 15 was a leaf-driver `/dev/lo0` for raw-IP user injection.
Removed in N2b; the role belongs to a future `/dev/ip` once we
expose the IP mux to user space.)

### pktfilter -- the composability proof

`pktfilter` is a tiny STREAMS module shipped to demonstrate the
runtime-modular property the whole N2 rewrite was justified by.  It
is **not** part of any default stack; users I_PUSH it onto an open
TPI stream by hand:

```c
int fd = open("/dev/udp", O_RDWR);
ioctl(fd, I_PUSH, (long)"pktfilter");
/* ... configure via PF_T_SET_REQ M_PROTO ... */
/* ... send + see counters increment ... */
ioctl(fd, I_POP, 0);
```

After the push the stack is `head -> pktfilter -> udp -> ip`.
pktfilter's wput inspects M_PROTO mblks heading down:

- `T_UNITDATA_REQ` is matched against `(enabled, drop_dst_ip,
  drop_dst_port)`.  Matching messages are freed (counted as
  `dropped`).  Non-matching pass through to UDP unchanged
  (counted as `passed`).
- `PF_T_SET_REQ` / `PF_T_STATS_REQ` are pktfilter's own control
  primitives -- consumed at the module, replies (`PF_T_SET_ACK`
  / `PF_T_STATS_RES`) putnext UP to the head.
- Everything else (`T_BIND_REQ`, `M_DATA`, `M_IOCTL`, ...) is
  passed through unchanged so the bind/unbind handshake and any
  other unrelated control traffic still reach UDP.

pktfilter's rput is pure passthrough.  Inbound packets reach UDP
via IP's demux `put()` directly into UDP's rq, bypassing pktfilter
entirely -- a deliberate consequence of the multiplexor model.
Inbound filtering belongs at a different hook point (a future
`ip_hook_input` or a pktfilter pushed on `ip_ctl_sd` itself).

`test pktfilt` exercises the full push-configure-drop-pop cycle
and is the regression test that proves: a third-party STREAMS
module written long after the stack was built can slot in at
runtime, observe and modify outbound traffic, expose its own
control protocol via M_PROTO, and be taken out via I_POP, which calls
the module's `qi_qclose`, so that its own memory comes back.  That
property is what justifies the per-packet putnext cost.

### SLIP (not built)

`uts/os/net/slip.c` is a SLIP framing module (RFC 1055) pushed on a serial
line and linked under IP, the way Solaris `slattach` does it.  It needs the
second serial port of the Raspberry Pi 3, whose drivers are now in
`attic/raspi3b/`.  On `virt`, `uts/virt/slip-stubs.c` takes its place, so
there is no `slip0`, and `/proc/slip` says "slip not initialised".

`ip_attach_stream(struct stdata *, struct netif *)` in `ipv4.c`, written for
it, is how `eth0` is linked under IP today: a driver builds its own stream
and passes it in.

### Not yet

- TCP keeps no data that comes early, so after a loss the sender repeats all of it.  It does not ask a
  full receiver whether there is room again: ADR-0012 proposes the fix.
- Inbound filter hook (would mirror outbound for the symmetric shape Solaris
  IPFilter has).
- Interrupt-driven serial input: `uart_rx` looks at the PL011 once per tick.

## Signals

Per-thread state: `sig_pending` (bitmap), `sig_mask` (blocked bits),
and `sig_actions[NSIG]` (per-signal disposition, lazy-allocated on
first `sigaction()` call so threads that never install a handler pay
nothing).  POSIX numbering (SIGHUP=1, SIGINT=2, SIGKILL=9, SIGSEGV=11,
SIGTERM=15, …).

Delivery happens on the way back to user mode: `check_signals(tf)` runs
in `trap_dispatch` after a system call, a fault, or an interrupt that came from user mode
(ADR-0009).  After an interrupt `signal_waits` looks first, on whichever CPU it is; only when there
is a signal does the thread move to the first CPU, as for a system call.  So a program that never calls
the kernel gets its signal at the next clock tick.  `check_signals` walks `pending & ~mask | pending & SIGBIT(SIGKILL)` — so
SIGKILL ignores the mask — picks the lowest bit, then takes one of:

- **`SIG_DFL`**: terminate (for `SIG_FATAL_MASK` signals), stop (for `SIG_STOP_MASK`; see "Jobs"
  below) or drop.
- **`SIG_IGN`**: drop, clear pending bit.
- **user handler**: `sendsig(tf, sig, handler)` rewrites the trap
  frame so ERET vectors into the handler with `x0 = signo` and `x30`
  pointing at a kernel-emitted trampoline.

SIGSTOP is like SIGKILL: no mask, no handler.

### sendsig / sigreturn frame surgery

`sendsig` carves a `struct sigframe` off the top of the user stack
(16-byte aligned), populated with:

- A two-instruction trampoline:
  ```
  MOVZ x8, #SYS_sigreturn
  SVC  #0
  ```
- The signal number (for debug).
- The saved `sig_mask`.
- The full saved trap frame (`x[0..30]`, `sp_el0`, `elr`, `spsr`).

The user region is mapped RWX (see `uts/aarch64/mmu.c`), so
executing the trampoline from stack is legal.  We do `DC CVAU` +
`IC IVAU` + `DSB` + `ISB` against the trampoline address after
writing, so real hardware sees the new instructions; QEMU TCG
doesn't strictly need it.

When the handler returns (`ret` → `x30` → trampoline), the trampoline
issues `SYS_sigreturn`.  That syscall is special-cased in `trap.c`
before generic dispatch because it has to mutate `tf` in place:
`sys_sigreturn_impl(tf)` copies the saved state out of the user
sigframe back into `tf`, restores `sig_mask`, and returns `tf->x[0]`
so the standard `tf->x[0] = dispatch(...)` assignment in trap.c is a
no-op.  `check_signals` is skipped on the way out — kicking another
delivery here would loop endlessly if the same signal is still
pending.

If the thread has FP state, the frame is followed by a
`struct fpsimd_state` copy (`sigframe::has_fp`), and sigreturn loads it
back.  If only the handler used FP, sigreturn zeroes the registers.
With SVE state (`has_fp` is 2) the SVE registers follow, 8736 bytes.

The frame lives in user memory, so sigreturn trusts none of its
privileged content: from the saved SPSR it takes only the NZCV flags.
The exception level and interrupt masks stay as the hardware recorded
them for the sigreturn SVC itself.

### Masking

`sa_mask` (caller-supplied) + `SIGBIT(sig)` (the signal itself) are
ORed into `sig_mask` before vectoring into the handler.  Sigreturn
restores `sig_mask` from the sigframe.  SIGKILL is never blockable
or catchable — enforced in both `sys_sigaction` (rejects the install)
and `check_signals` (OR-merges SIGKILL bits past the mask).

### sigprocmask / sigsuspend

`sys_sigprocmask(how, set, oldset)` does the obvious thing -- read
and modify `sig_mask` per SIG_BLOCK / SIG_UNBLOCK / SIG_SETMASK,
silently dropping SIGKILL out of any incoming mask.

`sys_sigsuspend(mask)` is the atomic "swap mask, wait for a signal,
restore mask, return -1" primitive POSIX needs for race-free signal
handling.  The mask-restore is *not* done in the syscall body --
that bug is what tanked the first masktest implementation, where
the mask got restored before `check_signals` had a chance to
deliver and the signal got re-blocked.  Instead, `sigsuspend`
stashes the pre-call mask in `sig_saved_mask` and sets
`sig_mask_save_pending`.  Then:

- If a handler is installed, `sendsig` populates the sigframe's
  `saved_mask` from `sig_saved_mask` (not the current `sig_mask`),
  clears the pending flag, and `sigreturn` later unwinds to the
  pre-call mask -- so the user sees `sigsuspend` return -1 with
  the original mask back in place.
- If no handler ran (signal was SIG_IGN'd, or the wake was
  incidental), `check_signals` restores `sig_mask` directly from
  `sig_saved_mask` at the end of its loop.

### `SA_RESETHAND` (one-shot delivery)

`sa_flags` has one bit defined so far: `SA_RESETHAND = 0x04`.  When
`sendsig` delivers via a handler whose disposition carries this
flag, the disposition is reset to `SIG_DFL` immediately after the
sigframe is built.  A second occurrence of the same signal takes
the default action.  The EL0 fault path uses this internally to
deliver SIGSEGV one-shot (see below); user code can also set it on
its own `sigaction()` if it wants the same semantics.

### EL0 faults and SIGSEGV

A synchronous fault from EL0 (NULL deref, unmapped access, etc.) never
panics the kernel; it becomes a SIGSEGV for that thread.  A fault in the kernel does
panic, with one exception: a copy from or to a program (next section).  `trap_dispatch` checks
whether the thread installed a SIGSEGV handler and, if so, sets
`SA_RESETHAND` on the action, marks SIGSEGV pending, and falls
through into `check_signals(tf)`.  The handler runs exactly once
-- if it returns into the faulting instruction (sigreturn restores
the saved `tf->elr`), the re-fault hits a fresh `check_signals`
which sees `SIG_DFL` and kills the thread cleanly.  Without the
auto-reset we'd loop in the fault forever.

If no handler is installed, `check_signals`
takes the default action (terminate) on the still-pending SIGSEGV.

### Copies between a program and the kernel

The kernel runs on the page table of the program that called it, so it could follow the program's
pointers directly.  It must not (ADR-0008).  `copy_from_user`, `copy_to_user` and
`strncpy_from_user` in `uts/os/core/uaccess.c` do it, in two steps:

1. The address has to lie in one of the windows above, else -1.
2. `t_lofault` in the thread gets the address `ucopy_fault`, and `ucopy` or `ucopystr`
   (`uts/aarch64/copyinout.S`) copies.  When there is no memory, `trap_sync` finds the note, lets the
   thread go on at `ucopy_fault`, and the copy returns -1.  SVR4 does the same in `copyin` and
   `copyout`.

`trap_dispatch` puts the note away while an interrupt is served, so any other fault in the kernel
still panics.

`read`, `write`, `putmsg` and `getmsg` of a file system or a stream are also used by kernel threads, with
addresses of the kernel.  They call `copy_from_caller` and `copy_to_caller`, which look at
`syscall_from_user`.  A system call that itself reads a file into the kernel, as `execve` does, uses `kread`.
When a copy fails halfway through a stream message, the message stays in the queue.

### The numbers of threads

Every thread has a number (`tid`), and the number of a program is that of its first thread.
kappara gives the numbers as Unix gives process numbers (ADR-0020).  `tid_assign` in
`uts/os/proc/sched.c` counts `mpid` up from 1, begins again after 29999 (`MAXPID` is 30000), and
skips a number that is in use.  That is `newproc` of Research Unix.  The 30000, and skipping the
number of a living process group, came with the Seventh Edition, and System V Release 4 kept
both.  In use is the number of a thread that is there, of a process group or session that such a
thread is in, and of an end that nobody has asked for yet.

`tid_table` has 256 places (`KSCHED_NTHREAD`) for the threads that are there at one time, from
`kthread_create` until the thread is reaped.  The place of a thread is its number modulo 256, so
`kthread_find` is one step, and a number whose place is taken is skipped as well.  System V
Release 4 chains the numbers that share a hash value (`prfind`) and so has no such limit.
kappara has no chains, and memory ends before 256 threads do.  When all places are taken,
`kthread_create` gives NULL: `fork`, `execve` and `sys_spawn` return -1 and give back what they
had made so far.

A number comes again after about 30000 starts.  A program that keeps a number that long can meet
another thread under it, as in Unix.  `/proc/ps` lists by rising number, so after the numbers
began again a higher number no longer means a later start.

### `sys_wait(tid)` and `thread_exit_wq`

Minimal "wait for a thread to exit" primitive.  A global
`struct wait_queue thread_exit_wq` lives in `uts/os/proc/sched.c`.
`kthread_exit` sets `me->state = KT_DEAD` under `to_reap_lock` and
then calls `kthread_wake_all(&thread_exit_wq)` -- in that order, so
a waiter racing `kthread_find` after the wake observes
`state == KT_DEAD` (which `kthread_find` filters to `NULL`) and
returns instead of sleeping again with nobody left to wake it.
`sys_wait_impl` loops: take `thread_exit_wq.sq_lock`, then
`kthread_find` → if gone, return its exit status; if a fatal signal landed,
return -1 (EINTR shape); otherwise
`kthread_sleep_on_locked(&thread_exit_wq, flags)` -- which atomically
links onto the queue and releases `sq_lock` after `context_switch`
commits sp.  `kthread_exit` sets `state=KT_DEAD` AND wakes any
waiters under the same `sq_lock`, so the check-then-sleep window is
closed: a waiter either sees the new state under its `sq_lock`
acquire or it sleeps and is woken under the exiter's `sq_lock`.

What a thread ended with is kept until a `wait` asks for it.  `kthread_exit` puts the number and
the value into `zombies`, a table of 256 (`KSCHED_NZOMB`), and `sys_wait_impl` takes them out
with `kthread_exit_status`.  In Unix the process itself stays for that, as a zombie in the process
table, and only its parent may ask.  In kappara every thread may ask for every thread, so nothing
says who will: only the number and the value stay.  When all 256 are in use, the one that has
waited longest goes.  `wait` returns -1 for a number that kappara does not know, and so for a
second `wait` for the same thread.  `kill` returns -1 for such a number as well, and the kernel
prints nothing.

`waitpid(tid, status, options)`, call 47, says more: which signal ended the program, that it was
stopped (`WUNTRACED`), that it goes on (`WCONTINUED`).  With `WNOHANG` it answers at once.  The
status word is that of System V Release 4.  It needs a number, as `wait` does, because there are no
children to ask about.  The shell uses it for its jobs.

### Ctrl-C and Ctrl-Z → SIGINT and SIGTSTP

`ldterm`, the line discipline on the stream of each terminal, makes the signals while its `ISIG`
flag is on: SIGINT of Ctrl-C, SIGQUIT of Ctrl-\, SIGTSTP of Ctrl-Z.  It throws away what was typed
of the line, and shows the key as `^C` when `ECHO` is on.  `tty_signal_fg_pgrp` sends the signal to
the process group in front of that terminal, or to its last reader when no group was set.  Until a
terminal is open, `uart_rx_main` (`uts/os/io/stream_head.c`) sends a SIGINT to the reader of
`/dev/console` itself.

`ldterm` starts raw, because the shell edits its line itself.  The shell sets
`ICANON | ECHO | ECHOE | ECHOK` with `TCSETA` while a program runs, as Unix
shells with line editing do.  When `ICANON` goes off, a line that was begun is
sent up as it is, so typing ahead loses nothing.  Programs use
`tcgetattr` and `tcsetattr` from `<termios.h>`.

One flag belongs to the driver: `EXTPROC`, as in BSD, says that the other side edits
and shows the line itself.  `nc` on a laptop does: its terminal sends whole lines, with a
bare LF, and has shown them.  `telnetd` tells `ldterm` with an `M_CTL` message
(`tty_remote_extproc`), much as SVR4's ldterm learns it with `MC_NO_CANON`.  Then neither
`ldterm` nor the shell echoes.  A telnet client answers our options and sends each key, so
it gets the echo from here.  `vi` and `kc` look at the flag too: they need each key at once, and
say so instead of drawing their window.

`kthread_signal` does the work: it sets the pending bit and, if the
target is `KT_BLOCKED`, surgically extracts it from the wait queue
and marks it READY.  The blocked `stream_read` returns -1 (EINTR
shape) and `check_signals` on the way back delivers SIGINT to
the user handler if one is installed, or takes the default action
(terminate) otherwise.

`user/init.c` installs a SIGINT handler in `_start` that prints
`^C\r\n` and sets `sigint_pending`; `read_line` checks that flag at
the top of every loop iteration, clears its buffer, and re-prompts
— so the shell feels like bash on a partial input.

kc lives in the shell's address space.  It ignores SIGINT while it runs and puts the shell's
handler back at the end.  vi and ked are programs, and ignore it too: Ctrl-C does nothing in an editor.

### Jobs: the group in front, and stopping

The shell's side, `&`, `fg` and the others, is in [`SHELL.md`](SHELL.md), "Jobs".  ADR-0030 says why
it is made this way.

- **The group in front.**  A terminal belongs to the session of the shell that first gave it a group
  with `tcsetpgrp`, and one process group is in front.  Before a program of that session reads the
  terminal or changes its settings, `tty_access` (`uts/os/io/tty.c`) looks whether its group is in
  front.  If not, the group gets SIGTTIN or SIGTTOU and stops there.  In System V Release 4 this is
  `straccess` in the stream head.
- **A group has several programs, and a program several threads.**  In Unix a signal goes to a
  process.  In kappara each thread has its own signals, so `kthread_signal_pgrp` gives it to every
  thread of the group.  One exception: when a thread of a program has said what happens with this
  signal, those that have said nothing are left out.  Otherwise Ctrl-C would end them behind the
  back of the thread that has a handler for it.  `setpgid` moves a program with all its threads.
- **Where a thread stops.**  On the way back to user mode, or where it sleeps.
  `kthread_sleep_sig` is the sleep for whatever may take long, such as `read` of a terminal or a
  pipe, `poll`, `wait` and `sigsuspend`: a signal that stops the thread stops it there, and after SIGCONT it
  sleeps on, so the call does not end with an error.  A thread that waits for the disk stops only
  when that is done.  These are `issig` and `stop` of System V Release 4.
- **SIGCONT and the four signals that stop cancel each other**, as in 4.2BSD.  SIGCONT ends a stop
  whatever the program has said about it, and its handler, if there is one, runs then.
- **The group of a job.**  In other Unix systems a program puts itself into its group between `fork`
  and `exec`.  Here `execve` starts the program beside the caller, and there is no such moment.  So
  the shell goes into the new group itself, starts the programs, which are born in it, and goes
  back (`job_run` in `user/init.c`).  Moving a program after its start is too late when it has
  started another one already, or when Ctrl-C came.  The number of such a group is above those
  that programs have.
- **When the line of a terminal is gone** (`tty_hangup`, at the end of a telnet connection), an
  `M_FLUSH` message goes up its stream, and what was typed and not read yet is thrown away.  Then
  the group in front and the shell get SIGHUP, and the shell sends it on to the jobs that are
  stopped.
- **A program hangs up** with the ioctl `TIOCCDTR`, which 4BSD made for modems ("clear data terminal
  ready").  The driver hands it to whoever carries the bytes of that terminal (`hangup_hook`), and
  `telnetd` ends the session as if the caller had closed it.  `exit` in the shell does that.

### The size of the window → SIGWINCH

Each tty keeps a `struct winsize` (`uts/os/io/tty.c`), as in SVR4 and BSD.  A program reads it with
the ioctl `TIOCGWINSZ` and sets it with `TIOCSWINSZ`, or with `tcgetwinsize` and `tcsetwinsize` from
`<termios.h>`; the stream head passes both down to the driver.  Rows and columns of 0 mean that nobody
knows the size.  A serial line begins so, and `stty rows N columns N` sets it by hand.  For a session
over telnet or `nc`, `telnetd` asks the terminal at the other end when the first key comes from there:
it sends the cursor far to the lower right and asks where it has stopped (`ask_size`), as `resize` of
the X Window System does.  The answer does not reach the shell.  When that window changes later,
kappara does not learn it.

In the iPhone app the size comes over the virtio console (`uts/virt/virtio_console.c`).  When the
device offers the feature bit 0, its configuration holds columns and rows, and a configuration
interrupt says that they changed.  The driver then calls `tty_set_winsize` for the four terminals of
the screen.  That function may run in an interrupt, so it only stores the two numbers and sends the
signal.  The memory in which the kernel remembers each terminal's screen (`uts/os/io/vt.c`, up to
132 columns and 60 rows) is fitted later, by `tty_fit`, when the terminal is written to or drawn again.
It follows the codes in the text.  A number in one, as in `ESC [ 5 @`, stops growing at five digits, so
that it always fits into an `int` (ADR-0043).
The text is UTF-8: a sign takes one place, however many bytes it has, and bytes that are no UTF-8 show
as U+FFFD.  A place is 4 bytes, with the colours (ADR-0042).  When a terminal is drawn again, the colour of
the next sign comes back too, and the cursor, or none if a program has hidden it (ADR-0046).

A new size sends `SIGWINCH` (28) to the foreground process group of the tty, or to its last reader
when no group was set, as Ctrl-C does.  Its default is to do nothing.  A thread that sleeps in `read`
on a stream is woken by a signal only when it has a handler for it, or when the signal ends it
(`signal_interrupts` in `uts/os/proc/signal.c`); `read` returns -1 then.  So a program that does not
care about the window is not disturbed.  `vi` and `kc` have a handler while they run, and draw again.

A program that takes the whole screen says so with `ESC [ ? 1049 h`, and gives it back with
`ESC [ ? 1049 l`, as for an xterm.  `vi` and `kc` do.  The kernel's copy of the screen keeps this
flag and sends it first when it draws a terminal again.  The app needs it: rows of such a screen are
not text to keep in the history, or to lay out again for another width.

### Trap-exit IRQ masking (a sharp edge worth knowing)

The `KERNEL_EXIT` macro in `uts/aarch64/vectors.S` and the body of
`aarch64_enter_userspace` in `uts/aarch64/switch.S` both do the
same ERET-back-to-user dance:

```
msr daifset, #2        @ mask IRQs across the rest of the epilogue
msr elr_el1, ...       @ write the user PC
msr spsr_el1, ...      @ write the user PSTATE
... restore GPRs ...
eret
```

The `msr daifset, #2` at the top is load-bearing.  Without it, an
IRQ taken between the ELR_EL1 write and the final ERET lets the
hardware overwrite ELR_EL1 with the resume-here kernel PC.  When
the nested IRQ's own `KERNEL_EXIT` eret's back, the outer
epilogue's final ERET reads that stale ELR_EL1 and lands EL0 at a
kernel address.  The symptom is an `ec=0x20` instruction abort
with `ELR == FAR == trap_tail+0xc`, killing the user thread with
SIGSEGV after a stress run of edit-and-save loops.

The SVC handler runs with IRQs on, though no other thread is switched in (`msr daifclr, #2`
inside `trap_dispatch`), so the path back into the epilogue
would arrive with IRQs unmasked.  `trap_dispatch` masks them before
`sched_leave_kernel`, and the mask in the epilogue is a second safeguard.  In
`aarch64_enter_userspace` it is the only one.

## The time of day

Decided in ADR-0041.  The kernel has one clock, in UTC, and knows nothing of time zones.

```
 clock chip      time server
     | once          | ntpd asks
     v               v
 the kernel's clock, always UTC      uts/os/core/clock.c
     |
     v        /etc/TIMEZONE
 C library <-------'                 lib/libc/src/calendar.c
     |
     v
 date, uptime, your programs
```

**The chip** is ARM's PL031 (`uts/virt/pl031.c`).  It counts the seconds since 1970.  The kernel asks
it once, at the start, and writes it when somebody sets the clock.  The device tree says where it is.
QEMU's machine and the app's have one.  AWS has none, so there it is 1970 until the first answer of a
time server.

**The clock** is worked out when a program asks: the time at the last change, and what the CPU's counter
has counted since then.  Nothing is done at the clock ticks, so an idle CPU can switch them off.

```c
int64_t clock_real(void)
{
	const int64_t d = clock_up() - since;	/* since the last change */
	return base + d + done(d);		/* and what adjtime has made up for */
}
```

| Call | Number | What it does |
|---|---|---|
| `clock_gettime` | 35 | `CLOCK_REALTIME` (0) is the time of day.  `CLOCK_MONOTONIC` (1) is the time since the start, which nobody can set: for measuring how long something takes |
| `clock_settime` | 51 | sets the time of day, and the chip |
| `adjtime` | 52 | lets the clock run 0.05 % faster or slower until so much is made up for.  The time never jumps and never goes back |

The kernel's own waits count ticks or look at the time since the start, so setting the time disturbs
nobody.

**`ntpd`** (`cmd/ntpd.c`) is a client of NTP version 4 in its simple form (RFC 5905, section 14).
`dhcpagent` starts it when the network has its address, as Solaris's starts `/etc/dhcp/eventhook`, so
nobody waits for the network by the clock.  Four times, two of kappara and two of the server, say how
far off the clock is.  Less than 0.128 s is corrected with `adjtime`, more is set at once.  `man ntpd`
has the rest.

**The calendar** is in the C library: years, months, weekdays, time zones and summer time.  A program of
System V finds the time zone in its environment, where `init` has put the line of `/etc/TIMEZONE`.
kappara's programs have no environment, so the library reads the file itself, when a program first
needs local time.  `make smoke-clock` compares the calendar with the one of the PC, for 4.7 million times
between 1970 and 2105.

## kallsyms + backtrace

A two-pass link.  Pass 1 produces an ELF; `tools/gen_kallsyms.sh`
nm's it and emits an .S file with a sorted (address, name_offset)
table plus a packed string blob.  Pass 2 links the populated table
into the `.kallsyms` section.

`.kallsyms` is placed after `.bss` in the linker script, so growing
it across passes doesn't shift any other section's symbols — the
addresses captured in pass 1 stay valid in pass 2.

`ksym_lookup(addr)` binary-searches; `kernel_backtrace_from(fp, lr)`
walks the AArch64 x29 frame chain.  `trap_dispatch` uses both on
unhandled faults so the panic dump tells you the function + offset.

## ftrace

Each C function has room for a call at its start, and `uts/os/core/ftrace.c` writes it there and takes it away while
kappara runs.  So every kernel can show which of its functions run, and while nobody asks, that costs one empty
instruction for each call.  Between the functions it writes down what happens: an interrupt, a thread that is woken, a
system call, a disk that is asked.  [`FTRACE.md`](FTRACE.md) has the commands and how it works.

## SMP

**The first CPU, the master, runs the kernel.  Up to three others
(`KSCHED_NCPU` is 4) run only programs, in user mode.**  This is how Unix first
used a second processor: the kernel needs no lock for each of its data
structures, because two CPUs are never in it at once.  Programs that compute,
such as an AI model, run in parallel; what they ask of the kernel is done one
after the other.  See ADR-0006.

How a thread moves:

- The timer stops a program in user mode: `trap_dispatch` sets `t_in_user`,
  and as long as it is set, any CPU may go on with the thread.  Everything
  the thread needs is in its trap frame and its `struct kthread`.
- It makes a system call or faults on another CPU: `sched_enter_kernel` puts
  it into the queue without `t_in_user`, and only the master takes it.
- The system call ends: the thread stays on the master, unless something else
  waits for it.  Then `sched_leave_kernel` lets any CPU have the thread.

Each core has its own `struct cpu` (the Solaris `cpu_t` shape) stored in the
static `cpus[4]` array in `uts/os/proc/sched.c`; TPIDR_EL1 on each core
holds the address of its slot.  `curcpu()` is a single `mrs` instruction.

### Starting the others

`smp_start_cpus` in `uts/os/main.c`, for each CPU that the firmware knows
(`psci_cpu_exists`):

1. a kernel stack, cleaned out of the cache because the new CPU starts
   with its own cache off;
2. `sched_cpu_prepare`: an idle thread, which stands for what the CPU does
   until it takes a first program;
3. `psci_cpu_on`: the CPU starts at `secondary_start` (`uts/virt/boot.S`), at
   the exception level the kernel was entered at, and drops to EL1;
4. `secondary_main`: MMU, vectors, then `sched_cpu_start` with FP control,
   GIC interface and timer, and the idle loop.

The master waits up to a second for each to report.  `smp: 4 CPUs` in the boot
messages and `/proc/cpuload` say how many run.  `make run SMP=1` starts one.

### The queue and the classes

There is one dispatch queue, that of the master.  It is an SVR4 `disp_t`:
one FIFO per priority level guarded by `cpu_disp_lock`.  Priorities are
`0..KSCHED_NPRI-1` (64 levels); the active-priority bitmap `cpu_qactmap` is a
single `uint64_t`, so the highest priority is one `__builtin_clzll`.
`cpu_maxrunpri` caches the same value, `cpu_nrunnable` counts the threads and
`cpu_nmovable` those that any CPU may take.  The master takes the first
thread; another CPU takes the first with `t_in_user`.

Priorities are driven by a scheduling-class layer (phase 4).  Three
classes ship today.  The kernel's threads are in the first, and all programs in one
of the other two:

* **`SCLASS_SYS`** -- every kernel-only kthread (`uart_rx`, idle, ...).
  Fixed at `KSCHED_PRI_SYS_DEFAULT = 60`,
  no quantum tracking; SYS threads run until they yield or block.

  **Pollers must block, not tight-yield.**  A SYS thread that loops
  `for(;;){ poll(); kthread_yield(); }` ping-pongs with any other
  SYS peer at the same priority and starves TS-class user threads
  forever -- the dispatch queue always has a pri-60 entry available
  so the pri-30 user-init shells never get scheduled.  This was the
  canonical "telnet-shell never responds" bug.  Pollers (`tcp_rtx`, `uart_rx`;
  not yet `ena_rx`) now sleep on `sched_tick_wq` -- a broadcast wait queue woken once
  per
  `sched_tick` (100 Hz).  They run at most once per tick when
  there's work to do, leaving the rest of the tick for TS threads.

* **`SCLASS_TS`** -- the user-space (EL0) threads, and what kappara starts with.  Driven by an
  inlined `ts_dptbl` row: each thread carries a `t_quantum_left`
  countdown reloaded to `TS_QUANTUM_TICKS = 5`, ticks of 10 ms.
  `cl_tick` takes off what the thread has used; on hit-zero the thread's priority is
  demoted by `TS_DEMOTE_STEP = 5` (floor 0).  `cl_wakeup` snaps
  priority back to `KSCHED_PRI_TS_DEFAULT = 30` and reloads the
  quantum -- I/O-bound threads stay at high priority, CPU-bound
  threads drift downward.

  **The most urgent thread has a CPU, and has it at once
  ([ADR-0076](adr/0076-the-most-urgent-one-has-the-core.md)).**  When a thread enters the queue
  that is more urgent than the one on the master, `dispq_push_locked` sets the master's
  `cpu_runrun`.  For the other CPUs `dispq_notify` calls the one with the least urgent thread.
  Who has to leave before its quantum is over goes to the front of its row (`t_front`) and keeps
  the rest of the quantum.  Who has used it up (`t_back`; Solaris: `TSBACKQ`) goes to the end, or
  goes on when nobody in the queue is as urgent.  Between threads of the same priority the master
  changes at each tick, the other CPUs when a quantum is over.  The master also gives way to a
  less urgent thread that needs the kernel, because no other CPU can run that one.

  **A late clock interrupt counts for all that are missing
  ([ADR-0071](adr/0071-a-late-clock-counts-for-what-is-missing.md)).**  `sched_tick` asks
  `cntpct_el0` how many ticks are over since the last interrupt on this CPU.  That is 1, and
  more where a busy PC wakes QEMU too late.  The turn, the load average, TCP's timers and the
  memory cleaner all count that number, not the interrupts.  For its turn a thread pays only
  for the ticks in which it had the CPU, and for one at least.

  **A thread that waits for a CPU gets its priority back (ADR-0025).**
  Once a second `sched_tick` on the master
  calls `ts_update`, which walks the rows of the queue below
  `KSCHED_PRI_TS_DEFAULT` under `cpu_disp_lock`.  It counts every TS
  thread it finds there in `t_dispwait`, which goes back to 0 when the
  thread wakes from a sleep or has used up its quantum.  A thread that it
  finds for the second time has had less than 50 ms in a second or
  longer: it leaves its row and is queued again at priority 30 with
  a new quantum, behind the threads that have 30.  This is `ts_update`
  of System V Release 4 with `ts_maxwait` = 1 second and `ts_lwait` = 30
  for every row, kept as two constants (`TS_MAXWAIT`, `TS_LWAIT`) and
  not as a table.  kappara has no callout table, so `sched_tick` looks at
  the clock for the second itself.  It does not count 100 interrupts for
  it, because those may come late ([ADR-0069](adr/0069-a-second-is-a-second.md)).
  Without `ts_update` a thread that had computed waited for
  the kernel as long as threads that sleep often kept the first CPU
  busy at 30; `test turn` measures that wait.

  **Busy threads walk down again each second (ADR-0033).**  The same look
  gives every other TS thread below `TS_BUSY = 25` that priority and a new
  quantum.  Its `t_dispwait` counts on.  A thread that has a CPU is not in
  the queue: `ts_update` lifts it where it is, at the same moment, so none of
  those that waited displaces it.  25 is one
  step below a thread that slept, which therefore still goes first.  In
  the table of Solaris `ts_maxwait` is 0 for all rows but the last: there
  every thread that waits goes up each second, as high as one that slept.
  `test queues` follows the threads down and up.

* **`SCLASS_EEVDF`** -- the same threads by another rule: each gets the same CPU time
  (ADR-0034).  The rule, with an example, and what kappara needs besides are told at the
  top of `uts/os/proc/eevdf.c`, and in other words by `man scheduler`.

  All its threads have priority 30 and stand in that one row in the order of their
  deadlines (`eevdf_insert`).  `dispq_pop_locked` does not take the first of this row, it
  asks `eevdf_first`, which can also answer that the thread on the CPU goes on.
  `t_quantum_left` and `ts_update` have no part in it.

  A thread has an account (`t_got`), a request (`t_from`, `t_till`) and the time that it
  mostly needs before it sleeps (`t_need`), all in ticks of `cntpct_el0`.  Nobody adds the
  time to the accounts of the threads that run.  There are two clocks, one for the first
  CPU and one for the others, which `eevdf_look` moves on before a CPU changes its thread,
  and `cpu_took` is what the clock said when the thread got the CPU.  So the average of
  all accounts is one sum and one division however many threads there are.

  Those clocks stand still while nobody waits.  The piece of a thread on a CPU goes by all
  the same, in real time since `cpu_since` (`left`), and when it is over the next request
  begins (ADR-0040).  The deadline of such a thread is its account and what is left.

**The programs change their class at once.**  `defaultcid` is the class that a program's
new thread gets before it is queued, in `sys_execve`, `sys_fork`, `sys_spawn` and at the
start of the login shells: `kthread_create_no_dispatch`, then `kthread_setclass`, then
`kthread_dispatch`.  (`kthread_create` queues it at once, as a thread of the kernel, at 60.)
`sched_use` changes it.  Under `cpu_disp_lock` it takes all threads of programs out of the
rows, gives them and those that run or sleep the other class, begins the accounts when that is
EEVDF, and puts them back in the order in which they stood.  It is kernel code, so no thread is
made or ends meanwhile.  The clock on another CPU goes on, though.  So `class_tick` holds the same
lock while it looks up the class of its thread and calls `cl_tick`: without it, a tick for the old class
wrote its priority into a thread that had the new one already, 28 times in 500,000 changes (ADR-0035).
`switch_to_next` counts such threads, and the next change says it on the console, where `make test`
looks for it.  `sched_use` is called by the system call `priocntl` (48) with Solaris's function
`PC_SETDFLCL`, which `dispadmin` uses.

**The choice is kept in `/etc/scheduler.conf`** (ADR-0036).  `dispadmin -d` writes the file: all of
it under another name, then `rename`.  At the start the first shell runs `dispadmin -u`, which takes
the class from the file, and waits for it before it starts the daemons.  For the key in the app the
thread `monitor` runs `dispadmin -d`, so there is one way to change the scheduler and to keep it.

`switch_to_next` holds `cpu_disp_lock` while it takes the next thread; IRQs
stay masked throughout.  The outgoing thread goes into the queue only after
`context_switch` has saved it, because another CPU may take it at once.  When
the queue has nothing for this CPU, the current thread goes on if it may, and
otherwise the idle thread runs.  Its first argument says why the thread leaves: `SLEEPS`,
`GIVES_WAY` (`kthread_yield`), or `GOES_ON`, when it was interrupted or needs another CPU.
For a thread of a program that makes a difference: who was interrupted may stay.  With EEVDF
who gives way goes behind the last deadline.

**The record of the steps (ADR-0032).**  `/proc/dispq` shows what the scheduler did.
`disp_note` writes a step down where it is made: in `dispq_push_locked` when a
thread enters a queue, and in `switch_to_next` when one leaves its CPU and when
one gets it.  Both hold the master's `cpu_disp_lock` there, so the record has no
lock of its own.  `intr_begin` takes that lock to write down an interrupt (ADR-0047).  What comes of it,
threads in a queue or another thread on the CPU, `disp_write` adds to that step (`cpu_intr_step`).  The
step of a thread that it put into a queue says which kind of interrupt it was (ADR-0052).  And before one
CPU calls another, `call_core` leaves its number in `cpu_caller` of that one, for the step of the interrupt
(ADR-0053).  So nobody has to work that out from the times.  The record is for `cat` and for kappara's own tests:
Snapshot in the app takes the lines of ftrace (ADR-0074).
A step is 16 bytes (`struct disp_step`), half of them for EEVDF, and the 2,048 of a record
are the array in `disp_record`.  Its `on` is 0 until somebody looks, and again
when the array is full; a step then costs a look at that one word.  `disp_end` and
`disp_begin` are the two halves of a look.  When the programs change their class, a record
that is on begins anew, for it tells of one class only.  `disp_now` is the look for `/proc/runq`:
who runs and who waits, without a record.  Each step says where the thread is
(`enum disp_mode`): its class and `t_in_user` tell.  On the master that changes
without a step, so `sched_tick` compares it with what the record said last
(`disp_tick`).

### Idle CPUs

`c->cpu_idle` is owned by its CPU and never enters the queue
(`KSCHED_PRI_IDLE = -1` is only a marker).  `sched_idle_loop` looks into the
queue and sleeps in WFI.  An idle CPU other than the master switches its timer
off, so it costs the host nothing.

Whoever queues a thread calls `dispq_notify`: it sends an interrupt to a
sleeping CPU, the master last, or to the master if only that may run the
thread.  When no CPU sleeps, it goes to the one with the least urgent thread, if one
that waits is more urgent.  No wake-up is lost: the queue is changed before `cpu_idling` is read
here, and `cpu_idling` is set before the queue is read there, with IRQs masked
until WFI.

### What goes to every CPU

- **Pages.**  Each CPU keeps translations of its own.  `mmu_vmap_unmap_user_4k`
  takes the page out for all of them (`tlbi vaae1is`) before it frees it,
  because another thread of the process may run elsewhere.
- **Instructions.**  New code is made visible with `ic ialluis`.
- **Ticks do not.**  Clocks, STREAMS service procedures, TCP timers and the
  threads that wait for a tick are work of the master; elsewhere the tick only
  counts the time of the running program.  The virtual network card, the model device
  and the virtio console interrupt the master.  ENA is polled, virtio-blk and NVMe are
  waited for in a loop, and the serial port is looked at once a tick.

`cmd/test cpus` checks all of this from user mode: threads that calculate while
they move between CPUs, two that take turns without the kernel, a page
that is freed while another CPU uses it, and how much faster all CPUs are than
one.

### GIC v3 (QEMU virt + AWS Graviton)

Interrupts are routed through an ARM GIC v3.  The distributor
(`uts/virt/gic.c`) and the per-CPU redistributors are MMIO; the CPU
interface is sysreg-only (ICC_IAR1_EL1, ICC_EOIR1_EL1, ICC_SGI1R_EL1
etc.).

Base addresses come from ACPI (UEFI boot) or compile-time constants
(QEMU `-kernel`):

| Region          | QEMU virt          | Source            |
|-----------------|--------------------|-------------------|
| Distributor     | `0x08000000`       | `PLAT_GIC_DIST_BASE`  |
| Redistributors  | `0x080A0000+`      | `PLAT_GIC_REDIST_BASE` |

**Graviton/ARE_NS constraint.**  UEFI leaves `GICD_CTLR.ARE_NS = 1`
(affinity routing enabled).  The GIC v3 spec (ARM IHI0069F §8.2.1)
makes clearing `ARE_NS` UNPREDICTABLE; Nitro's virtual GIC enforces
this and resets the guest on the offending write.  `gic_dist_init()`
must never write 0 to `GICD_CTLR` — only ever set bits (ARE_NS |
ENGRP1_NS).

**UEFI handoff disables the distributor.**  EDK2's `ArmGicDxe`
registers an ExitBootServices handler that disables the distributor
group enables and puts the redistributor to sleep
(`GICR_WAKER = 0x6` observed under AAVMF) on handoff.  With
`EnableGrp1NS` clear **no interrupt in the system fires** — no timer
tick, no virtio IRQ — while the boot still appears to succeed because
init is polling/yield-driven.  The visible symptoms are a
non-interactive console (`uart_rx_main` parks on `sched_tick_wq`
forever) and `DHCP no OFFER` (replies land in the RX used ring but
the IRQ never drains them).  `gic_dist_init()` on the ACPI path
therefore read-modify-writes `GICD_CTLR` to restore
`ARE_NS | ENGRP1_NS`, skipping the write when UEFI already left them
set (never writes 0 — see the constraint above).  Per-SPI config from
UEFI survives handoff; `gic_enable_irq()` fully configures any SPI a
driver asks for (group, priority 0xa0, `GICD_IROUTER` to CPU 0,
enable).

**UEFI prepares only the CPU that it ran on.**  The firmware sets the
group, enable and priority registers of that CPU's redistributor.
AAVMF leaves the redistributors of the other CPUs as they are after a
reset, and the kernel enables group 1 only.  So neither the timer nor
SGI 0, with which the first CPU wakes another one, arrived there:
`/proc/cpuload` showed those CPUs idle with no time at all, every
program ran on the first, and the self-test `cpus` failed
(`make smoke-ami`).  `gic_cpu_init()` therefore reads `GICR_IGROUPR0`
on every CPU but the first, and sets the registers itself unless it
reads `0xffffffff`, which is what a prepared CPU shows.  The first CPU
writes nothing there under UEFI: the comment in the code says that on
EC2 such a write reset the machine.  Whether EC2's firmware prepares
the other CPUs is not known; when it does, nothing is written for
them either.

**Init sequence** (`gic_dist_init()` then per-CPU `gic_cpu_init()`):
1. Set base addresses (ACPI or platform constant); map MMIO with
   `mmu_map_device_1gb` if the address is 0x80000000 or higher.
2. Disable all SPI enables (GICD_ICENABLER) and assign Group 1 NS
   (GICD_IGROUPR); set priorities to 0xa0.
3. Write `GICD_CTLR = ARE_NS | ENGRP1_NS`.
4. Wake redistributor: clear `GICR_WAKER.ProcessorSleep`, poll until
   `ChildrenAsleep = 0` (1-second CNTPCT-based timeout).
5. Configure SGI/PPI group + priority via redistributor SGI bank.
   Started by UEFI, only on a CPU that the firmware did not prepare
   (below).
6. Enable sysreg CPU interface: `ICC_SRE_EL1.SRE = 1`.
7. `ICC_PMR_EL1 = 0xff`, `ICC_BPR1_EL1 = 0`, `ICC_IGRPEN1_EL1 = 1`.

**Idempotent guard.**  `gic_dist_init()` checks a `gic_dist_inited`
flag; the second call (from `timer_init`) is a no-op.  `kmain` calls
`gic_dist_init()` early — after `pmm_init`, before `user_init()` —
so the distributor is programmed before `user_init()` can remap any
2 MB VA window that might alias the GICD physical address.

### From an interrupt to its handler

`irq_dispatch` (`uts/virt/timer.c`) asks the GIC for the number of the interrupt.  The timer and SGI 0
stand there by name.  A driver has given its handler before, with `intr_add`: the number, who it is
(`enum intr_kind` in `include/kappara/arch/intr.h`) and the function, as with `ddi_add_intr` in
Solaris.  Only that function is called.

Around each handler are `intr_begin` and `intr_end` in `uts/os/proc/sched.c` (ADR-0047).  They count it
and its time, for each CPU, and take that time off the thread that it stopped.  A handler that gives
the CPU to another thread does not come back to `intr_end` at once, so `sched_preempt` and `sched_tick`
end its time before they do that (`intr_over`).  An idle CPU looks into the queue only after `intr_end`:
what it takes there is still written down as the work of this interrupt.

Where the sleep of a thread ends, `woken` looks whether a handler is at work.  If so, it notes the thread
for `/proc/intr` (ADR-0049).

### Per-CPU timer (GIC PPI 30)

The ARMv8 generic timer is per-core: `CNTP_CTL_EL0` / `CNTP_TVAL_EL0`
are banked per CPU.  The non-secure physical timer fires as **PPI 30**
(INTID 30) routed through the GIC.  `gic_enable_irq(30)` enables it
per-CPU via the redistributor SGI bank; `irq_dispatch` matches on
`intid == PLAT_TIMER_PPI`.

`timer_init_this_cpu()` (`uts/virt/timer.c`):
1. Calls `gic_cpu_init()`, and `gic_enable_irq` for the timer and for SGI 0.
2. Writes `CNTP_TVAL_EL0 = tick_cycles` and sets `CNTP_CTL_EL0 = 1`.

Core 0 calls it from `timer_init(hz)`, the others from `sched_cpu_start`.
`timer_tick_enable` switches the tick of one CPU on and off.

### IPI (GIC SGI 0)

Cross-CPU interrupts use **SGI 0** (software-generated interrupt,
`PLAT_IPI_SGI`).  `gic_send_sgi(cpu, 0)` writes `ICC_SGI1R_EL1` with
the target's Aff0 bit set; the GIC delivers INTID 0 to that CPU.

It has no payload: the interrupt means "look at the queue again".  On the
master `sched_ipi` switches threads if one waits, anywhere else if a more urgent one
does.  On a CPU that sleeps it ends the WFI, and the idle loop looks.

### UART kprintf lock

`uts/os/core/printk.c` holds the UART lock (`uart_acquire`, IRQs off) for the duration
of one `kprintf` call.  Without it, every CPU writes to
`uart_putc` concurrently and bytes from different lines interleave.
`kpanic` deliberately bypasses the lock and writes via `uart_puts_panic`: another CPU
may have crashed while holding the lock, and
the panic message must get out.

### What's still missing

| Gap                             | Notes                                       |
|---------------------------------|---------------------------------------------|
| The kernel on several CPUs      | Needs a lock for each data structure: STREAMS, VFS, kfs, buffers, TCP.  Worth it when system calls, not calculations, are what programs wait for |
| Per-thread CPU affinity         | None: a thread runs wherever a CPU is free  |
| Per-CPU `printk_buffered`       | The kprintf lock serialises but a CPU spinning waiting for the lock burns cycles -- per-CPU ring + a flusher would be lock-free |

## The language model in the system

kappara began as an operating system, and it still is one.  Since the model came, much of the
work is about a second question: how a language model becomes a part of an operating system,
and which model.  This section shows where the model sits, the two ways in which it is computed,
what each of them needs, and the code at each step.

Why things were decided is in [ADR-0005](adr/0005-model-in-the-kernel-file.md),
[ADR-0007](adr/0007-own-emulator-and-ai-device.md) and
[ADR-0014](adr/0014-the-model-answers-in-its-own-words.md).  How good and how fast the model is,
is in [`BENCHMARK.md`](BENCHMARK.md), and how `tellme` uses it in [`TELLME.md`](TELLME.md).

### What a model does, and what stays in kappara

A language model does one thing: it gets a text and says which piece of text is likely to come
next.  In five steps:

1. The text is cut into **tokens**, short words or parts of words.  Gemma 4 E2B knows 262,144.
2. Each token becomes 1536 numbers.
3. 35 **layers** change these numbers.  A layer first looks back at the tokens before it, and
   then it thinks: two big multiplications.
4. The numbers of the last layer give each of the 262,144 tokens a score.  The best one is the
   next piece.
5. That piece is added to the text, and it starts again, until the model ends its answer.

Steps 2 to 4 are arithmetic.  A token that is only read goes through the first 15 layers.  A
token that is written goes through all 35, and then all 1.2 GB of weights have been read and
multiplied.  Everything else is ordinary program code, and it is in `tellme` in every case:

```
  kappara:/# tellme how do i delete a folder
                     |
  +------------------v-------------------------------------+
  | tellme  (cmd/tellme.c)       an ordinary program, EL0  |
  |                                                        |
  |  pieces  cmd/tellme.c    the pieces of kappara's       |
  |                          texts nearest to the model's  |
  |                          words for the question, with  |
  |                          the values of /proc filled in |
  |  rules   cmd/rules.h     what the model is told        |
  |  wording cmd/wording.h   the model reads them, then    |
  |                          the question, and answers     |
  |  engine  cmd/bigmodel.h  the five steps                |
  |  device  cmd/devmodel.h  open, mmap, putmsg, getmsg    |
  +------------------|-------------------------------------+
                     |  system calls
  +------------------v-------------------------------------+
  | the kernel                                        EL1  |
  | /dev/weights  the weights as memory: cdevsw[33] with   |
  |               SVR4's d_mmap  (uts/os/io/modeldev.c)    |
  | /dev/model    a stream for asking: cdevsw[31],         |
  |               strhead -> model -> virtio_model         |
  +----------+-----------------------------+---------------+
             |                             |
     A  the weights are memory,     B  the machine computes
        and kappara computes           for kappara
```

The kernel never computes the model.  It would stop everything else for seconds, because only the
first CPU runs kernel code and nothing interrupts it there (ADR-0006).  What the kernel does is to
hand the model to a program, and there are two ways.

### Way A: kappara computes, on its own ARM processor

```
  +- kappara ----------------------------------------------+
  |  tellme                      up to 3 helper threads    |
  |  cmd/bigmodel.h    <-- a list of jobs, shared -->      |  EL0
  |  the SVE2 loops              (sys_spawn: same memory)  |
  |      |                                                 |
  |      |  reads the weights in its own address space:    |
  |      |  mmap("/dev/weights"), 3 GB at 0x2000000000,    |
  |      |  read-only, in blocks of 2 MB                   |
  |  ----|-------------------------------------------------|
  |  modeldev.c  model_mmap(): which memory is behind      |  EL1
  |  this offset?  Asked once, when the program maps.      |
  |  After that the kernel has no part in an answer.       |
  |                                                        |
  |  The weights are a segment of the kernel file.  They   |
  |  are in RAM at 0x60000000 before the first             |
  |  instruction, and the page allocator never gets them.  |
  +--------------------------------------------------------+
  |  the ARM processor: today the one that QEMU emulates,  |
  |  -cpu max, SVE2 with vectors of 2048 bits              |
  +--------------------------------------------------------+
```

This is `make run-big` and `make smoke-big` on a PC.  The model is all in kappara's hands: its
memory, its program, its threads on its CPUs.  It is the hardest test of the kernel, and it is
how the model first ran (ADR-0005).  Any number of programs can do it at the same time, since the
pages are read-only and shared, and each needs only its own working memory.

Its price is the processor.  Where that is emulated, every multiplication is emulated: on a PC
with 4 CPUs, QEMU reads 4.8 tokens a second this way and writes 0.85.  The same code, built for
that PC and run without an emulator, reads 270 and writes 26.  And the whole file must be in memory:
QEMU gets `-m 3584`, 512 MB for kappara and the rest for the model, which is 3 GB (2826 MB as the
kernel counts them, in units of 2^20 bytes).

### Way B: the machine computes, on the chip of the iPhone

```
  +- kappara, inside the app's emulator -------------------+
  |  tellme: text to tokens and back, and no arithmetic.   |  EL0
  |        putmsg(fd, &request)   getmsg(fd, &answer)      |
  |  ----------|------------------------^------------------|
  |  strhead       the stream head: a request is a message |  EL1
  |                of its own kind, M_PROTO                |
  |  model         the module, modeldev.c: is this a       |
  |                request?  One of a file is below at a   |
  |                time, the next waits on its queue       |
  |  virtio_model  the driver, virtio_model.c:             |
  |                vm_wput()   on the queue of the file    |
  |                vm_start()  into a place of the machine |
  |                virtio_model_irq()  the answer goes up  |
  +------------|------------------------^------------------+
               |  queue notify          |  interrupt
  +- the app: ios/emu, native code -----|------------------+
  |  virtio_model.c  model_thread(): one text has the turn |
  |  model.c    model_answer()                             |
  |             cmd/bigmodel.h, the NEON loops,            |
  |             on this thread and up to 3 helpers         |
  |                                                        |
  |  gemma4.model    mapped, 1.2 GB: the weights.  iOS     |
  |                  may drop its pages and read them      |
  |                  again.                                |
  |  gemma4.model.2  on storage, 1.8 GB: a row for each    |
  |                  token, read when that token comes     |
  +--------------------------------------------------------+
  |  the chip of the iPhone: NEON, dot product (SDOT)      |
  +--------------------------------------------------------+
```

In the iPhone app kappara runs in an emulator that was written for it, an interpreter, because iOS
allows an app neither the processor's privileged modes nor new machine code (ADR-0007).  An
interpreter is slow at arithmetic.  So the arithmetic leaves kappara: the emulator has a device
that no other machine has, and kappara has a driver for it.  A program asks at the level of
tokens, "read these four" and "what comes after this one", and not for single multiplications,
because all that is between two requests stays emulated.  The app answers with the same
`cmd/bigmodel.h`, compiled for the chip.

`/dev/model` is a stream like `/dev/tcp`, in two pieces (ADR-0019).  The driver at the bottom knows
the machine and nothing of programs.  The module `model` on top knows what a program may say and
nothing of the machine: pushed on a pipe it does the same, and the program at the other end can be
the one that computes.  The self-test uses it so.  `I_PUSH` and `I_POP` work on this stream as on
every other.

One request and its answer:

```
  tellme          kernel (CPU 0)         the app          the chip
    |                 |                     |                 |
    | putmsg(request) |                     |                 |
    |---------------->| model_wput: is it   |                 |
    |                 | a request?  vm_wput |                 |
    |                 | and vm_start: into  |                 |
    |                 | a place, notify     |                 |
    |                 |-------------------->| model_thread    |
    | getmsg() sleeps |                     | model_answer -->| 15 layers for
    |                 |                     |                 | a token read,
    |                 |                     |<----------------| 20 more for one
    |                 |<-- interrupt -------|                 | that is answered
    |                 | virtio_model_irq:   |                 |
    |<----------------| putnext, up         |                 |
    | getmsg() gives  | the stream          |                 |
    | the answer      |                     |                 |
```

An answer takes several hundred of these.  Reading goes four tokens at a time, and each token that
is written costs two requests: what comes next, and then read it.  kappara keeps its 256 MB of
memory, and the weights are outside it.  With the model before, SmolLM2, the owner's iPhone needed
24 seconds in UTM for an answer that read 36 tokens and wrote 13.  There the arithmetic is
emulated, as in way A.  The app needed 1.7 seconds.

`build/emu -model build/gemma4.model build/kernel.img` is the same on a PC, with the loops for the
PC's processor, and `make smoke-emu-model` tests it.  The PC with 4 CPUs reads about 250 tokens a
second this way and writes about 23, nearly what it does without any emulator.

**Several programs at the same moment.**  `/dev/model` is a clone node, so every program that
opens it has a stream of its own, and with it a text of its own in the machine (ADR-0015).  But
what the model keeps while it reads, 20 MB, is there once, and a change from one text to another
reads the whole text again.  So the machine stays with one text as long as its program keeps
asking, and a request for another text waits in the device (`model_thread` in
`ios/emu/dev/virtio_model.c`).  When the text in turn has not asked for a quarter of a second, or its
program has closed the file, the request that has waited longest gets the turn.  Hello and close
compute nothing and never wait.

Two questions that are asked at the same moment from two terminals both get their answer, one
after the other: in 7.5 to 9.8 seconds on a PC with 4 CPUs, where the two take 8.3 in a row.  Without the
turn the model would read a text again after every token of the other one: tried that way, the
second question had no answer after 4 minutes.  A program that waits shows nothing new meanwhile.  A
program that never pauses for a quarter of a second, as `modeld` during a benchmark, keeps the
turn until it does.

The queue to the machine has 32 places.  One more request waits on the write queue of its file in
the driver, and gets a place when an answer has freed one; the file that has waited longest comes
first (ADR-0019).  Tried with 40 files that were open at one time and had each sent a request
before one answer was read: all 40 got their answer, where the kernel before answered 32 and hung
up on 8.  The machine also keeps no more than 32 texts.  It takes one when it first hears of a
file, and the driver tells it of every close, so that the text is free again.  With more than 32
files that have asked and are still open, the requests of one more get an error from the machine
until another file is closed.

### Side by side

| | A: kappara computes | B: the machine computes |
|---|---|---|
| Where | QEMU on a PC: `make run-big` | the iPhone app; `build/emu -model` on a PC |
| Who multiplies | `tellme`, a program in kappara | the app, outside kappara |
| Vector instructions | SVE2 with I8MM, vectors of 2048 bits | NEON with SDOT on the iPhone; AVX-512 with VNNI, or plain C, on a PC |
| Threads | `tellme` and up to 3 helpers, which kappara's scheduler puts on its CPUs | the device's thread and up to 3 helpers, never more threads than the chip has cores |
| The weights | a segment of the kernel file, all 3 GB in RAM | a file that the app maps, 1.2 GB, and a table of 1.8 GB that stays on storage |
| Memory of the machine | 3584 MB | 256 MB |
| What a program maps | the whole file | 11.5 MB of it: the tables that turn text into tokens |
| The kernel's part in an answer | none after `mmap` | two system calls, an entry in a queue and an interrupt for every 1 to 4 tokens |
| Programs at the same time | any number, and each computes for itself | any number, each with a text of its own; the machine computes for one at a time, and the others wait for their turn |
| Measured | QEMU on a PC: reads 4.8 tokens a second, writes 0.85 | the same PC: 250 and 23.  The owner's iPhone, in the app: about 280 and 24 |
| Without it | `tellme` shows the text it found | the same |
| Decided in | ADR-0005 | ADR-0007, ADR-0014 |

A program finds out by itself which of the two it has.  `/dev/model` is in `/dev` only where a
machine computes.  There the program opens it, and its first request is `MODEL_HELLO`: an answer
comes back.  Without `/dev/model` the program maps all the weights from `/dev/weights` and
computes.

### What depends on what

One file has the model's code, and four places compile it:

```
  cmd/maths.h      vectors and 1-byte matrices; SVE, NEON, AVX
      ^
  cmd/bigmodel.h   the model: tokens, layers, the loops
      ^                 ^                   ^
      |                 |                   |
  cmd/devmodel.h    ios/emu/model.c     tools/ask-model.c
  in kappara:       the app and         tools/serve-model.c
  way A, or it      build/emu:          tools/test-loops.c
  only asks: B      way B               on the machine that
      ^                                 builds kappara
  cmd/tellme.c, cmd/modeld.c
      + cmd/rules.h, cmd/wording.h   what the model is told,
                                     and the steps of an answer
```

The compiler's flags choose the loops (`cmd/maths.h`, `cmd/bigmodel.h`):

| Built for | Flags | Loops |
|---|---|---|
| kappara's own programs | AArch64, without `BIG_NEON` | SVE2.  Used when the processor has SVE2 and I8MM with vectors of 2048 bits (`big_can_run`) |
| the iPhone app | `-mcpu=apple-a13 -DBIG_NEON` (`ios/kappara.xcodeproj`) | NEON with SDOT |
| tools on an ARM computer | `-march=armv8.2-a+dotprod -DBIG_NEON` (`HOST_CPU` in the `Makefile`) | NEON with SDOT |
| tools and `build/emu` on a PC | `-march=native` | AVX-512 with VNNI if the PC has it, else plain C |
| any of them with `-DBIG_PLAIN` | | plain C, which the others are compared with |

In the kernel there are four files and a header:

```
  include/kappara/io/model_req.h  the request and the answer; the
                                  program, the kernel and the app
                                  include it
  uts/os/io/modeldev.c            /dev/weights: open, mmap, close.
                                  And the module `model`, way B
                                  only: what a program may say
  uts/virt/virtio_model.c         way B only: the driver under
                                  the module; the queue to the
                                  machine, and its interrupt
  uts/os/io/stream_head.c         pushes the module at each open
                                  of /dev/model
  uts/os/io/cdevsw.c              d_mmap in the table of devices
```

The file with the weights is not in the repository.  It is made, published, and fetched:

```
  Google's weights, a download of 10 GB
           |
           |  tools/convert-model.py: 4 bits for each weight, in
           |  the order in which one loop reads them
           |  (NumPy, 16 GB of memory, 1.5 to 2.5 hours)
           v
  build/gemma4.model, 3 GB
    = the weights, 1.2 GB  +  a row for each token, 1.8 GB
       |                  |                    |
       | tools/           | tools/             | tools/ask-model.c
       | join-model.py    | model-parts.sh:    | make model-check:
       v                  v two files, each    v the same scores
  build/                under 2 GB           as everywhere?
  kappara-big.elf       the release "phone"
  kernel + model        on GitHub
       |                  |
       v                  v
  way A:                way B: the app fetches both, checks
  QEMU -kernel          their SHA-256, maps the first and
                        reads rows from the second
```

What each way needs when it runs:

| | A: kappara computes | B: the machine computes |
|---|---|---|
| Processor | SVE2 and I8MM with vectors of 2048 bits: QEMU's `-cpu max` | any that `ios/emu` is compiled for |
| Memory | 3584 MB for the machine | 256 MB for kappara, and 1.2 GB that iOS may take back |
| Storage | the kernel file with the model, 3 GB | 3 GB in the app's folder |
| Network | none | none after the download |
| Kernel | `/dev/weights` with `d_mmap` | the same; `/dev/model` with its module and driver, and the virtio device `0x4b41` |

And the targets of the `Makefile` ([`BUILDING.md`](BUILDING.md) has all of them):

| Target | What it does |
|---|---|
| `make` | The kernel without a model.  `tellme` shows the texts it finds |
| `make model`, `make fetch-model` | Make `build/gemma4.model` from Google's weights, or take the published one |
| `make run-big`, `make smoke-big` | Way A in QEMU: boot the kernel file with the model, or ask it a question there |
| `make smoke-emu-model` | Way B in `build/emu` on this PC |
| `make check-loops`, `make model-check` | Do this machine's loops compute what the plain ones do?  Does the whole model give the known checksum? |

### The code at each step

**The request and the answer** (`include/kappara/io/model_req.h`).  This is all that goes between
kappara and the machine in way B:

```c
enum {
	MODEL_HELLO,	/* is anybody there? */
	MODEL_READ,	/* token[0..n) come at position `at`, and nothing after them */
	MODEL_NEXT,	/* what follows the token at position `at`?  And how likely is n? */
	MODEL_CLOSE,	/* from the driver: forget this text.  No program reads the answer */
	MODEL_TOP,	/* which token is the n-th most likely after the token at position `at`?
			 * The answer has it in `best` and the model's own score in `score` */
};

struct model_req {
	uint32_t op;
	uint32_t text;		/* whose; the driver fills this in */
	int32_t  at, n;
	int32_t  token[MODEL_TOKENS];
};

struct model_ans {
	int32_t error;		/* 0: it worked.  Else why not, a number of errno.h */
	int32_t best;		/* the most likely token */
	float   score, wanted;	/* how likely this and token n are, as logarithms */
};
```

**A request is a message, and so is its answer** (`big_request` in `cmd/devmodel.h`).  The request
is the control part of a message that `putmsg` sends, and the answer is the control part that
`getmsg` gives.  The two calls came with STREAMS in System V Release 3, for what a program says to
a stream that is not data.  kappara's TCP and UDP are spoken to in the same way:

```c
static int big_request(int fd, const struct model_req *r, struct model_ans *a)
{
	struct strbuf req = { .len = sizeof(*r), .buf = (void *)r };
	struct strbuf ans = { .maxlen = sizeof(*a), .buf = a };
	int flags = 0;
	return putmsg(fd, &req, NULL, 0) < 0 || getmsg(fd, &ans, NULL, &flags) < 0
	    || ans.len != (int)sizeof(*a) ? -1 : 0;
}
```

**The program asks which way it is** (`big_from_kernel` in `cmd/devmodel.h`).  `names` is what
`/dev` has.  With `/dev/model` and an answer to the hello it is way B, and then the program maps
only the tables.  Else it is way A, if this processor can run the loops, and then it maps the
whole file:

```c
	if (strstr(names, "model")) {
		struct model_req hello = { .op = MODEL_HELLO };
		struct model_ans a;
		big_fd = open("/dev/model", 2);
		if (big_fd >= 0 && big_request(big_fd, &hello, &a) == 0)
			big_remote = big_ask_machine;
	}
	if (!big_remote && !big_can_run()) return 0;

	int weights = open("/dev/weights", 0);
	if (weights < 0) return 0;
	const struct big_file *f = mmap(0, 4096, PROT_READ, MAP_SHARED, weights, 0);
	if (f == MAP_FAILED) return 0;
	f = mmap(0, big_remote ? big_tables(f) : f->size, PROT_READ, MAP_SHARED, weights, 0);
```

**The engine computes, or it asks** (`cmd/bigmodel.h`).  The rest of `tellme` calls `big_read` and
`big_next` and does not know which way it goes.  The first half is way B, the second way A:
`big_begin` is step 2, and `big_think` is one layer of step 3.

```c
static void big_read(const int *token, int n, int pos)
{
	if (big_remote) {
		struct model_req r = { .op = MODEL_READ, .at = pos, .n = n };
		struct model_ans a;
		memcpy(r.token, token, (size_t)n * sizeof(*token));
		big_remote(&r, &a);
		big_n   = n;
		big_pos = pos;
		return;
	}
	if (pos + n > big_room) die("that is too long");
	big_wake();
	big_n   = n;
	big_pos = pos;
	big_nt  = n;
	for (int t = 0; t < n; t++) {
		big_t[t] = &big_tok[t];
		big_begin(big_t[t], token[t], pos + t);
	}
	for (int l = 0; l < (int)big->own; l++) big_think(l);
}
```

**The kernel in way A** is one function behind `/dev/weights` (`uts/os/io/modeldev.c`).  `mmap`
calls it for each 2 MB and maps what it returns:

```c
static int64_t model_mmap(dev_t dev, uint64_t off)
{
	(void)dev;
	return off < model_size ? (int64_t)(MODEL_BASE + off) : -1;
}
```

**The kernel in way B** is a stream of two pieces (ADR-0019).  The node is a clone node, so that
every open builds a stream of its own.  At each open the kernel pushes the module on the driver,
as it pushes `tcp` on `/dev/tcp` (`virtio_model_init`, and `stream_open` in
`uts/os/io/stream_head.c`):

```c
	vfs_mknod_chrdev(vfs_lookup("/dev"), "model", MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_MODEL));
```

```c
	const char *mod = major == CDEV_MAJ_TTY   ? "ldterm"
			: major == CDEV_MAJ_ICMP  ? "icmp"
			: major == CDEV_MAJ_UDP   ? "udp"
			: major == CDEV_MAJ_TCP   ? "tcp"
			: major == CDEV_MAJ_MODEL ? "model" : NULL;
	if (mod && do_ipush(sd, mod) < 0) {
```

The module `model` knows what a program may say (`uts/os/io/modeldev.c`).  A request has that kind
and that size, no data part, and is one of hello, read, next and top:

```c
static int model_known(const mblk_t *mp)
{
	const struct model_req *r = (const struct model_req *)mp->b_rptr;
	return mp->b_datap->db_type == M_PROTO && !mp->b_cont
	    && mp->b_wptr - mp->b_rptr == (long)sizeof(*r)
	    && (r->op < MODEL_CLOSE || r->op == MODEL_TOP);
}
```

Every message of a program waits on the module's write queue first.  One request of a file is
below at a time, and its answer lets the next one go.  What is no request, a plain `write` too,
gets an answer here that says so (`MODEL_EINVAL`), in its turn, and the file goes on working.
Before ADR-0019 such a file got a hang-up and was of no use afterwards (`model_next`):

```c
		struct model_file *f = wq->q_ptr;
		mblk_t *mp = f && !f->asked ? getq(wq) : NULL;
		const int known = mp && model_known(mp);
		if (known) f->asked = 1;
		spin_unlock_irq_restore(&model_lock, flags);

		if (!mp) return;
		if (known) putnext(wq, mp);
		else       model_refuse(wq, mp);
```

The driver `virtio_model` knows the machine (`uts/virt/virtio_model.c`).  At the open it gives the
file a number for its text.  Its write put routine puts a request on the write queue of the file,
and `vm_start` gives the machine what waits, as far as the queue to the machine has places.  That
is the shape of a System V driver for a device that is busy: the put routine and the interrupt
both call the routine that starts the device.  So a request without a place waits, and nobody is
refused (`vm_wput`, `vm_start`):

```c
	struct vm_file *f = q->q_ptr;
	if (f) {
		putq(q, mp);
		if (!f->waits) {
			f->waits = 1;
			vm_put(&vm.waits, f);
		}
		vm_start();
	}
```

```c
	for (unsigned i = 0; i < PLACES && (vm.gone.first || vm.waits.first); i++) {
		if (vm.at[i].busy) continue;
		struct vm_file *f = vm_get(&vm.gone);
		if (f) {
			const struct model_req bye = { .op = MODEL_CLOSE };
			vm_give(i, &bye, f->text, NULL, NULL);
			kfree(f);
		} else {
			f = vm_get(&vm.waits);
			mblk_t *mp = getq(f->wq);
			if (f->wq->q_first) vm_put(&vm.waits, f);	/* behind the others */
			else                f->waits = 0;
			if (!mp) continue;
			f->known = 1;
			vm_give(i, (const struct model_req *)mp->b_rptr, f->text, mp, f);
		}
		given = 1;
	}
```

`vm.gone` has the files that were closed: the machine hears of each, so that it can forget the
text.  There are 32 places, each with two pieces of memory that never move, the request to read
and room for the answer.  `vm_give` copies the request into place `i`, adds whose text it is
about, so that a program cannot name another one's, and puts the place on the list for the
machine.  `vm_start` rings once at the end:

```c
	vm.place[i].req      = *r;
	vm.place[i].req.text = text;
	...
	vm.avail->ring[vm.avail->idx % VQ_NUM] = (uint16_t)(2 * i);
```

The interrupt takes the answer out of the place, lets `vm_start` fill the place again, and sends
the answer up the stream, in the message that was the request, where `getmsg` waits for it:

```c
		vm_start();		/* the place is free for what waits */
		spin_unlock_irq_restore(&vm_lock, flags);

		if (mp && up && (mp = vm_answer(mp, &ans)) != NULL) putnext(up, mp);
		else freemsg(mp);	/* a close, or the program has closed the file */
```

**The machine in way B** (`model_thread` in `ios/emu/dev/virtio_model.c`) first finds whose turn it is.
`held` has the requests that wait, the oldest first, and `turn` is the text that the machine stays
with:

```c
		n = model_take(d, q, held, n, &turn);
		unsigned i = 0;
		while (i < n && held[i].r.text != turn) i++;
		if (i == n && n) {		/* only other texts wait: is it their turn yet? */
			const uint64_t quiet = host_ns() - asked;
			if (turn && quiet < TURN_NS) {
				...
				pthread_cond_timedwait(&model_work, &machine.lock, &t);
				continue;
			}
			i = 0;
			turn = held[0].r.text;
		}
```

Then it computes without holding the machine's lock, so that kappara runs on meanwhile, writes
the answer back, and raises the interrupt (`model_done`):

```c
		unlock();
		struct model_ans a;
		int error = model_answer(&h.r, &a);
		lock();
		model_done(d, q, &h, &a, error);
		asked = host_ns();
```

For "read these tokens", `ios/emu/model.c` makes sure that the model has read all before them,
keeps the new ones, and calls the same `big_read` (in `read_some`):

```c
		read_up_to(t, r->at);
		memcpy(t->token + r->at, r->token, 4 * (size_t)r->n);
		read_some(r->at, r->n);
		t->n = known = r->at + r->n;
		return 0;
```

**The innermost loop, three times** (`cmd/bigmodel.h`).  Nearly all the time goes into it: weights
of 4 bits, two in a byte, times inputs of 1 byte, added up for 16 rows at a time.  In plain C,
which says what is computed:

```c
					for (int i = 0; i < 16; i++) {
						const uint8_t *b = w + 4 * i;
						int one = 0;
						for (int j = 0; j < 4; j++)
							one += (b[j] & 15) * x[j] + (b[j] >> 4) * x[4 + j]
							     + (b[64 + j] & 15) * x[8 + j] + (b[64 + j] >> 4) * x[12 + j];
						s[t][i] += (uint32_t)one;
					}
```

With NEON on the iPhone, in way B.  One `vdotq_laneq_s32` does four rows at once, for four of the 16 columns:

```c
				int8x16_t l0 = vreinterpretq_s8_u8(vandq_u8(a[i], half));
				int8x16_t h0 = vreinterpretq_s8_u8(vshrq_n_u8(a[i], 4));
				int8x16_t l1 = vreinterpretq_s8_u8(vandq_u8(b[i], half));
				int8x16_t h1 = vreinterpretq_s8_u8(vshrq_n_u8(b[i], 4));
				for (int t = 0; t < n; t++) {
					s[t][i] = vdotq_laneq_s32(s[t][i], l0, y[t], 0);
					s[t][i] = vdotq_laneq_s32(s[t][i], h0, y[t], 1);
					s[t][i] = vdotq_laneq_s32(s[t][i], l1, y[t], 2);
					s[t][i] = vdotq_laneq_s32(s[t][i], h1, y[t], 3);
				}
```

With SVE2 in kappara's own programs, in way A.  A vector is 256 bytes of weights, 32 columns of
the 16 rows:

```c
				svuint8_t b = svld1_u8(some, w);
				svuint8_t lo = svand_n_u8_x(all, b, 15), hi = svlsr_n_u8_x(all, b, 4);
#define TOKEN(s, t)	{ svint8_t x = svld1_s8(some, big_wide[t] + at);		\
			  s = svusdot_lane_s32(s, lo, x, 0); s = svusdot_lane_s32(s, hi, x, 1); }
```

All of them cut a byte of weights into its two halves and add up products of bytes.

### The same numbers everywhere

The loops add whole numbers, so every way of writing them gives the same sums.  The rest is
floating point, and there the compiler is told to round after the multiplication and again after
the addition, everywhere (`-ffp-contract=off`, `SAME_MATHS` in the `Makefile`).  So the model
computes the same scores to the last bit in QEMU, in the app, on a PC and on an ARM server.  The
tests hold it to that:

- `make check-loops` compares this machine's loops with the plain ones.
- `make model-check` reads a text and compares a checksum of all scores with `MODEL_SUM`.
- `make smoke-big` sends one request to `modeld` in kappara in QEMU, which is way A, and to
  `build/serve-model` on the PC, and compares each score.
- `make smoke-emu-model` asks a question in way B on a PC.

Without that, an answer that is wrong on the phone could not be looked at on a PC.

### Where there is no model, and what is not built

- **A kernel from plain `make`**, and so every test that does not ask for the model.  There is
  neither `/dev/weights` nor `/dev/model`, and `tellme` says that it cannot answer.
- **The bundle for UTM on the iPhone.**  There the model would be way A, all of it in the memory
  of a virtual machine, about 3.4 GB.  The most that machine was seen to get from iOS is 2816 MB
  (ADR-0014, point 8).
- **A real ARM computer.**  Two things are missing.  kappara's own programs have only the SVE2
  loops, and those want vectors of 2048 bits, which QEMU has and no chip.  They are that wide
  because QEMU needs about as long for a vector of 2048 bits as for one of 128.  The NEON loops are
  the ones for a real chip; the app and the tools use them, and kappara's own programs are not
  built with them.  And the weights get into memory as a segment of an ELF kernel file, which QEMU
  loads and UEFI does not.
- **Several texts read at the same time in way B.**  The machine computes for one text at a time
  and the others wait, as said above.  Keeping what the model has read for several texts would
  cost 40 MB for each (ADR-0015).
- **Training.**  The weights are Google's, changed only by the rounding to 4 bits.  Nothing trains
  them on kappara's own texts yet.  ADR-0014 names that, a conversation that is remembered, and a
  model that chooses commands, as later steps with a decision each.

### Model discovery so far
<!-- tellme: history -->

Which model, and how it is run, was not known at the start.  Each step was measured and then
decided:

| Step | What was tried | What came of it |
|---|---|---|
| A story model | 15 million weights, in a program of kappara | It ran and wrote small stories.  It could say nothing about kappara, and was removed |
| Search by meaning | all-MiniLM-L6-v2, 22 million weights: a text becomes 384 numbers | It found the texts for `tellme` until ADR-0028, and was removed then |
| A model that words what was found | SmolLM2-1.7B at 4 bits, 0.9 GB, mapped from the kernel file | ADR-0005, way A.  It may only say one text again in other words |
| The machine computes | an emulator of our own, and the model as a device | ADR-0007, way B: 24 seconds became 1.7 on the iPhone |
| Does a bigger one fit? | a memory test on the phone, in the app | "There is room for a model of 1.5 GB" |
| A model that answers itself | seven models on the same 14 questions, then three kinds of Gemma 4 on 50 others | ADR-0014: Gemma 4 E2B at 4 bits, with the notes that the search found |
| The model finds the texts itself | Gemma's own likely tokens as the index of the pieces of kappara's texts, and Gemma says which pieces help; compared with MiniLM and with the state inside Gemma | ADR-0028: one model does all of it, and the search with its lists of words was removed |
| One way for every question | the source code in the index too, and the nearest texts always in front of the question | ADR-0029: Gemma no longer says first which pieces help |
