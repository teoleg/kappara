---
id: ADR-0065
title: ftrace as in Linux, in every kernel
status: accepted
date: 2027-01-01
paths:
  - "uts/os/core/ftrace.c"
  - "uts/aarch64/ftrace.S"
  - "include/kappara/core/ftrace.h"
---

# ADR-0065: ftrace as in Linux, in every kernel

## Context

The owner: "u have expose a lot of stuff theu proc something that could have been solved thru ftrace i beliebe which is
there but not been used at all", then "i like linux ftrace that what i put orginally".

ftrace is in kappara since June 2026.  But it works only in a kernel built with `make TRACE=1`, where each function makes
two calls more, all the time.  No version for the phone was built that way.  And Claude built recorders of its own beside
it: `/proc/dispq`, `/proc/bio`, and whom an interrupt woke in `/proc/intr`.

Linux has ftrace in the normal kernel, with "virtually no overhead" while it is off.

This is the first of four parts.  Each gets its own text, its own yes and its own version.

| Part | New | Goes |
|---|---|---|
| 1 | functions: `function`, `function_graph` | the two calls in each function |
| 2 | events: `sched_switch`, `sched_wakeup`, interrupts, system calls, disk | |
| 3 | Scheduler and CPU in the app draw the events | `/proc/dispq`, the second list of `/proc/intr` |
| 4 | Flow in the app draws `function_graph` | `/proc/bio` |

What shows the state of this moment stays in `/proc`: `runq`, `buf`, `extents`, `layers`, the table in `intr`.

## Decision

### 1. What one types and sees

```
ftrace function_graph sys_read_impl cat
cat /etc/TIMEZONE
ftrace dump
```

```
# tracer: function_graph
# CPU DURATION  FUNCTION CALLS
0)           | sys_read_impl() {
0)    0.1 us |   user_ptr_ok();
0)           |   regfile_read() {
0)           |     bread() {
0)    0.3 us |       getblk();
0)           |       strategy_and_wait() {
0)    0.1 us |         bdev_lookup();
0)           |         vioblk_strategy() {
0) + 22.6 us |           request();
0)           |           biodone() {
0)    0.1 us |             kthread_wake_all();
0)    0.3 us |           }
0) + 23.5 us |         }
0)    0.1 us |         biowait();
0) + 24.1 us |       }
0) + 24.9 us |     }
0)    0.3 us |     copy_to_caller();
0)           |     brelse() {
0)    0.1 us |       kthread_wake_all();
0)    0.3 us |     }
0) + 25.8 us |   }
0) + 26.2 us | }
```

`sys_read_impl` is VFS, `regfile_read` kfs, `bread` the buffers, `vioblk_strategy` the driver.  These are the functions of
today's kernel, in the order in which they call each other.  The times are invented.  `+`: more than 10 µs, as in Linux.
A second, short one follows, in which `cat` learns that the file ends.

| One types | One gets |
|---|---|
| `ftrace function_graph sys_read_impl cat` | each `sys_read_impl` of `cat`, and all that it calls |
| `ftrace function_graph sys_read_impl` | the same for every program |
| `ftrace function_graph` | every function |
| `ftrace function bread` | a line for each call of `bread`, and who called |
| `ftrace on`, `off`, `reset`, `dump` | as today |

`function` prints lines like this one.  When no function has the name, ftrace says so.

```
cat-39 [000] 84.120934: bread <-regfile_read
```

`/proc/ftrace` takes the same words and prints the same, as today.

### 2. How it works

The compiler puts an empty instruction at the start of each function, and two in front of it: about 825 functions, counted in
the kernel of 2.0.58.  It also makes the list of these places.  The five files that ftrace itself needs stay out, as today.

```make
-ifeq ($(TRACE),1)
-    CFLAGS += -finstrument-functions
-endif
+CFLAGS += -fpatchable-function-entry=3,2 -fno-ipa-ra
```

`ftrace function_graph` writes into them while kappara runs, and `ftrace off` takes it out again:

```
         off        on
         nop        mov x9, x30
         nop        bl  ftrace_caller
bread:   nop        b   bread - 8
         stp ...    stp ...
```

`function_graph` must see the end of a function too.  So it puts its own address where the function returns to.  The right
one waits in a list of the thread:

```c
 struct kthread {
+	struct ftrace_ret *t_ret;	/* where its functions return to, while function_graph is on */
```

There is one buffer for all CPUs, so the order is exact.  When it is full, the oldest steps go, as today:

```c
-static struct ftrace_event rings[4][256];
+static struct ftrace_event ring[2048];
```

`make TRACE=1` stays for the start of kappara: then `function` is on from the first line of `kmain`, as today.

### 3. What is different from Linux

| Linux | kappara |
|---|---|
| a directory of files, `/sys/kernel/tracing` | one file and one command, as today |
| two empty instructions in each function (from memory) | one, because in the app each one costs time |
| a buffer for each CPU | one, because the other CPUs run almost only programs |
| `tracing_on` 0 only stops the writing | `off` also takes the calls out |
| one program, by its number | by its name, because its number is only known when it runs |
| several names, and `*` | one name |
| each line of `function` has four signs for the state of the CPU | left out |
| names with an ending of the compiler, `.constprop.0` (from memory) | without the ending |
| can print what a function gave back | comes with part 4, which needs it |

