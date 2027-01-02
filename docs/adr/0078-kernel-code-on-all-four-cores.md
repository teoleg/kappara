---
id: ADR-0078
title: Kernel code on all four cores, in Solaris' way, in six steps
status: proposed
date: 2027-01-02
paths:
  - "uts/aarch64/trap.c"
  - "uts/os/core/*.c"
  - "uts/os/fs/*.c"
  - "uts/os/io/*.c"
  - "uts/os/net/*.c"
  - "uts/os/proc/*.c"
  - "uts/os/user/user.c"
  - "uts/virt/timer.c"
  - "uts/virt/telnetd.c"
  - "uts/virt/virtio_blk.c"
  - "uts/virt/virtio_net.c"
  - "include/kappara/core/*.h"
  - "include/kappara/fs/*.h"
  - "include/kappara/io/*.h"
  - "include/kappara/proc/*.h"
---

# ADR-0078: Kernel code on all four cores, in Solaris' way, in six steps

**This is a plan.  Nothing of it is built.**  Until it is, ADR-0006 holds: only the first core runs kernel code.

## Context

- Today Core 0 runs all kernel code.  Cores 1 to 3 run programs.
- Play shows what that costs: a process makes a system call and waits for Core 0, while other cores rest.
- ADR-0006 says that SVR4/MP and Solaris went on from there, to a lock for each structure.  This plan goes that way.
- The owner wants it close to Solaris.

**How much is touched**, counted on 2 January 2027 in 67 files with 33,981 lines.  "Shared" are the functions that touch
data which two cores could touch at the same moment.

| Part | Functions | Shared |
|---|---|---|
| scheduler | 117 | 96 |
| files: VFS, kfs, buffers, `/proc` | 254 | 151 |
| streams, terminals, modules | 223 | 129 |
| network | 172 | 149 |
| system calls, signals, processes, memory | 190 | 76 |
| drivers | 186 | 51 |
| the rest | 137 | 39 |
| all | 1,279 | 691 |

**What Solaris says**, read in its headers and its manual:

| Where | What |
|---|---|
| `mutex.h` | "spin if owner is running, otherwise block"; "expected to be used in almost all of the kernel" |
| `mutex(9F)` | "Always acquire mutexes in a consistent order" |
| `conf.h` | "All drivers must be MT-safe, and must advertise this by specifying D_MP" |
| `conf.h` | `D_MTPERMOD`: "per module single threaded" |
| `thread.h` | `t_bound_cpu`: "cpu bound to, or NULL if not bound" |

## Decision

### The rules

**1. Each piece of data has a lock.**  The kinds and their names are Solaris':

| Lock | For | Who finds it taken |
|---|---|---|
| mutex | what only threads touch | spins while its owner is on a core, else sleeps |
| spin lock, is there | what an interrupt touches too | masks interrupts and spins |
| read-write lock | what is read often and changed seldom | sleeps |
| condition variable | waiting until something happens | sleeps, and gives its mutex back meanwhile |
| semaphore | a buffer, a disk | sleeps |

**2. What has its locks says so, with Solaris' `D_MP`.  What has none works on Core 0, as today.**  The word stands at each
system call, file system, driver and module.  Where it is missing, the thread is bound to Core 0 for that time, with Solaris'
`affinity_set()` and `affinity_clear()`.  So nothing runs without protection in between.  And if a part makes trouble on the
phone, one word is taken away and it works on Core 0 again.

**3. A forgotten lock is found at the first call, not by chance.**  Each function that needs a lock says so in its first
line: `VERIFY(MUTEX_HELD(&m->vfs_lock))`.  If it is not held, kappara stops and says where.  If two threads wait for each
other's mutex, kappara stops and names both.

**4. Six steps, each with its own text, its own yes and its own version.**  Step 1 is the biggest and comes as two versions.
After step 3 the owner looks at Play and decides whether 4 to 6 come.

