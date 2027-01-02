# ftrace: which functions of the kernel run, and what happens there

Every kernel has it, as in Linux.  While it is off, each function and each place of an event has one empty instruction
more, and that is all.  What is different from Linux stands in
[ADR-0065](adr/0065-ftrace-as-in-linux-in-every-kernel.md), for the events in
[ADR-0067](adr/0067-ftrace-shows-events.md) and [ADR-0068](adr/0068-an-event-is-an-empty-instruction.md), and for the
buffer in [ADR-0074](adr/0074-snapshot-records-everything.md) and
[ADR-0076](adr/0076-the-most-urgent-one-has-the-core.md).

## Commands

| One types | One gets |
|---|---|
| `ftrace function_graph sys_read_impl cat` | each `sys_read_impl` of `cat`, and all that it calls |
| `ftrace function_graph sys_read_impl` | the same for every program |
| `ftrace function_graph trap_dispatch cat` | everything that the kernel does for `cat`: each system call goes through this one |
| `ftrace function_graph` | every function |
| `ftrace function bread` | a line for each call of `bread`, and who called |
| `ftrace function` | a line for every call |
| `ftrace set_event irq,sched ping` | what happens to `ping`, and the interrupts that do it: "Events" below |
| `ftrace set_event irq,sched` | the same for every thread |
| `ftrace set_event` | no events any more |
| `ftrace off`, `ftrace on` | stop, and go on.  What was written down stays |
| `ftrace reset` | the buffer is empty again |
| `ftrace buffer_size_kb 48000` | there is room for a million lines, and the buffer is empty.  Without it there is room for 2,048 |
| `ftrace trace_options nooverwrite` | when the buffer is full, the first lines stay, and nothing more is written down |
| `ftrace trace_options overwrite` | when it is full, the oldest lines go.  It is so until somebody says something else |
| `ftrace`, `ftrace dump` | show what was written down |

One can have functions and events together: a command for the one leaves the other as it is.  After `ftrace off` it
begins with what it asks for, and nothing else.

The shell writes these words into `/proc/ftrace` and reads it, and every program can do the same.  A command for
functions or for events empties the buffer.  When a name is wrong, nothing changes, and the first line of the file says
so until the next command:

```
kappara:/# ftrace function bred
ftrace: no function with the name bred
```

`function_graph` measures the time, and that takes time itself.  So look at which part of a call is long, and not at
the number.

## Events

| Group | Event | It says |
|---|---|---|
| `irq` | `irq_handler_entry`, `irq_handler_exit` | an interrupt has come, and its handler begins; the handler is done, or gives the CPU to another thread |
| `sched` | `sched_wakeup` | a thread has slept and is ready |
| | `sched_wakeup_new` | a new thread is ready |
| | `sched_switch` | a CPU goes from one thread to another |
| | `sched_change_pri` | a thread that waits for a CPU gets another priority |
| | `sched_state` | where each thread is when this begins |
| `ipi` | `ipi_send_cpu` | a CPU calls another one |
| `syscalls` | `sys_enter`, `sys_exit` | a program calls the kernel, with the first three values; what it gets back.  Both are hexadecimal.  The CPU of `sys_enter` is the one where the program makes the call |
| `block` | `block_rq_issue`, `block_rq_complete` | a disk is asked; it has answered |

`set_event` takes groups and events, with a comma between them and no space.

**With a program behind** one gets what it does itself, what others do to it, and the interrupts that did it.  A CPU keeps
the lines of an interrupt back until its handler wakes the program, or until the CPU goes to the program or leaves it
because of this interrupt.  Without that they are dropped.

## What stands in /proc/ftrace

`function_graph`, here `cat /etc/TIMEZONE` with the file in memory:

```
# tracer: function_graph
# CPU DURATION  FUNCTION CALLS
0)           | sys_read_impl() {
0)    0.2 us |   user_ptr_ok();
0)           |   regfile_read() {
0)           |     bread() {
0)    0.3 us |       getblk();
0)    0.9 us |     }
0)    0.6 us |     copy_to_caller();
```

