---
name: trace
description: Capture an ftrace recording from a kappara boot or a specific scenario. Use when the user asks to "trace", "ftrace", "capture a trace", "what functions ran during X?", or wants to debug a specific code path. Drives the in-kernel ftrace via `/proc/ftrace` and the `ftrace` shell verb.
---

# Capture an ftrace recording

Every kernel has ftrace.  `docs/FTRACE.md` has all commands, what the lines mean, how it works and what it does not see.
Read it first.

## Procedure

1. **Choose where to begin.**  The function where the scenario enters the kernel, and the program:
   - one system call: `sys_read_impl cat`
   - everything that the kernel does for a program: `trap_dispatch cat`
   - who calls a function: the tracer `function` with its name
2. **Compose the input script:**
   ```sh
   sleep 3
   echo "ftrace function_graph <function> <program>"
   sleep 1
   echo "<scenario>"
   sleep 1
   echo "ftrace off"
   sleep 1
   echo "ftrace dump"
   sleep 2
   ```
   For the start of the kernel: `docs/FTRACE.md`, "From the first line of kmain".
3. **Run it via the `test` skill rig** and take what stands between `ftrace dump` and the next prompt.
4. **Report** the calls in their order, where the time goes, and what is not as expected.  If the line
   `entries-in-buffer/entries-written` is there, say that the beginning is missing.