| Step | What | Lines |
|---|---|---|
| 1a | any core goes on with a thread in the kernel | 210 |
| 1b | the locks, and files | 600 |
| 2 | streams, terminals, network | 500 |
| 3 | processes, signals, memory | 200 |
| 4 | interrupts run as threads | 250 |
| 5 | a more urgent thread takes the core from one in the kernel | 180 |
| 6 | a queue for each core | 300, and the app's page |

The lines are Claude's estimate: every third of the shared functions takes a lock, five lines each, and the new code.  It can
be half as much or double.

### Step 1a (planned): any core goes on with a thread in the kernel

A system call will begin on the core where its program is.

```diff
 trap_dispatch():  a system call
-	sched_enter_kernel();				/* go to Core 0 */

 trap_sync():
+	const struct sysent *e = &sysent[num];
+	if (!(e->sy_flags & D_MP)) affinity_set(0);	/* from here on Core 0 */
 	tf->x[0] = e->sy_call(...);
+	if (!(e->sy_flags & D_MP)) affinity_clear();

 the table of system calls
-	[SYS_getpid] = sys_getpid,
+	[SYS_getpid] = { sys_getpid, D_MP },

 sched.c, eevdf.c:  may core c go on with thread t?
-	c == MASTER || t->t_in_user
+	!t->t_bound_cpu || t->t_bound_cpu == c
```

- The first four are `getpid`, `getpgrp`, `clock_gettime` and `yield`.  The time gets a lock.
- The first use of the registers for decimals will not need Core 0 any more.
- Bound to Core 0 stay: kernel threads, a new program until its own code begins, and the delivery of signals.
- On Cores 1 to 3 a turn can then end in the middle of a call.  The call is finished first, as on Core 0 today.
- Blue and green stay as they are.  The app needs no change: it draws what ftrace says.

### Step 1b (planned): the locks, and files

```c
void mutex_enter(kmutex_t *mp)
{
	while (!take(mp, curthread)) {			/* one atomic step */
		if (on_a_core(mp->m_owner)) continue;	/* it is done soon */
		mutex_sleep(mp);			/* mutex_exit() wakes it */
	}
}
```

| Lock | One for each | Protects |
|---|---|---|
| `f_tlock` | open file | its position |
| `i_rwlock` | file, directory | many read, or one writes |
| `i_contents` | file on kfs | its size, and where its blocks are |
| `vfs_lock` | mounted disk | which blocks and inodes are free |
| `b_sem` | buffer | its 4 KB |
| a semaphore | disk | one request at a time |
| `buf_lock`, is there | buffer cache | which buffer has which block |

- They are taken in this order.  Of two directories the upper one comes first.  Only one `rename` runs at a time.
- On a path, the lock of the next directory is taken before the one above is given back.
- `D_MP` get kfs, the files inside the kernel, `/dev` as a directory, the disk of QEMU and the phone, and the disks in memory.
- `fs read` from the buffers will run on all cores at once.  `fs write` will not: there is one disk.  Who waits for it sleeps,
  and its core is free for others.

### Step 2 (planned): streams, terminals, network

Each module gets a perimeter, `D_MTPERMOD`: one thread at a time is in it.

```c
int putnext(queue_t *q, mblk_t *mp)		/* without the case that there is no next one */
{
	unsigned long f = spin_lock_irq_save(&q->q_lock);	/* nobody takes the next one away now */
	queue_t *next = q->q_next;
	int in = sq_enter(next, mp);		/* 0: somebody is in there, and mp waits */
	spin_unlock_irq_restore(&q->q_lock, f);
	if (in) {
		next->q_qinfo->qi_putp(next, mp);
		sq_leave(next);			/* first what came in the meantime */
	}
	return 0;
}
```

- An interrupt that finds the module busy leaves its message there.  It never waits.
- TCP keeps its interrupt out at eight places by hand today.  Then it stays out of the whole module.
- A message that comes back to the module that sent it waits until that one is done.  Today it goes in at once, in the middle.
- Each stream gets `sd_lock` and each queue `q_lock`.  The two ends of a pipe are locked by their address, as in `strsubr.h`.
- Open, close, `/proc` and kernel threads may wait for a perimeter.  A put or service procedure never does.
- About 20 calls go past STREAMS today, straight into another module, such as `ip_send` and `tcp_kaccept`.  They become
  messages, or take the lock of the table that they read.