- A function that calls nobody is one line.  Every other one has a line where it begins and one where it returns.
- The time is the one between the two.  In front of it: `+` more than 10 µs, `!` 100 µs, `#` 1 ms, `*` 10 ms, `@` 100 ms,
  `$` 1 s.
- `0) ------ cat-39 => kmem-2`: from here on this CPU runs another thread.
- `} /* bread */`: the line where it began is not in the buffer any more.
- Interrupts are shown where they came: they begin with `trap_dispatch`.

`function`:

```
# tracer: function
# TASK-PID CPU TIMESTAMP: FUNCTION
cat-39 [000] 84.120934: bread <-regfile_read
```

The number is in seconds since the machine was switched on.

An event has a line of the same kind.  Here IRQ 76, the network, wakes `ping`, and the CPU goes to it:

```
<idle>-0 [000] 84.120934: irq_handler_entry: irq=76 name=virtio_net_irq
<idle>-0 [000] 84.120961: sched_wakeup: comm=ping pid=39 prio=30 used=0
<idle>-0 [000] 84.120963: irq_handler_exit: irq=76 ret=handled
<idle>-0 [000] 84.120966: sched_switch: prev_comm=<idle> prev_pid=0 prev_prio=-1 prev_state=R ==> next_comm=ping next_pid=39 next_prio=30 next_used=0
```

- `irq` is the number in `/proc/intr`, and `name` the function of its handler.
- `<idle>` is a CPU that has nothing to do.  Its number is 0, whichever CPU it is, and its priority -1.
- `prev_state`: `R` the thread could go on, `S` it sleeps, `T` it is stopped, `X` it has ended.  `R+`: it could go on and
  its turn was not over, but a more urgent one has come.  So it goes to the front of its queue, and not to the end.
- `used`: so many of the 50 ms of its turn the thread of a program has used, with the scheduler System V.  With EEVDF there
  is `owed`, `due` and `share` instead: what it is owed, how far away its deadline is, and what each should have got by now,
  all in ms.  These words are kappara's own.
- The first lines are `sched_state`, one for each thread.  `state`: `O` it has the CPU that stands in front, `R` it waits,
  the next one first, `R+` it is just on its way to the front of its queue, `S` it sleeps, `T` it is stopped.  `mode`:
  `user` its program works, `call` the kernel works for its program, `kernel` it is a thread of the kernel.
- `sched_change_pri: comm=load pid=41 oldprio=20 newprio=25`: it waited, and goes to the end of a higher queue.  Solaris has
  that in DTrace, as `change-pri`.
- `block_rq_issue: vioblk0 R 5 + 1`: the disk reads 1 block, number 5.  `W` writes.  `F` writes down all that the disk
  has still in its own memory.  Behind `block_rq_complete` stands `[0]`, or `[-1]` when the disk could not do it.

In `function_graph` an event is a comment, above the function that is called next:

```
0)           |         /* block_rq_issue: vioblk0 R 5 + 1 */
0)           |         vioblk_strategy() {
```

Two lines stand at the top only when they are needed:

- `# entries-in-buffer/entries-written: 2048/5310`: the buffer was full, and the oldest steps are gone.  With
  `nooverwrite` it is the newest that are not there.
- `# overrun: 12 calls lay too deep`: see below.

## How it works

**The places.**  The compiler leaves an empty instruction at the start of each function and two in front of it
(`-fpatchable-function-entry=3,2` in the `Makefile`), and a list of these places, which `uts/virt/linker.ld` puts into
the section `.ftrace`.  A command writes into them while kappara runs (`hook` in `uts/os/core/ftrace.c`):

```
         off        on
         nop        mov x9, x30
         nop        bl  ftrace_caller
bread:   nop        b   bread - 8
         stp ...    stp ...
```

