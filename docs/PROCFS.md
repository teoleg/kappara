# procfs and /dev — introspection

Everything in `/proc`, and everything in `/dev` except the disks, is a **STREAMS
character device**.
There is no "procfs" filesystem in the Linux sense — each entry is a
chrdev whose driver's `qi_qopen` formats a snapshot into the read
queue.  `cat /proc/ps` works because the qopen primes the queue with
text and the snapshot is followed by an `M_HANGUP` so the next
`sys_read` returns 0 cleanly.

The same pattern powers `/dev/klog`: opening it replays the boot log.

Each `/proc` entry except `/proc/ftrace` opens with a plain-language `# ` preamble
explaining, for a reader new to computer internals, what the file
represents.  The commands that read `/proc` -- `cat`, `ps`,
`netstat`, `ifconfig`, `mount` -- take a `-` flag that strips the
preamble for bare, script-friendly output: `cat - /proc/ps`,
`ps -`, `netstat -`.  The kernel always emits the header; the `-`
flag filters `# ` lines in the reader (`proc_cat` in libc, `lib/libc/src/proc.c`).

The kernel writes each file as for a wide screen.  `proc_cat` fits it to the
window when that is narrower and its size is known (`stty`): columns of a table
get narrower, long explanations are broken between words, and a row that still
does not fit goes on in the next one, so no letter is lost.  The file itself is
the same for every reader.

A new `/proc` file should explain its terms in the preamble, as `X = ...`, `X means ...` or
`X is ...`: `cat` shows that text above the numbers.

## /dev — drivers

| Path           | Major | Description                                   |
|----------------|-------|-----------------------------------------------|
| `/dev/loop`    | 1     | Echo: writes come back on reads               |
| `/dev/null`    | 2     | Sink: writes drop, reads return 0             |
| `/dev/console` | 3     | UART TX + RX through the stream head          |
| `/dev/klog`    | 4     | Kernel log buffer (replay on open)            |
| `/dev/fbcon`   | 7     | Text on a framebuffer.  Nothing behind it on `virt`, which has none; reading it hangs |
| `/dev/tty0`..`tty7` | 14 | Virtual consoles; `Ctrl-X 0`..`3` switches, tty4 to tty7 belong to telnet |
| `/dev/icmp`    | 16    | Ping requests (`cmd/ping`)                    |
| `/dev/udp`     | 18    | UDP endpoint; also takes the `SIOCSIF*` ioctls |
| `/dev/tcp`     | 19    | TCP endpoint                                  |
| `/dev/ksyms`   | 27    | Kernel symbol table                           |
| `/dev/weights` | 33    | The weights of the big language model of `tellme`, when this version has one: `mmap`, read-only, and nothing else (ADR-0005, ADR-0019) |
| `/dev/model`   | 31    | Only where a machine computes the model, as in the iPhone app (ADR-0007): a stream for asking it, `strhead -> model -> virtio_model`.  `putmsg` a request and `getmsg` the answer (ADR-0019).  A clone node, as `/dev/tcp`: every open has a text of its own (ADR-0015) |
| `/dev/eth0`    | 29    | Raw Ethernet frames; see below                |
| `/dev/ramdisk0`, `ramdisk1` | 3 (block) | The disks in memory behind `/usr/bin` and `/home` |
| `/dev/nvme0n1`, `nvme0n1p1` | 4 (block) | The NVMe disk and its `/home` part, when there is one |
| `/dev/vioblk0` | 5 (block) | The virtio disk behind `/home`, when there is one, as on the iPhone |

`ll /dev` shows the major,minor tuple:

```
kappara:/# ll /dev
chr   29,  0 eth0
blk    3,  1 ramdisk1
blk    3,  0 ramdisk0
chr   30, 19 tcp
chr   30, 18 udp
chr   30, 16 icmp
chr   14,  4 tty4
chr   14,  5 tty5
chr   14,  6 tty6
chr   14,  7 tty7
...
chr   14,  0 tty0
chr    7,  0 fbcon
chr   30, 27 ksyms
chr   30,  4 klog
chr    3,  0 console
chr    2,  0 null
chr   30,  1 loop
```

For a character device the major number IS the index into `cdevsw[]`, for a
block device into `bdevsw[]`.  Major 30 is the clone driver: the minor is
then the major of the real driver, and each open gets a stream of its own.

### Making and removing device files

`/dev` is not fixed when kappara has started (ADR-0018).  `mknod name c|b major minor` makes
a device file there, and `rm` removes one.  A program does the same with
`mknod(path, mode, dev)` from `<sys/stat.h>` and with `unlink`.  Both work in `/dev` only:
`/proc` stays as the kernel makes it, and kfs has no place for the two numbers.  `mknod` is
from Research Unix, and the three arguments of the call are those of System V Release 4.

`mknod` makes the file whatever the numbers are, as on Unix.  The kernel looks at them when
the file is opened.  The open fails in three cases, and the kernel says which:

| The file | The kernel says | Made with |
|---|---|---|
| names a driver that is not there | `stream_open: no driver at major 99` | `mknod /dev/x c 99 0` |
| names a device that the driver does not have | `stream_open: tty does not open device 9` | `mknod /dev/x c 14 9` |
| is a clone file for a driver that takes no clone opens | `stream_open: tty takes no clone opens` | `mknod /dev/x c 30 14` |

For a disk the line is `blkdev_open: no disk with the numbers 3, 9`.

A driver says when it registers whether it takes clone opens (`CDEV_CLONE` in
`cdev_register`).  loop, klog, ksyms, icmp, udp, tcp, model and the drivers of `/proc` do:
each open gets a device of its own.  null, the console, the frame buffer and the terminals
are one device each, and `/dev/eth0` names its interface, so they do not.  SVR4 passes
`CLONEOPEN` to the driver's open routine, which may refuse; here the driver says it once.

A second name for a device reaches the same device, as on Unix: after `mknod /dev/x c 14 0`,
`/dev/x` is the first terminal.  That also holds for a device that another program has open,
such as its TCP connection (`c 19 0`).  kappara has no users and no permissions, so nothing
keeps a program from it.

`rm` takes only the name away.  A program that has the device open goes on with it.  The
kernel notes every device file that it makes in `/dev` when it starts, the disks too, and
`/etc/strsetup.conf` shows these notes:

```
kappara:/# cat /etc/strsetup.conf
# The device files that the kernel makes in /dev when it starts.
# strsetup -i makes those that are missing.  The kernel writes
# this list at every open, so it cannot be edited.
#
# driver   file              kind  device
loop       /dev/loop         c     clone
null       /dev/null         c     0
console    /dev/console      c     0
...
tty        /dev/tty7         c     7
icmp       /dev/icmp         c     clone
udp        /dev/udp          c     clone
tcp        /dev/tcp          c     clone
ramdisk    /dev/ramdisk0     b     0
ramdisk    /dev/ramdisk1     b     1
vioblk     /dev/vioblk0      b     0
dl         /dev/eth0         c     0
```