- A service procedure runs on the core that asked for it: before a program goes on, and before the core rests.
- `/proc` writes its texts into fixed places.  It gets one mutex for all its files.

### Step 3 (planned): processes, signals, memory

| Lock | Protects |
|---|---|
| `pidlock`, today `tid_lock` | the table of processes, and who has ended |
| `p_lock` | one process: its signals, stop and go on |
| `a_lock` | a program's memory: `mmap`, `munmap`, `brk`, `fork` |
| `ct_mutex` | the list of those who sleep until a time |

- Then all four cores are equal for kernel code.  Only the interrupts of the devices stay on Core 0.
- Points 1 and 2 of ADR-0006 end, and `sched_enter_kernel()` goes.
- `D_MP` stays at drivers and modules, as in Solaris.  At system calls and file systems it goes, because all have their locks.

### Step 4 (planned): interrupts run as threads

```diff
 irq_dispatch() in timer.c:  the one line that changes there
 	gic_eoi(iar);
 	intr_begin(device[intid - 48].kind);
-	device[intid - 48].handler();
+	intr_thread(device[intid - 48].handler);
 	intr_end();
```

- The handler gets a stack of its own and is a thread (`cpu_intr_thread`).  The interrupted thread waits below it (`t_intr`).
- If the handler finds a lock taken, it sleeps, and the interrupted thread goes on.
- The locks of the streams then no longer mask interrupts.
- `gic.c` is not touched: already today an interrupt is ended there before its handler runs.

### Step 5 (planned): a more urgent thread takes the core from one in the kernel

```diff
 the end of an interrupt that came in the middle of kernel code
+	if (curcpu()->cpu_kprunrun && !curthread->t_preempt) kthread_preempt();
```

- `kpreempt_disable()` and `kpreempt_enable()` stand around what belongs to one core.
- `curthread` has to be found with one instruction.  Today it takes two, and between them the thread could change its core.
- Who holds a mutex gets the priority of the most urgent one that waits for it (`ts_inheritor` in `turnstile.h`).
- Point 3 of ADR-0006 ends.

### Step 6 (planned): a queue for each core

- It is Solaris' `cpu_disp`.  A thread goes into the queue of the core where it was.  A core that rests takes a thread from
  another queue, if it is not bound (`disp_max_unbound_pri`).
- EEVDF keeps one queue for all cores.  Solaris has such a queue too: `cp_kp_queue`, "partition-wide kpreempt queue".
- The app's Scheduler will draw a queue for each core.  How it looks is shown first.
- Point 4 of ADR-0006 ends.

## Found while reading

These are harmless as long as one core runs the kernel.  The steps repair them.

| Where | What | Step |
|---|---|---|
| `buf.c`: `getblk()`, `biowait()` | Who waits for a busy buffer goes to sleep and keeps `buf_lock`.  With two cores everything would stand still the first time | 1b |
| `virtio_blk.c` | Interrupts are masked until the disk has answered | 1b |
| `streams.c`: `remove_runlist()` | It looks only at the list of its own core | 2 |
| `process.c` | `vm->refs` and `next_pid` are counted with a plain `++` and `--`, and nobody takes `vm->lock` | 3 |

## Not like Solaris

| What | Until |
|---|---|
| `D_MP` also stands at system calls and file systems | step 3 |
| A part without locks is bound to Core 0.  Early Solaris 2 had one lock around old drivers (from memory).  Here that is not enough: the old parts mask interrupts, and that helps only on the core where they come | step 3 |
| Interrupts are no threads, so the streams have spin locks | step 4 |
| A thread in the kernel keeps its core, as in System V Release 4 | step 5 |
| Who holds a lock does not get the priority of those who wait for it | step 5 |
| One queue for all cores | step 6 |
| Who leaves a module works off all that came meanwhile.  Solaris gives the rest to threads in the background (`strsubr.h`) | stays |
| TCP and IP have one perimeter each.  Solaris has finer locks there (from memory) | stays |
| The clock's interrupt is no thread.  In Solaris it is one (from memory) | stays |
| The time is read under a lock.  Solaris reads it without one, and again if it has changed (from memory) | stays |
| Two threads that share one open file read one after the other.  POSIX wants that (from memory) | stays |
| One lock for all small pieces of kernel memory, `kmem_lock`.  Solaris also has one for each core (`cc_lock`) | stays |
| The disk's driver waits in a loop, and not for an interrupt | the disk gets its interrupt |
| The checks of rule 3 are always on.  In Solaris they are `ASSERT`, and only its kernel for debugging has them (`debug.h`) | stays |
| No statistics of locks, `lockstat(8)` | stays |