Another CPU may be in such a function at that moment.  So the two in front are written first, while nobody comes there,
and after them the `b`.  `off` takes away only the `b`: somebody may still be on the way through the other two.

With a name, `function` writes only into the functions of this name.  `function_graph` needs all of them, and that one
gets `bl ftrace_begin`, which says: from here on, and until it returns.

**The start of a function.**  `ftrace_caller` in `uts/aarch64/ftrace.S` keeps x0 to x8, in which a function is given what
it works with, and calls `ftrace_enter`.  x9 to x17 belong to nobody at that place.

**Its end.**  `function_graph` lets a function return to `return_to_handler`.  Where it was really called waits in a list
of the thread, `t_ret` in `struct kthread`, with the time and the place on the stack.  The list has room for 42
functions, one inside the other.  A call that lies deeper is counted and not followed.

Some functions never return, for example the way into a program.  Their lines in the list go when the thread comes back
from the program, which is the start of `trap_dispatch`.  Each thread gets its list when `function_graph` begins, and
keeps it until it ends, because a function may be under way when ftrace is switched off.

A backtrace knows the list too (`ftrace_real`), so a panic names the right functions while `function_graph` is on.

**The events.**  Each place where such a thing happens has one line, for example `switch_to_next()` in
`uts/os/proc/sched.c`:

```c
	trace(SCHED_SWITCH, prev, next);
```

While nobody asks, that is one empty instruction (`events_asked()` in `ftrace.h`), and nothing is looked up.  A list has
all these places, each with the address of the call of `ftrace_event` that belongs to it.  `ftrace set_event` writes a
jump to there (`b`) into all of them, and `ftrace off` puts the empty instruction back.  `ftrace_event` keeps only what
was asked for.  The lines are in `sched.c` and `syscall.c` in `uts/os/proc/`, and in `uts/os/io/buf.c`.  Those for system
calls are reached from `trap_dispatch` in `uts/aarch64/trap.c`, before the thread goes to the first CPU.

**The buffer.**  One for all CPUs, functions and events together.  A step is 48 bytes (`struct ftrace_step`).  Each takes
the next place in a way that no other CPU can disturb (`ldxr`, `stxr`), so there is no lock, and an interrupt may come at
any moment.

2048 steps have a place that is always there.  `buffer_size_kb` says how big all of it shall be.  The rest are pages from
the free memory, which ftrace takes when it is switched on.  `off` gives those back into which nothing was written, and
`reset` after it all of them.  1024 pages always stay free; when that is not possible the command says
`no memory for buffer_size_kb`.

A full buffer takes each new step in the place of the oldest one.  With `nooverwrite` it only counts the new ones, so what
stands there begins with the first step and has no gap.

While somebody reads `/proc/ftrace`, nothing is written down, as in Linux (`pause-on-trace`).  The text is made while it is
read, one piece after the other.  Lines `sched_state` say after that where everybody is, when something of that was missed.

The iPhone app takes the steps as they lie in the buffer (`struct ftrace_raw`), for Snapshot on its screen Scheduler.

## What one does not see

- Five files are compiled without the places, because ftrace needs them itself, or `kprintf` does: `ftrace.c`,
  `string.c`, `kallsyms.c` and `printk.c` in `uts/os/core/`, and `uts/aarch64/uart.c`.
- The functions in assembly, `.S`: `context_switch`, `ucopy` and a few more.
- Small `static` functions that the compiler has put into the one that calls them.
- Programs.  ftrace shows the kernel.

## From the first line of kmain

`make TRACE=1` builds a kernel in which `function` is on when it starts.  The buffer keeps the newest 2048 steps, and the
start of kappara has far more.  To see an early part of it, put `ftrace_command("off", 3)` at the place where the buffer
shall stop, build, and type `ftrace dump` at the prompt.

Under UEFI it begins after `mmu_init`, because until then the kernel's text may be protected.