Of Linux only the documentation was read, and none of its code:
[ftrace.rst](https://raw.githubusercontent.com/torvalds/linux/master/Documentation/trace/ftrace.rst),
[events.rst](https://raw.githubusercontent.com/torvalds/linux/master/Documentation/trace/events.rst).

### 4. Linux in our rules

`CLAUDE.md` says that Linux is never the source of an idea.  ftrace is the one exception, by the owner's word.
`CLAUDE.md`, `README.md`, `docs/ARCHITECTURE.md` and `man compare` get this sentence:

> One part follows Linux: ftrace, which shows the functions of the kernel while they run. Solaris had that first, in DTrace.

That Solaris had it first is from memory: Solaris 10 in 2005, Linux in 2008.  What DTrace shows of a function stands in
[its guide](https://docs.oracle.com/cd/E18752_01/html/817-6223/chp-fbt.html), read only in a web search.

### 5. New words in the manual, `man ftrace`

> ftrace shows which functions of the kernel run. function_graph shows a function and all that it calls, and how long each
> took. function prints a line for each call, and who called. Without a name, every function is shown. A second name is a
> program: then only its calls are shown. off stops it. dump prints the last 2048 steps.

The example above follows there.  In `man crash` the words "A kernel built with make TRACE=1" go.

## Files

| What | Files |
|---|---|
| kernel | `Makefile`, `uts/virt/linker.ld`, `uts/aarch64/ftrace.S` (new), `uts/os/core/ftrace.c`, `include/kappara/core/ftrace.h`, `uts/os/core/kallsyms.c`, `include/kappara/core/kallsyms.h`, `include/kappara/proc/sched.h`, `uts/os/proc/sched.c`, `uts/os/fs/procfs.c`, `uts/os/main.c` |
| the command | `user/init.c` |
| the app | `ios/release` (60) |
| texts | `docs/FTRACE.md`, `docs/BUILDING.md`, `docs/PROCFS.md`, `docs/SHELL.md`, `docs/ARCHITECTURE.md`, `README.md`, `CLAUDE.md`, `man/ftrace.txt`, `man/crash.txt`, `man/procfs.txt`, `man/compare.txt`, `.claude/skills/build`, `test` and `trace`, `docs/ADR.md`, this ADR and its link |

## Tests

Before the version is sent:

1. All files of the kernel are compiled here once, about 15 seconds, because the new option concerns each of them.  The AI
   part is the one of 2.0.58 and is not read again.  It shows that kappara compiles, and tests 2 and 3 use this kernel.
2. One start in the app's machine, about 2 minutes: the example above, then `ftrace function_graph` and `test all`.  It
   shows that nothing breaks while every function is traced.
3. `load fs read` and `load streams pipe` in the app's machine, with 2.0.58 and with the new kernel, about a minute.  It
   shows what the empty instruction costs.  I expect about 1 percent.  If it is more than 2, the owner hears it before
   anything is pushed.

GitHub's usual tests run after the push.  The phone does not wait for them.

The owner checks on the phone, in the terminal:

1. `load -t 3 fs read`, then the three lines of the example: down to `vioblk_strategy` and back.
2. The three lines again: `bread()` has only `getblk()` in it.  The block is in memory.
3. The same with `cat /proc/meminfo`: after `sys_read_impl` comes `stream_read` and not `regfile_read`.
4. `ftrace function vioblk_strategy`, `load -t 1 fs read`, `ftrace dump`: who calls the driver.  Then `ftrace off`.

## Consequences

- Each call of a function in the kernel costs one instruction more, also while ftrace is off.  Programs and the model do not
  pay that.
- The kernel's file gets 17 KB bigger.  The buffer takes 64 KB, today 32.
- While ftrace is on, the kernel is slower, and the times contain that.  With `function_graph` each thread takes about
  1 KB more.
- The file for AWS has the empty instructions too.  ftrace is not tried there.

## Alternatives

- **DTrace, as in Solaris.**  It has a language of its own, and is far more code.
- **Only events, no functions.**  Less work.  But then Flow keeps a recorder of its own.

## When it was built

- 826 functions have the three instructions.  The kernel's file has the same size as before: the 21 KB more fit into a
  gap that it had already.  The names of the programs in the buffer take 9 KB of memory more.
- **Test 1**: everything compiles.  `make TRACE=1` compiles too, but no test of this ADR starts such a kernel, so it is not
  tried.
- **Test 2**: the example prints what stands above, with real times.  While `function_graph` followed every function,
  `test all` passed all 39 tests in 75 seconds, and ftrace wrote down 146 million steps.
- **Test 3**, against 2.0.59, because that version came before this one: `load fs read` 56.2 and 56.2 MB/s, `load streams
  pipe` 29.6 and 29.2, so 0.7 percent less.  Each number is the middle one of 20 runs of a second, with both kernels at the
  same moment on two cores.  A first measurement, four runs of 3 seconds in turn, said 0.7 and 1.6 percent less, and its
  runs differed from each other by more than that.
- `ftrace off` takes away only the `b` at the start of a function.  The two instructions in front stay, because another CPU
  may be on its way through them.
- At most 42 functions of a thread are followed, one inside the other.  Deeper ones are counted, and `/proc/ftrace` says how
  many.  In test 2 there were 59.
- What stands in the text and not in this ADR: how many steps are gone when the buffer was full, in Linux's words; a line
  when the CPU goes on with another program, and the name behind a `}` whose beginning is gone.  The layout of these two is
  kappara's own.
- Five files cannot be shown, because ftrace or `kprintf` needs them.  Their functions count as not there: `no function with
  the name kprintf`.
- The page `man ftrace` has the form of the newer pages, with the commands at the top.
- `include/kappara/core/kallsyms.h` needed no change.
