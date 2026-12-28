---
id: ADR-0030
title: "The shell runs jobs in the background, and Ctrl-Z stops one"
status: accepted
date: 2026-12-28
paths:
  - "uts/os/proc/signal.c"
  - "include/kappara/proc/signal.h"
  - "uts/os/io/ldterm.c"
  - "user/init.c"
---

# ADR-0030: The shell runs jobs in the background, and Ctrl-Z stops one

## Context

- The owner: "good point kappara has no bg capability yet. will have to add it", and on 2026-12-28:
  "u didnt implement bg and fg shell processing ?"
- The shell starts one program and waits for its end.  There is no `&`, and nothing can stop a program
  and let it go on later.
- Two programs that read the same terminal take the keys from each other.  So `&` alone is not enough.
- Ctrl-C reaches only the first thread of a program, and only one side of a pipe at a time (ADR-0020
  left this open).
- The kernel has sessions, process groups and a foreground group for each terminal already.  The shell
  does not use them.
- Job control came with 4BSD in 1980, and System V took it over in Release 4.

## Decision

1. **The shell gets `&`, `jobs`, `fg`, `bg` and `kill %1`.**  `&` works for a program and for a pipe.
   Before each prompt the shell says which jobs have ended or stopped.
2. **Ctrl-Z stops the program in front**, and the prompt is back.  `ldterm` turns the key into a signal,
   as it does with Ctrl-C.
3. **Each job is a process group**, and the shell gives the terminal to the job in front.  Ctrl-C and
   Ctrl-Z reach all programs and threads of that job, and no other.  For this `setpgid` moves a program
   with all its threads; today it moves one thread.
4. **Five new signals**, with BSD's numbers: SIGSTOP 17, SIGTSTP 18, SIGCONT 19, SIGTTIN 21, SIGTTOU 22.
5. **A job in the background that reads the keyboard is stopped** until `fg`, and so is one that changes
   the settings of the terminal.  What it prints appears on the screen, as in Unix.
6. **A thread stops where it sleeps**, as in System V Release 4.  After `fg` a `read` goes on waiting and
   does not end with an error.  A thread that waits for the disk stops only after that.
7. **A new system call, `waitpid` (47)**, says whether a program ended, was killed and by which signal,
   or was stopped.  It can also answer at once, without waiting.  `wait` stays as it is.
8. **`vi` and `more` draw their window again after `fg`.**  The shell keeps the settings of the terminal
   for each job.
9. **When a telnet connection ends**, the job in front and the stopped ones get SIGHUP.  Jobs in the
   background go on, and the next caller of that terminal finds them with `jobs`.

## Consequences

- Programs that exist go on running.  No system call but `setpgid` changes.
- The shell's own commands, such as `cd` and `kc`, cannot run in the background.  The shell says so.
- Each terminal can have 64 jobs.  A pipe has two programs, as today.
- A stopped program keeps its memory.  `ps` and the dashboard show it as STOP.
- It is done when this works in QEMU, over telnet and in the app's emulator:
  - `load cpu &` gives the prompt back at once, and the shell says when it has ended
  - Ctrl-Z and `fg` with `vi`, `more`, `ping`, `load` and `tellme`
  - Ctrl-C ends both sides of a pipe, and a job in the background goes on
  - a new self-test stops and continues a thread that computes, reads, sleeps or waits
  - `make test` passes whole
- *Found when it was built, 2026-12-28:*
  - *`kill` changes as well: a negative number means a whole group, as in Unix.  `fg`, `bg` and
    `kill %1` need it.*
  - *The shell goes into the group of a job itself, starts the programs there and goes back.  It
    moved them after their start at first, and now and then that was too late: `load` had started
    another program already, which stayed behind.*
  - *Ctrl-Z has place 7 in `c_cc`.  System V Release 4 has it at place 10, and kappara has 8 places.*
  - *`load` has a handler for SIGCONT, because the time between Ctrl-Z and `fg` must not count.*
  - *When a telnet connection ends, what was typed last and not read yet is thrown away.  The shell
    started a program for nobody otherwise.*

## Alternatives

- **Only `&` and `jobs`**, as in the shell of the Seventh Edition.  A change in the shell alone.  But there
  is no Ctrl-Z, and a program in the background takes keys away from the shell.
- **Several shells on one terminal**, System V's own answer before Release 4 (`shl`).  kappara has this
  in another form: Ctrl-X switches between terminals.
- **End the system call and start it again after `fg`**, as BSD does with a `read` that a signal
  interrupts.  Every call would need to know how to begin again.
- **System V's numbers for the signals**, 23 to 27.  kappara's SIGWINCH is 28 already, which is BSD's
  number.  With both families the numbers would be a mixture.