`strsetup -i` makes the files of that list that are missing.  `strsetup -d` removes the files
in `/dev` whose driver is not there.  `strsetup -c` shows the kernel's drivers, modules and
disk drivers as one table, which it reads from `/proc/streams` (`man strsetup`).  The command
and its three options are from Digital UNIX.  There the administrator kept the list and
`strsetup -i` ran at every start; here the kernel makes its files itself and writes the list.

What `mknod` made is gone after a restart, because `/dev` is in memory.

## /proc — kernel state

All read-only, except `/proc/ftrace` and `/proc/tellme`.  Each `cat /proc/X` produces a fresh
snapshot.  The examples leave out the `# ` preamble.

### /proc/ps

```
kappara:/# cat - /proc/ps
  TID  STATE  PRI  CL       TIME  NAME
    0  READY    -  SYS      1.97  main
    1  SLEEP   60  SYS      0.00  tcp_rtx
    2  SLEEP   60  SYS      0.00  kmem_reap
    3  SLEEP   60  SYS      0.00  monitor
    4  SLEEP   60  SYS      0.00  telnetd-4
    5  SLEEP   60  SYS      0.00  telnetd-5
    6  SLEEP   60  SYS      0.00  telnetd-6
    7  SLEEP   60  SYS      0.00  telnetd-7
    8  SLEEP   60  SYS      0.00  telnetd
    9  SLEEP   60  SYS      0.00  uart_rx
   10  SLEEP   30  TS       0.00  user-init-0
   11  SLEEP   30  TS       0.00  user-init-1
   12  SLEEP   30  TS       0.00  user-init-2
   13  SLEEP   30  TS       0.00  user-init-3
   14  SLEEP   30  TS       0.00  user-init-4
   15  SLEEP   30  TS       0.00  user-init-5
   16  SLEEP   30  TS       0.00  user-init-6
   17  SLEEP   30  TS       0.00  user-init-7
   18  RUN      -  SYS      1.98  idle
   19  RUN      -  SYS      1.98  idle
   20  RUN      -  SYS      1.98  idle
   22  SLEEP   30  TS       0.00  ftpd
   23  RUN     30  TS       0.00  cat
```

Columns:
- **TID** — the number of the thread, 1 to 29999 (0 is the first thread of the kernel).  The
  numbers count up and begin again, and one that is in use is skipped (ADR-0020).  The list is by
  rising number.  Every thread has its row: the text goes to the reader in pieces, as that of
  `/proc/tcp` does
- **STATE** — `RUN`: a CPU runs it now.  `READY`: it waits for one.  `SLEEP`: until something that
  it needs happens (`KT_BLOCKED`).  `STOP`: a signal such as that of Ctrl-Z has stopped it.
  `DEAD`: it has ended.  An idle thread is `READY` while its CPU works
- **TIME** — seconds of CPU time so far, in user mode and in the kernel.  For `main` and `idle`,
  how long their CPU had nothing to do