What is marked "from memory" is looked up before its step is built.  If that is not possible, the owner is told.

## Files

| Step | Code | Texts |
|---|---|---|
| 1a | new `include/kappara/core/conf.h`; `proc/sched.h`, `proc/eevdf.h`; `uts/os/proc/`: `sched.c`, `eevdf.c`, `syscall.c`; `uts/aarch64/trap.c`; `uts/os/user/user.c`; `uts/os/core/clock.c`; comments in `procfs.c`, `main.c`; `cmd/load.c`, `cmd/test.c`; `tools/test-status.c` counts the calls of all cores | `docs/`: ARCHITECTURE, PROCFS, FTRACE, APP, SHELL; `man/`: cpu, scheduler, syscalls, interrupts, load; `CLAUDE.md`; ADR-0006, 0009, 0034, 0076 |
| 1b | new `include/kappara/core/mutex.h`, `uts/os/core/mutex.c`; `Makefile`; `fs/vfs.h`, `fs/buf.h`, `fs/bdevsw.h`; `uts/os/fs/`: `vfs.c`, `kfs.c`, `procfs.c`, `ramdisk.c`; `uts/os/io/`: `buf.c`, `bdevsw.c`, `bram.c`; `uts/virt/virtio_blk.c`; `syscall.c`, `user.c`; `tools/test-kfs.c` gets stand-ins for the locks; `cmd/test.c` | ARCHITECTURE, APP; `man/`: locks, filesystem, cache, drivers, test; `CLAUDE.md`; ADR-0075 |
| 2 | `io/`: `streams.h`, `stream_head.h`, `cdevsw.h`, `poll.h`; `net/`: `ip.h`, `tcp.h`; all of `uts/os/net/`; `uts/os/io/`: `streams.c`, `stream_head.c`, `cdevsw.c`, `ldterm.c`, `tty.c`, `vt.c`, `modeldev.c`, `poll.c`; `uts/virt/`: `virtio_net.c`, `virtio_console.c`, `virtio_model.c`, `miniuart.c`, `fbcon.c`, `telnetd.c`; `procfs.c`, `sched.c`; `cmd/test.c` | ARCHITECTURE; `man/`: locks, streams, network, drivers; ADR-0022, 0024, 0038, 0044 |
| 3 | `proc/`: `process.h`, `sched.h`, `signal.h`, `user.h`; `uts/os/proc/`: `process.c`, `sched.c`, `signal.c`, `syscall.c`; `user.c`; `uts/os/core/kmem.c`; `uts/aarch64/`: `trap.c`, `mmu.c`; `cmd/test.c` | ARCHITECTURE, PROCFS, APP, SHELL, FTRACE; `man/`: processes, signals, memory, scheduler, cpu, locks, compare, adr; `CLAUDE.md`; ADR-0006, 0009, 0025, 0033 |
| 4 | `timer.c`, one line; `trap.c`, `sched.c`, `sched.h`, `mutex.c`, `streams.c`, `stream_head.c` | ARCHITECTURE; `man/interrupts.txt`; ADR-0047 |
| 5 | `spinlock.h`, `mutex.c`, `sched.h`, `sched.c`, `trap.c` | ARCHITECTURE; `man/scheduler.txt`; ADR-0006 |
| 6 | `sched.h`, `sched.c`, `eevdf.c`, `procfs.c`, `ftrace.c`; `ios/app/`: `runq.c`, `ProcessorPage.m`, `Machine.m`; `tools/test-status.c`, `tools/check-screens.py`; `cmd/test.c` | ARCHITECTURE, PROCFS, APP; `man/scheduler.txt`; ADR-0006, 0034 |

