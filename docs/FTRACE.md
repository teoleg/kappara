# ftrace: which functions of the kernel run

Every kernel has it, as in Linux.  While it is off, each function has one empty instruction more, and that is all.
What is different from Linux stands in [ADR-0065](adr/0065-ftrace-as-in-linux-in-every-kernel.md).

## Commands

| One types | One gets |
|---|---|
| `ftrace function_graph sys_read_impl cat` | each `sys_read_impl` of `cat`, and all that it calls |
| `ftrace function_graph sys_read_impl` | the same for every program |
| `ftrace function_graph trap_dispatch cat` | everything that the kernel does for `cat`: each system call goes through this one |
| `ftrace function_graph` | every function |
| `ftrace function bread` | a line for each call of `bread`, and who called |
| `ftrace function` | a line for every call |
| `ftrace off`, `ftrace on` | stop, and go on.  What was written down stays |
| `ftrace reset` | the buffer is empty again |
| `ftrace`, `ftrace dump` | show what was written down |

The shell writes these words into `/proc/ftrace` and reads it, and every program can do the same.  A new tracer
empties the buffer.  When a name is wrong, nothing changes, and the first line of the file says so until the next
command:

```
kappara:/# ftrace function bred
ftrace: no function with the name bred
```

`function_graph` measures the time, and that takes time itself.  So look at which part of a call is long, and not at
the number.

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

Two lines stand at the top only when they are needed:

- `# entries-in-buffer/entries-written: 2048/5310`: the buffer was full, and the oldest steps are gone.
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

**The buffer.**  One for all CPUs, with room for 2048 steps of 32 bytes.  Each step takes the next place in a way that no
other CPU can disturb (`ldxr`, `stxr`), so there is no lock, and an interrupt may come at any moment.  While the text
is made, nothing is written down.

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