- **PRI** — dispatch priority.  Higher = picked first.  Idle threads
  show ` - ` (they carry `KSCHED_PRI_IDLE = -1` as a marker; they're
  never enqueued, so the number wouldn't mean anything).  SYS threads
  sit at `KSCHED_PRI_SYS_DEFAULT = 60`; TS threads start at
  `KSCHED_PRI_TS_DEFAULT = 30` and drift downward as `cl_tick`
  demotes them on quantum expiry (see ARCHITECTURE.md scheduling).
  EEVDF threads all have 30.
- **CL** — scheduling class: `SYS` (kernel threads, fixed priority), and
  for the threads of all programs `TS` (priority ages with CPU consumption)
  or, after `dispadmin -d EEVDF`, `EEVDF` (equal shares).
- **NAME** — thread name; for a program, its file name.  `main` is the
  thread that booted the kernel and is now the idle thread of the first CPU

DEAD threads stay visible until the next `switch_to_next` runs the
reap path; usually you don't see them at all.

### /proc/meminfo

```
kappara:/# cat - /proc/meminfo
ram_total_KiB:     262144
pmm_free_pages:     59538
pmm_free_KiB:      238152
model_KiB:              0
slab_objs_used:      1655
slab_objs_free:       337
slab_bytes_tot:    154720
```

- `ram_total_KiB` — all memory of the machine, from the device tree (started by UEFI it
  always says 256 MB)
- `model_KiB` — the big model, which all programs share; 0 without one
- `pmm_free_*` — free pages (`pmm_free` returns them here; `kfree` gives an object back
  to its cache, and the thread `kmem_reap` gives back the pages that no cache needs)
- `slab_*` — all rows of `/proc/slabinfo` together: objects in use, free ones, and the bytes of both

### /proc/slabinfo

```
kappara:/# cat /proc/slabinfo
NAME          OBJSZ   USED   FREE  TOTAL  SLABS    KB
size-16          16    148    105    253      1     4
size-32          32    759    123    882      7    28
size-64          64    688      5    693     11    44
size-128        128      0      0      0      0     0
size-256        256     31     14     45      3    12
size-512        512     29      6     35      5    20
size-1024      1024     10      2     12      4    16
size-2048      2048      0      0      0      0     0
mblk            144      0     28     28      1     4
databuf_128     128      0     31     31      1     4
databuf_264     264      0      0      0      0     0
databuf_576     576      0      7      7      1     4
databuf_1352   1352      0      3      3      1     4
databuf_2024   2024      0      0      0      0     0
databuf_2048   2048      0      0      0      0     0
queue           192     41      1     42      2     8
stream_head     168     15      9     24      1     4
tcp_tcb         312      3     10     13      1     4
                                             39   156  (totals)
```

One row for each cache of the kernel's slab allocator.  What the objects are and who takes them
is in [`ARCHITECTURE.md`](ARCHITECTURE.md), "Slab (kmem)".  What the numbers in `USED` say:

- `stream_head` — how many streams are open.  A pipe is two.
- `queue` — how many pairs of queues they have: a terminal with `ldterm` has three, for the head,
  the module and the driver.
- `mblk` — messages on their way.  When nothing moves, it is 0.
- `databuf_N` — the bytes of those with more than 64, by size.
- `tcp_tcb` — TCP's connections and listeners.
- `size-N` — everything that asks `kmalloc` for N bytes or a little less.

After a test that opens and closes streams these numbers are the same as before; when they are
not, something was lost.  The self-test `slabs` looks at that (`test slabs`).

Columns:
- `OBJSZ`  -- per-object size after alignment rounding.
- `USED`   -- objects currently handed out (`total - free`).
- `FREE`   -- objects sitting on the cache's freelist.
- `TOTAL`  -- objects carved across all backing slab pages.
- `SLABS`  -- distinct 4 KB pages the cache has pulled from
              PMM; that's the memory committed to this cache.
              What it no longer needs goes back after 15 to
              30 seconds.
- `KB`     -- `SLABS * 4`, restating the commitment as KiB.

The trailing `(totals)` line sums `SLABS` and `KB` across every
cache so you can read peak slab-allocator memory pressure at a
glance.

Use this to spot leaks: snapshot before a workload and half a
minute after it, and watch `USED`, `SLABS`, or the totals climb.

### /proc/streams

Five sections.  First the static registry (anything `streams_register`'d
at boot): the names that `push` knows.  Then the two tables by number,
`cdevsw` and `bdevsw`, three drivers to a line.  Then the kernel's functions
that a `read()` and a `write()` of a program go through before they reach a
module, in the form of [`/proc/layers`](#proclayers).  Last the **live** stdata
list, one row per open stream, showing refcount + the module name walk
from the stream head down.  The text goes to the reader in pieces, as
that of `/proc/tcp` does, so no list has a limit: every open stream has
its row, with all its modules.

The tables by number say what the first number of a file in `/dev` or
`/proc` means, which `ll` shows.  Number 30 is the clone driver: a clone
node has the real driver as its second number, so `chr 30, 19 tcp` is
the driver 19, `tcp`, opened anew each time.  The two tables come
from Research Unix and the clone driver from the STREAMS of System V
Release 3; Digital UNIX printed such a table with `strsetup -c`, and
Solaris keeps it in `/etc/name_to_major`.  kappara's `strsetup` reads the
three lists here: `-c` shows them as one table, and `-i` and `-d` find a
driver's number by its name.

```
kappara:/# cat /proc/streams
registered modules/drivers:
  model
  pktfilter
  tcp
  udp
  icmp
  tty
  ldterm
  ...
  loop

drivers by number:
   1 loop          2 null          3 console
   4 klog          5 upper         6 delay
   ...
  17 proc-netif   18 udp          19 tcp
   ...
  29 dl           30 clone        32 proc-tellme
  34 proc-dispq    35 proc-runq    36 proc-intr

disk drivers by number:
   1 ram           3 ramdisk

a read and a write of a program:
  VFS       sys_read_impl     sys_write_impl
  strhead   stream_read       stream_write

open streams:
  console    refs= 1  stack: strhead -> console
  loop       refs= 1  stack: strhead -> upper -> loop
  pipe-a     refs= 2  stack: strhead  [pipe]
```

VFS is the same as for a file of a disk.  There it calls a function of the file
system next, here one of the stream head
([ADR-0066](adr/0066-vfs-stands-over-the-streams.md)).

The `[pipe]` tag marks the two ends of a `sys_pipe`; their write side
points at the peer's read queue instead of a driver, so the stack
walk stops after the head.  `[EOF]` shows up when `SD_EOF` is set
(peer closed; M_HANGUP was processed).

`[kernel]` marks a stream that the kernel built for itself, with
`stream_build_kernel`: for the network and for telnet.  No program has it
open, and so no `read()` comes to it.  The sign is our own.  System V has
none: there a stream head points to its vnode, `sd_vnode`.

The numbers 31 and 33 are not in the table of a kernel without a
language model.  With a model there is `33 weights`, and where a
machine computes it, as in the iPhone app, also `31 model`.  While a
program asks the model there, the list of open streams has its stream,
a module on a driver as with `/dev/tcp` (ADR-0019):

```
  model      refs= 1 dev=31,0  stack: strhead -> model -> virtio_model
```

Every `/proc` entry is a **clone node** (see ARCHITECTURE.md,
"Clone devices"): each open mints a fresh stream + minor on the
target driver, so concurrent readers get independent one-shot
snapshots.  Open-stream rows in `/proc/streams` show the resolved
device as `dev=major,minor`.

`[linked under <name>]` marks a lower stream I_LINKed beneath a
multiplexor: its driver-side read chain was rewired into the mux
and no longer reaches its own head.  The stack column still shows
the stream's own composition (its stdata + head survive as the
kernel-side handle holding the reference), which is why `eth0_drv`
and `lo0` look free-standing without the tag:

```
  eth0_drv   refs= 1  stack: strhead -> eth0  [kernel]  [linked under ip_ctl]
  lo0        refs= 1  stack: strhead -> lo0   [kernel]  [linked under ip_ctl]
  ip_ctl     refs= 1  stack: strhead -> ip  [kernel]
```

You can correlate this with `ll /dev` and `ll /proc` — every chrdev
inode under those is *potentially* an open here, but only the ones
someone has called `sys_open` on (or which the pipe constructor
built) show up.

### /proc/ftrace

Per-CPU function tracer; see `docs/FTRACE.md` for the full story.
Unlike the rest of `/proc` this entry also accepts **writes** — an
ASCII verb (`on`, `off`, `reset`) flips the tracer's runtime switch:

```
kappara:/# ftrace off
ftrace: off -> 3
kappara:/# ftrace dump          # alias for `cat /proc/ftrace`
ftrace: disabled  ring_per_cpu=256
[cpu 0] events=538004 (dropped=537748) shown=256
[250535828] e stream_write  <- sys_write_impl+0x7c
...
```

When the kernel is built without `TRACE=1`, the ring is permanently
empty and the verbs are no-ops; the entry still exists.

### /proc/cpuload

One row per running CPU, up to four.  The first runs the kernel, the others only
programs that calculate (ARCHITECTURE.md, "SMP").  Snapshot of who's running
right now, whether the CPU is on its idle thread, and how many runnable threads
are waiting.  Under the rows: what all CPUs together have counted since kappara
started, and the load average.

```
kappara:/# cat - /proc/cpuload
cores online: 4
vector width: 128 bits

CPU  STATE  DISPQ     TIME  CURRENT
  0  IDLE       0     0.04  main
  1  IDLE       0     0.00  idle
  2  IDLE       0     0.00  idle
  3  IDLE       0     0.00  idle

thread switches: 2417
system calls: 2305
interrupts: 820
IRQ               CPU 0     CPU 1     CPU 2     CPU 3     TIME, us
 30 clock           786         0         0         0         6147
 76 network           9         0         0         0          156
 78 model             0         0         0         0            0
 77 console           0         0         0         0            0
  0 cores            11         0         2        12           16
kernel time: 0.04
load average: 0.00 0.00 0.00
```

`TIME` is how many seconds the CPU had work since it was switched on: a thread, or an interrupt while it
was idle.  Two readings give the load between them; the app's dashboard does that.

The lines under the rows:

| Line | What it says |
|---|---|
| `thread switches` | how often a CPU went from one thread to another |
| `system calls` | how many calls programs made into the kernel |
| `interrupts` | how many interrupts the CPUs took.  The table under it has the number of each in `/proc/intr`, or `-` without a handler, who it was ([`man interrupts`](../man/interrupts.txt)), how many each CPU took, and how many microseconds the kernel worked on them (ADR-0047) |
| `kernel time` | how many of the seconds in `TIME`, of all CPUs together, were the kernel's: system calls, interrupts, and its own threads.  The rest are the programs' |
| `load average` | how many threads ran or waited for a CPU, on average over the last 1, 5 and 15 minutes |

All but the last count since kappara started, so two readings give how much there was between
them.  The load average is rounded to hundredths.  How the kernel counts,
and which Unix had each count before, is in ARCHITECTURE.md, "What the kernel counts".

The first CPU runs the kernel, so whatever reads this file runs there while it reads.  The row
of that CPU leaves the reader out: `CURRENT` is the thread that gets the CPU next, the first in
its queue, which is then not counted in `DISPQ`, and the CPU is `IDLE` with its idle thread,
`main`, when no thread waits.

`vector width` is what one instruction can calculate with: 128 bits with NEON alone, more
with SVE.  The iPhone bundle's CPU has 2048; `cortex-a72` in `make run` has 128.

`STATE = IDLE` means that a core is parked on its `cpu_idle` thread
(WFI'd, waiting for an IPI or a tick).  `DISPQ` is the length of
the dispatch queue at sample time.  All threads wait in that of the first
core, so the others show 0.  Single-word reads,
no locks — the sample may be stale by one instruction, which is
fine for a diagnostic.

### /proc/intr

The interrupts that have a handler, and no others
([ADR-0048](adr/0048-kappara-shows-its-interrupt-table.md)).  The app's machine with the model:

```
kappara:/# cat - /proc/intr
IRQ IPL Trg Type  CPU Share ISR(s)
  0   - Edg IPI   all     1 ipi_handle
 30   - Lvl Fixed all     1 sched_tick
 76   - Lvl Fixed   0     1 virtio_net_irq
 77   - Lvl Fixed   0     1 virtio_console_irq
 78   - Lvl Fixed   0     1 virtio_model_irq
```

The columns are those of `::interrupts` in `mdb`, the debugger of Solaris, without Vect, Bus and
APIC/INT#, which describe PC hardware.

| Column | What it says |
|---|---|
| `IRQ` | its number at the interrupt controller |
| `IPL` | its priority level in System V and Solaris.  kappara has no levels: while it handles one interrupt, all others wait |
| `Trg` | `Edg`: it counts once, when it comes.  `Lvl`: it counts as long as the device holds it.  Read from the controller; on AWS it is not read and shows `-` |
| `Type` | `IPI`: one core calls another.  `Fixed`: a line of its own |
| `CPU` | the core that gets it, read from the controller; `all`: each core has its own |
| `Share` | how many handlers share it |
| `ISR(s)` | the function that kappara calls |

How often each one came is in `/proc/cpuload`.

Below the table stands whom each interrupt woke
([ADR-0049](adr/0049-kappara-says-which-process-each-irq-woke.md)), here 7 seconds after the start:

```
IRQ   TID      AGO WOKE
 30     9     0.00 uart_rx
 30     1     0.00 tcp_rtx
 76    25     6.93 ntpd
 76    22     6.95 dhcpagent
```

Each interrupt has the last six threads that its handler woke from their sleep, the newest first.  `TID`
is the number in `ps`.  `AGO` is how many seconds ago the handler was called.  A program stays in the list
after it has ended.  One that waits for the network stands at 76 when its answer came, and at 30 when the
clock woke it because its time was over.  Interrupt 0 wakes nobody: it tells a core to look at the run
queue.

### /proc/runq

Who runs and who waits for a core at this moment.  The screen Scheduler of the app's dashboard
looks here once a second.

```
kappara:/# load -q -t 5 -j 8 cpu &
kappara:/# cat - /proc/runq

       US  STEP     TID  PRI  CPU  USED  MODE
        0  run       33   30    0     0  call
        0  run       28   15    1    40  user
        0  run       32   15    2    30  user
        0  run       27   15    3    20  user
        0  queue     25   15    -     0  user
        0  queue     26   15    -     0  user
...
```

`run`: the thread has that core.  `queue`: it waits, and in each queue the first line is the thread
that is next.  Who is not here sleeps.  The columns are those of `/proc/dispq`, but a look at this
file begins no record.

While the programs are in the class EEVDF (`man scheduler`) there are three columns more:

```
kappara:/# dispadmin -d EEVDF
kappara:/# load -q -t 6 sched nap &
kappara:/# cat - /proc/runq

       US  STEP     TID  PRI  CPU  USED  MODE      OWED     DUE      SHARE
        0  run       35   30    0     0  call     -0.57   19.68     899.46
        0  run       32   30    1     0  user     -2.94   10.61     899.46
        0  run       29   30    2     0  user      1.72   15.03     899.46
        0  run       28   30    3     0  user      2.47   14.15     899.46
        0  queue     31   30    -     0  user      4.54   15.45     899.46
        0  queue     26   30    -     0  user      3.00   16.99     899.46
        0  queue     34   30    -     0  user      1.26   18.73     899.46
        0  queue     33   30    -     0  user     -1.17   21.10     899.46
        0  queue     30   30    -     0  user     -1.26   21.25     899.46
        0  queue     27   30    -     0  user     -7.05   27.03     899.46
```

All programs wait in the queue 30, by their deadlines, and the first line is not always the next: a
thread that computes and has more than 20 in `DUE` had more than its share, and waits until the others
have caught up.

### /proc/dispq

What the scheduler did since the last look, and who runs and who waits now (ADR-0032).  A snapshot on
the screen Scheduler of the app's dashboard is drawn from it.

```
kappara:/# load -q -t 5 -j 8 cpu &
kappara:/# cat - /proc/dispq
record, begun 718 ms ago, with 18 threads
       US  STEP     TID  PRI  CPU  USED  MODE
...
    10163  queue     29   30    -     0  new
    10324  sleep      9   30    0     0  call
    10325  run       29   30    0     0  call
    13978  intr      29    -    0    29  clock      2
    13985  queue      1   60    -     0  kernel  clock
    13987  queue      8   60    -     0  kernel  clock
    18396  queue     30   30    -     0  new
    18403  run        1   60    0     0  kernel
...
    64648  intr      30    -    0    24  clock      2  switch
    64654  queue      8   60    -     0  kernel  clock
    64670  queue      1   60    -     0  kernel  clock
    64676  run        8   60    0     0  kernel
    64691  queue     30   25    -     0  user
    64732  sleep      8   60    0     0  kernel
    64733  run        1   60    0     0  kernel
...
now
       US  STEP     TID  PRI  CPU  USED  MODE
        0  run       39   30    0     0  call
        0  run       33   10    1    20  user
        0  run       34   10    2    30  user
        0  run       37   10    3    20  user
        0  queue     36   10    -    20  user
...
```

| Column | What it says |
|---|---|
| `US` | microseconds since the record began |
| `STEP` | `queue`: the thread went to the end of the queue of its priority.  `run`: a CPU took it.  `sleep`: it left its CPU and waits for something, or was stopped.  `end`: it is over.  `intr`: it was interrupted, see below |
| `TID`, `PRI` | the thread, and its priority at that step |
| `CPU` | where it ran, `-` with `queue` |
| `USED` | how many of the 50 ms of its turn a program's thread had used.  0 in the class EEVDF |
| `MODE` | where it was: `user`, in its program; `call`, a program's thread in the kernel, mostly for a system call; `kernel`, a thread of the kernel.  `new`: it was just made, and has not run yet |

| `OWED` | only in the class EEVDF, as the next two, and in milliseconds with two decimals: what the thread should have got by then and did not.  Below 0 it had more than its share |
| `DUE` | how far away the deadline of its turn is: what is left of the turn, less `OWED`.  Below 0 it is past.  On a CPU the turn goes by also when nobody waits, and then the next one begins (ADR-0040) |
| `SHARE` | what each thread should have got since the record began.  `SHARE` less `OWED` grows by what the thread got, as long as it does not sleep |

For the threads of the kernel, which are in no such account, the three are 0.

A line `intr` is an interrupt (ADR-0047).  `TID` is the thread that it stopped, 0 when the CPU was idle,
and `USED` how many microseconds the kernel worked on it.  Then comes who it was, with the names of
`/proc/cpuload`, how many threads got ready because of it, and `switch` when the CPU went to another
thread because of it.  The steps of these threads follow, and the `queue` of each one that it made ready
has the same name at its end (ADR-0052).  With `cores` another core called this one, and `from 3` at the
end of the line says that it was core 3 (ADR-0053).  When two call the same one at the same moment, only one
of them is named.

A look at this file begins a record.  First it says who runs and who waits at that moment, as
under `now`, and then every step.  It ends after 2,048 lines, or with the next look.  So the first
look after the start shows only `now`, and when two look at the same time, each gets the steps
since the look of the other.  When the programs change their class, a record that is on begins anew.

When a turn is over, the `run` of the next thread comes first, and the `queue` of the one that
had the CPU a little later.  A thread that calls the kernel on another CPU than the first has a
`queue` too: it goes on on the first.  There a thread goes into the kernel and comes back without a
step.  So the clock looks, 100 times a second, and when that has changed it writes a `run` once more
for the thread that is there: `MODE` can be 10 ms behind on the first CPU.

The number of threads at the top is that of the beginning, without those that are idle.

### /proc/netif

One row per registered network interface (`netif_for_each` walk of
the registry).  Columns: name, flags, MTU, IPv4 address, netmask.
A second table has the traffic since boot, as Solaris's kstat does
(`ipackets`, `rbytes`, `opackets`, `obytes` in `struct netif`): the
drivers count whole Ethernet frames, `lo0` IP packets.  Then the gateway
and the name server, if there are any.  The user-facing tool is
`cmd/ifconfig`, which just reads this file and dumps it verbatim; the
dashboard of the iPhone app reads it too.

```
kappara:/# cat /proc/netif
NAME    FLAGS  MTU     IP              NETMASK
eth0    UP      1500  10.0.2.15       255.255.255.0
lo0     UP      1500  127.0.0.1       255.0.0.0

NAME    PACKETS IN    BYTES IN  PACKETS OUT   BYTES OUT
eth0             5        1010            5         908
lo0              0           0            0           0

gateway:  10.0.2.2
dns:      10.0.2.3
```

The read side is this file; mutation goes through the SIOCSIF*
ioctls (`kappara/net/sockio.h`) carried as M_IOCTL down `/dev/udp`
to the IP multiplexor — `ifconfig eth0 <ip> [netmask <m>] [gw <g>]`
drives them, and `dhcpagent` plumbs the DHCP lease the same way at
boot (docs/DLPI.md).

### /proc/arp

One row per live entry in the shared ARP cache (`uts/os/net/arp.c`,
`arp_for_each` snapshot).  Columns: IPv4 address, learned MAC,
interface, seconds since learned/refreshed.  Entries are served
stale after 300 s but re-requested in the background; a MAC change
for a cached IP is logged to the console (`arp: <ip> moved ...`).
The router is there from boot on, because setting a gateway
asks for its address; other machines appear once there is traffic with
them.  Solaris equivalent: `arp -a`.

```
kappara:/# cat /proc/arp
IP               MAC                IF     AGE
10.0.2.2         52:55:0a:00:02:02  eth0      4s
```

### /dev/eth0 (raw datalink, mini-DLPI)

Not a /proc entry but registered dynamically alongside: each
Ethernet driver calls `dl_register`, creating a raw datalink cdev.
Open it, do the `DL_INFO_REQ`/`DL_BIND_REQ` handshake over
putmsg/getmsg (`kappara/net/dlpi.h`), then read/write complete
Ethernet frames.  `DL_BIND_REQ.dl_sap` filters by ethertype
(0 = everything — a two-line tcpdump).  `dhcpagent` is the primary
consumer.

### /proc/tcp

One row for every stream to `/dev/tcp`, in the order in which they were opened
(`tcp_for_each_tcb`): connections, ports that wait, and streams that are open and nothing
more.  The text goes to the reader in pieces, so the number of rows has no limit
(ADR-0022).  Columns:
state, local port, peer (ip:port or `-` for unconnected), send-buffer
length, send window (`swnd`, peer's last advertised receive window),
receive window (`rwnd`, what we'd advertise right now), congestion
window (`cwnd`, RFC 5681 in-flight cap), slow-start threshold
(`ssthresh`), smoothed RTT, current RTO.  Listener TCBs with queued
pending SYNs append `backlog=N` -- the depth of the multi-accept
ring (`TCP_LISTEN_BACKLOG`, currently 8).  TCBs partway through fast
recovery append `dupacks=N` -- the running count of consecutive
duplicate ACKs (resets to 0 on the first new ACK).  When RFC 7323
window scaling is negotiated, the row appends `wscale=N` -- peer's
shift factor (`s->snd_wnd_shift`); we always advertise 0.

State names match the RFC 793 graph:

| State          | Meaning                                              |
|----------------|------------------------------------------------------|
| `CLOSED`       | TCB allocated, nothing bound yet                     |
| `BOUND`        | `T_BIND_REQ` succeeded, no `T_LISTEN_REQ` yet        |
| `LISTEN`       | accepting inbound SYNs into the backlog ring         |
| `SYN_SENT`     | active opener; sent SYN, waiting for SYN-ACK         |
| `SYN_RECEIVED` | passive opener; sent SYN-ACK, waiting for ACK        |
| `ESTABLISHED`  | both sides have agreed on ISS+1; data flows          |
| `FIN_WAIT_1`   | sent our FIN; awaiting ACK and/or peer FIN           |
| `FIN_WAIT_2`   | our FIN ACK'd; awaiting peer's FIN                   |
| `CLOSE_WAIT`   | peer FIN'd us; user hasn't sent `T_ORDREL_REQ` yet   |
| `CLOSING`      | simultaneous close; our FIN crossed peer's FIN       |
| `LAST_ACK`     | passive-closer sent FIN; awaiting peer's final ACK   |
| `TIME_WAIT`    | active-closer 2*MSL sweep; absorbs FIN retransmits   |

```
kappara:/# cat /proc/tcp
STATE         LPORT  PEER             EXTRAS
LISTEN         24680  -                sbuf=0  swnd=0 rwnd=65535  cwnd=1072 ssthresh=65535  srtt=0ms rto=0ms backlog=2
ESTABLISHED    49152  127.0.0.1:24680  sbuf=0  swnd=65535 rwnd=65535  cwnd=2680 ssthresh=65535  srtt=10ms rto=40ms

segments:  in=237603 out=237603 again=0
rx drops:  ip_runt=0 ip_badver=0 ip_badihl=0 ip_badlen=0
           ip_badcsum=0 tcp_badcsum=0
```

`segments` counts for all connections together, since kappara started: `in`, the segments
that IP gave to TCP, the damaged ones too; `out`, those that TCP gave to IP; and `again`,
those of `out` that were sent a second time because no confirmation came.  A connection of
kappara to itself counts every segment twice, once on each side.

`rx drops` counts the packets that were thrown away as they came in, and why: too short, not
IPv4, a wrong length, or a checksum that does not fit.

The user-facing tool is `cmd/netstat`, which concatenates
`/proc/netif`, `/proc/slip`, and `/proc/tcp`.

### /proc/slip

Counters for `slip0`, IP over a serial line.  The driver needs the second
serial port of a Raspberry Pi 3, so on `virt` this always says
`(slip not initialised)`.

### /proc/acpi

Summary of what `acpi_init()` (AWS.md stage C) pulled out of the
ACPI static tables.  Empty / "not present" line when booted via
`-kernel` (no EFI Configuration Table to walk).

```
kappara:/# cat /proc/acpi
rsdp:        0x4c760018
gic_version: 3
gicd_base:   0x8000000
gicr_base:   0x80a0000  len 0xf60000
cpus:        1
  cpu0 mpidr 0x0
pcie_ecam:   0x4010000000  bus 0..255
timer_ns_el1_gsiv:   30
timer_virt_el1_gsiv: 27
fadt_flags:  0x100000
```

Fields come from the MADT (GIC + per-CPU), MCFG (PCIe ECAM), GTDT
(timer GSIVs), and FADT (flags) tables.  Useful for confirming we
agree with the firmware before stage D's `pcie_init` consumes the
ECAM base.

### /proc/pci

PCIe device list produced by `pcie_init()` (AWS.md stage D) walking
the ECAM window.  Each row covers one (bus, dev, fn) endpoint.

```
kappara:/# cat /proc/pci
BDF      VID:DID    CLASS  HDR  MSI-X  BARs
00:00.0  1b36:0008  0600   00   -
00:01.0  1af4:1001  0100   00   0x98   00000001 10000000 0000000c 00000080
```

Columns:
- **BDF**: bus:device.function
- **VID:DID**: vendor / device ID.  Amazon vendor 0x1d0f's ENA
  (0xec20) and NVMe (0x8061) are called out by name in the boot
  log; here they're shown by raw hex.
- **CLASS**: class+subclass (0x0600 = host bridge, 0x0100 = mass
  storage SCSI controller, ...).
- **HDR**: header type (00 = endpoint, 01 = bridge).
- **MSI-X**: capability offset (or `-` if the cap isn't present).
- **BARs**: raw BAR values (unsized -- sizing requires a write/read
  cycle that's the driver's job).

Empty when MCFG isn't present (no UEFI / no ACPI).

### /proc/efi

EFI memory map snapshot captured by `efi_main` before
`ExitBootServices` (AWS.md stage B).  One row per descriptor.

```
kappara:/# cat /proc/efi
TYPE          START              PAGES     END
Conventional  0x0000000040000000      512  0x0000000040200000
LoaderCode    0x0000000040200000     8197  0x0000000042205000
Conventional  0x0000000042205000     7675  0x0000000044000000
BootData      0x0000000044000000       32  0x0000000044020000
...
ACPIReclaim   0x000000004c760000       16  0x000000004c770000
```

Type names follow the UEFI spec (Reserved, LoaderCode/Data,
BootCode/Data, RuntimeCode/Data, Conventional, Unusable,
ACPIReclaim, ACPINVS, MMIO, MMIOPort, PalCode, Persistent);
unknown types print as `?`.  Empty when booted via `-kernel`.

`ACPIReclaim` is where the firmware-installed static tables live
(RSDP / XSDT / MADT / ...); the kernel must NOT hand those pages
to the PMM until acpi_init has finished walking them.  The PMM takes everything from
`__kernel_end` to the end of memory, these pages included.  That works because `kmain`
calls `acpi_init`, which copies what it needs, before `pmm_init`;
when stage D consumes the EFI memory map directly it'll filter
this type explicitly.

### /proc/nvme

NVMe controller summary populated by `nvme_init()` (AWS.md stage F)
after Identify Controller + Identify Namespace land.  Useful for
confirming the model + namespace size match what we booted with.

```
kappara:/# cat /proc/nvme
version:     1.4.0
bar0:        0x8000000000
vid:         0x1b36
model:       QEMU NVMe Ctrl
serial:      kapparanvme
firmware:    8.2.2
ns1_blocks:  32768
ns1_lba:     512 bytes
ns1_size:    16 MB
```

Empty / "no controller" line when no PCI device with class
0x0108 (Mass Storage / NVM controller) was found -- the usual
`-kernel` case.

### /proc/mounts

What is mounted.  One row per mounted block_device with its
mountpoint path, its type of file system (the names are in `/proc/vfssw`), and the space that the file system
can use and has free.  Backs the `mount` userspace
command.  A second table says how much each of these disks has worked.

```
kappara:/# mount
DEVICE     MOUNTPOINT     FSTYPE  SPACE
ramdisk0  on  /usr/bin  type kfs  512 KB, 244 KB free
nvme0n1p1  on  /home  type kfs  1015808 KB, 983280 KB free

DISK       BLOCKS READ  WRITTEN
ramdisk0            12      240
nvme0n1p1          486     1170
```

The second table counts, for each mounted disk, the blocks of 4096 bytes that its driver has
read and written since kappara started.  These are real transfers: a block that the buffer
cache still has is not read again and not counted, so `BLOCKS READ` stays small.  kfs writes
a block at once, so every change of a file is in `WRITTEN`.

`nvme0n1p1` only shows up under UEFI boot when an NVMe controller
is present (AWS.md stage F.1).  The iPhone bundle has `vioblk0` for `/home`
([`PHONE.md`](PHONE.md)), and without any disk it is `ramdisk1`, in memory.  Runtime `mount` / `umount` (taking
device + path arguments) isn't wired yet -- the kernel's
`vfs_mount` is only called from `exec_space_init` at boot.

### /proc/vfssw

The types of file systems that this kernel has, and the functions of each
([ADR-0055](adr/0055-vfs-has-system-vs-table-of-file-systems.md)).  Major 37.

```
kappara:/# cat - /proc/vfssw
TYPE  MOUNTED  INIT      MOUNT      STATVFS
kfs         2  kfs_init  kfs_mount  kfs_statvfs
```

| Column | What it says |
|---|---|
| `TYPE` | the name of the type |
| `MOUNTED` | how many disks are mounted as this type now |
| `INIT` | the function that is called once, when kappara starts.  It gives the row the other two |
| `MOUNT` | checks a disk and puts its files into the tree of names |
| `STATVFS` | says how big a mounted disk is, and how much of it is free |

In System V the function `vfssw` of the debugger `crash` shows this table.  kappara has no debugger, and the
layout is its own.

### /proc/layers

What a read and a write go through, for each kind of file
([ADR-0056](adr/0056-proc-layers-says-what-a-read-goes-through.md)).  Major 38.  Two of its five parts:

```
kappara:/# cat - /proc/layers

4 files in /home /etc
VFS       sys_read_impl     sys_write_impl
kfs       regfile_read      regfile_write
buffers   bread             bwrite
vioblk    vioblk_strategy   vioblk_strategy
vioblk0   65536 KB

618 files in /usr /lib /etc /bin
VFS       sys_read_impl     sys_write_impl
kernel    blob_read         -
```

Files of one kind have the same functions and are on the same disk.

| Line | What it says |
|---|---|
| the first | how many files of this kind there are, and where: in which directories right under `/`, or under the directory that their disk is mounted on |
| one for each layer | its name, the kernel's function that reads there, and the one that writes.  `-`: there is none |
| the last, for files on a disk | the disk, and how big it is |

A program calls the first layer, and each layer calls the one under it.  The disks in `/dev` are one kind,
whatever their drivers are, so what they have in common ends at the buffers.  A disk without any file has no
part here.  Where the names come from stands in [`ARCHITECTURE.md`](ARCHITECTURE.md), "Which file system a
file is in".

### /proc/buf

What is in the kernel's buffers: the 64 blocks of its disks that were used last
([ADR-0057](adr/0057-proc-buf-says-what-is-in-the-buffers.md)).  Major 39.  Here with five of the 64 lines:

```
kappara:/# cat - /proc/buf

LREAD     812273   blocks asked for
BREAD     179061   of them came from a disk
BWRITE      2972   blocks written to a disk

KIND        BUFFERS
file              2
directory         1
inodes            1
bitmap            1
superblock        0
free             59
-                 0

BUF  DISK      BLOCK  USES  KIND
 14  vioblk0       2     9  inodes
 15  vioblk0       1     9  bitmap
 16  vioblk0     263     4  free
 19  vioblk0     258     1  directory /home
 20  ramdisk0     20     4  file /usr/bin/cat
```

| Where | What it says |
|---|---|
| the first three lines | counted since kappara started, all disks together: the blocks that `bread` was asked for, those of them that were in no buffer, and the blocks written.  The names are those of System V's `sar -b`.  `/proc/mounts` has the last two for each disk |
| `BUFFERS` | how many buffers have a block of this kind |
| `DISK`, `BLOCK` | the disk, and the number of the block on it.  Of a disk that is not mounted, the name of its driver |
| `USES` | how often the block was asked for since it is in this buffer |
| `KIND` | what the block is for: `file` or `directory`, and the name of that; else a word of the file system |

The words of kfs are `inodes`, `bitmap`, `superblock` and `free`: the file is gone, and its block is still in
memory.  `-`: the disk is not mounted, or the buffer is still empty.  How the kernel finds all this out stands
in [`ARCHITECTURE.md`](ARCHITECTURE.md), "What is in the buffers".

### /proc/extents

Which blocks of a disk are whose ([ADR-0059](adr/0059-proc-extents-says-which-blocks-are-whose.md)).  An extent is
a run of blocks side by side.  Major 40.  Here with five of the lines of each of the last two lists:

```
kappara:/# cat - /proc/extents

DISK       BLOCKS  DRIVER
ramdisk0      128  3 ramdisk
vioblk0     16384  5 vioblk

DISK        BLOCK  COUNT  KIND
ramdisk0        0      1  superblock
ramdisk0        1      1  bitmap
ramdisk0        2      2  inodes
ramdisk0        4     94  file
ramdisk0       98     30  free
vioblk0         0      1  superblock
vioblk0         1      1  bitmap
vioblk0         2    256  inodes
vioblk0       258      6  file
vioblk0       264  16120  free

DISK        BLOCK  COUNT  KIND
vioblk0       258      1  directory /home
vioblk0       263      1  file /home/notes.txt
ramdisk0        6      1  directory /usr/bin
ramdisk0       20      2  file /usr/bin/cat
vioblk0       259      1  directory /etc

DISK     INODE  BLOCK    BYTES  FILE
vioblk0      1      2     4096  /home
vioblk0      6      2       11  /home/notes.txt
ramdisk0     1      2     4096  /usr/bin
ramdisk0     9      2     5304  /usr/bin/cat
vioblk0      2      2     4096  /etc
```

| Where | What it says |
|---|---|
| the first list | the disks in the order in which they were mounted, and the number and the name of the driver of each |
| the second list | every block of each disk, in order, and what it is for.  `file`: a file or a directory has it.  The other words are those of the file system, as in `/proc/buf`.  `-`: the file system does not use it, because the disk is bigger than that |
| the third list | the file or directory that has the blocks, in the order of the kernel's tree of names.  One that lies in several pieces has a line for each |
| `BLOCK`, `COUNT` | the number of the first block on the disk, and how many there are side by side |
| the fourth list | the inode of each file and directory: its number on that disk, the block that has the inode, and how many bytes the file has.  An empty file has an inode, and no line in the third list.  V7's command `ncheck` prints such a list of numbers and names ([ADR-0063](adr/0063-snapshot-shows-one-file-and-its-blocks.md)) |

A file that was removed while a program has it open has no name any more.  Its blocks are in the second list and not
in the others.  Which functions of a file system answer all this stands in [`ARCHITECTURE.md`](ARCHITECTURE.md), "What
is in the buffers".

### /proc/bio

Each `read()` and `write()` of a file since the last look, from top to bottom and back
([ADR-0062](adr/0062-calls-shows-one-read-from-top-to-bottom-and-back.md)).  Major 41.  A look ends the record and
begins a new one, as with `/proc/dispq`.  So look once, run a command, and look again:

```
kappara:/# cat /home/notes.txt
some words
kappara:/# cat - /proc/bio

record of 2003 ms, 64 buffers of 4096 bytes

cat 39  /home/notes.txt
=> sys_read_impl       VFS      3, 1024
 -> regfile_read       kfs      byte 0
  -> bread             buffers  block 263
   -> vioblk_strategy  vioblk   vioblk0
   <- vioblk_strategy           25 us
  <- bread                      buffer 24
 <- regfile_read                11
<= sys_read_impl                11

cat 39  /home/notes.txt
=> sys_read_impl       VFS      3, 1024
 -> regfile_read       kfs      byte 11
 <- regfile_read                0
<= sys_read_impl                0
```

The second call tells `cat` that the file is over.

| Where | What it says |
|---|---|
| the first line | how long the record is, and how many buffers the kernel has.  Before the first look there is no record, and the file says so |
| `cat 39` | the program, and the number of its thread.  Behind it stands the file.  `-`: it was removed meanwhile.  Of a path with more than 60 characters only the end is there, after `...` |
| `=>`, `->` | a function of the kernel is called.  Beside it stands its layer, as in `/proc/layers`, and then what it is asked for.  These signs are those of Solaris's `dtrace -F` |
| `<-`, `<=` | the function returns.  Beside it stands what it gives back |
| `3, 1024` | the number of the open file, and how many bytes the program has room for, or sends |
| `byte 0` | where in the file the call begins |
| `block 263` | the number of the block on the disk.  When the file system needs it for itself, its word for it follows, as in `/proc/buf`: `block 1 bitmap` |
| `25 us` | how many microseconds the driver took.  When the block is in memory already, no driver is called |
| `buffer 24` | the buffer that has the block.  `bwrite` gives back `0, buffer 24`: the block is on the disk |
| `... 6 more` | so many more blocks of this call had no room |

A `write()` can have `bflush` in it: kfs waits there until the disk has put down all that was written before.

After 32 calls or 64 blocks the record is full.  Then its last line is `full`, and nothing is written down until the
next look.  What is not in it: streams, which are the terminal, pipes, network connections and `/proc`; a call that has
not returned yet; a block that the driver could not read or write; and what the kernel reads for itself, as when it
starts a program.  The app's Flow takes the record too, so a look there and one with `cat` end each other's record.

### /proc/tellme

What became of the questions that `tellme` was asked since kappara started.  Major 32.

```
kappara:/# cat - /proc/tellme

questions:                      12
by the model, with texts:       12
by the model, learned:           0
without a model:                 0

model alone:                     0
```

- `questions` is the sum of the three rows under it.
- `by the model, with texts`: the language model answered with the nearest pieces of kappara's
  texts in front of the question ([`TELLME.md`](TELLME.md)).
- `by the model, learned`: the model answered without a text.  Since ADR-0029 that happens only
  where kappara has a model and no index of its texts.
- `without a model`: this kappara has no language model, and `tellme` said so.  That is every
  question after a plain `make`.
- `model alone` counts `tellme -m`, which is not among the questions.

Until ADR-0028 two more rows counted a taught answer and a value from `/proc` that were shown
as they are.  The model reads both now, like every other text.

Only `tellme` knows what became of a question, so it tells the kernel: after each answer it
opens this file and writes one word (`count_as` in `cmd/tellme.c`), as the shell writes `off`
to `/proc/ftrace`.  The words are `model`, `learned`, `without` and `alone`;
anything else is dropped.  `tellme -n`, which only shows
the pieces, writes nothing.  The kernel only counts (`proc_tellme_wq_putp` in
`uts/os/fs/procfs.c`), in plain counters: only the first CPU runs kernel code.  Nothing is
stored, so a restart begins at 0, like the network card's totals.

The dashboard of the iPhone app reads this file through the monitor (`status_tellme` in
`ios/app/status.c`) and shows the shares in its model card ([`APP.md`](APP.md)).  It finds the
rows by the words before the colons, so those are not to be changed lightly; `make
check-status` asks two questions and checks the counts.

## How to add a new /proc entry

Three steps:

1. **Claim a major** in `include/kappara/io/cdevsw.h` (`CDEV_MAJ_PROC_*`).
2. **Write the snapshot generator** in `uts/os/fs/procfs.c`.  Pattern:
   ```c
   static struct procbuf foo_pb;

   static int proc_foo_qopen(queue_t *q)
   {
       pb_reset(&foo_pb);
       pb_str(&foo_pb, "header\n");
       /* ... append rows ... */
       pb_flush_to_q(&foo_pb, q);   /* also sends M_HANGUP */
       return 0;
   }

   PROC_DRIVER(foo, proc_foo_qopen);
   ```
3. **Register** in `proc_init`:
   ```c
   cdev_register(CDEV_MAJ_PROC_FOO, "proc-foo", &foo_streamtab, CDEV_CLONE);
   vfs_mknod_chrdev(proc, "foo", MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_PROC_FOO));
   ```

`CDEV_CLONE` says that the driver takes clone opens.  Without it the open
of the clone node is refused (ADR-0018).

`pb_flush_to_q` automatically appends an `M_HANGUP` message so `cat`
exits after the snapshot is drained.

`cdevsw[]` has room for `CDEV_MAX` majors, 48 since `/proc/extents` took number 40.

An entry that also takes writes has a put procedure of its own on the write side instead of
`PROC_DRIVER`: see `proc_ftrace_wq_putp` and `proc_tellme_wq_putp`.  The program opens the file,
which fills the read side and hangs up, and then writes; a write still goes down after the
hang-up.