Not touched in any step: `gic.c`, and the files for AWS, `ena.c`, `nvme.c` and `efi_main.c`.  The two AWS drivers stay on
Core 0.

## Tests

**Two are new.**  They go into the list of ADR-0075.

| Test | What it does | What it shows | Time |
|---|---|---|---|
| `load proc call`, from 1a | Each thread asks for its own number and for the time, again and again | The number is always its own, and the time never goes back | 2 s in `load all` |
| `locks` in `test all`, from 1b | Four threads work at the same moment in the same place | Nothing is lost, and nothing is mixed | 1 s for each part, estimated |

The parts of `locks`:

- 1b: each makes, renames and removes 50 files in one directory.  All write 200 records of 16 bytes into one open file.  Then
  no file is left over, and there are 800 whole records.
- 2: all write into one pipe, and one reads 800 whole records.  A module goes on and off a stream while another thread writes
  through it.
- 3: all fork and wait, and each gets the answer of its own child.

**On Claude's computer, before each push:**

| Step | Tests | Time |
|---|---|---|
| 1a | `dispq` three times, `queues`, `turn`, `eevdf`, and `check-status` | 75 s, measured with ADR-0076 |
| 1a | `clock`, `sigcpu`, `fp` | 10 s, estimated |
| 1b | `check-kfs`, `locks`, `rename` | 1 min, estimated |
| 2 | `locks`, `pipe`, `pipework`, `pipefull`, `poll`, `push`, `tcp`, `tcpmulti`, `tcpbig`, `udp`, `dl` | 1 min, estimated |
| 3 | `locks`, `fork`, `wait`, `sig`, `mask`, `segv`, `threads`, `jobs`, `mmap`, `munmap` | 30 s, estimated |
| all | Speed with the old and the new kernel: `load sched switch`, `load net send`, `load fs write` | 60 s, measured with ADR-0076 |

The tests of steps 4 to 6 are named in their own texts.

**At GitHub:** the list of ADR-0075, with the two new ones.

## What Play shows

| After | Command | Before | Then |
|---|---|---|---|
| 1a | `load -t 60 -j 4 proc call &` | all four green: one on Core 0, three in the queue | four green on four cores |
| 1b | `load -t 60 -j 4 fs read &` | the same | four green on four cores |
| 2 | `load -t 60 -j 4 streams pipe &` | the same | green on several cores |
| 3 | `load -t 60 -j 4 mem take &` | the same | green on several cores |
| 5 | any | a green one keeps its core until its call is over | it can lose it before |
| 6 | any | one queue | a queue for each core |

A thread that waits for a lock is green while it spins, and leaves its core when it sleeps.  Play does not say which lock
it waits for.

## Consequences

- After step 3 the work of the kernel is spread over all cores.
- Each later change of kernel code has to say which lock protects its data.  `CLAUDE.md` gets that rule in place of "Only the
  first CPU runs kernel code".
- New faults become possible: two cores change the same thing, or wait for each other.  They come seldom and look like chance.
  Rule 3 makes many of them loud.
- A lock costs time even when nobody else wants it.  The speed test shows how much.
- The kernel gets about 2,200 lines longer, which is 7 in 100.

## Alternatives

- **Claude's first text: a mark of our own, and own locks in each part.**  About as many lines.  Without perimeters about 70
  functions of the network and the terminals need locks of their own.  The owner did not agree to it, and asked for a way
  closer to Solaris.
- **One lock around the whole kernel.**  Little work.  Kernel code could run on each core, but only on one at a time, so the
  others would still wait.
- **All steps in one version.**  Nothing could be tested in between, and a fault could be anywhere.
- **Stop after step 3.**  This stays open.  Then the cores are equal, and only the last three things are missing that Solaris
  has.

## When it was built

It is not built.  Claude proposed it on 2 January 2027, and the owner keeps it as `proposed` for now.
