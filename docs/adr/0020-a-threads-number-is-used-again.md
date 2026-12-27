---
id: ADR-0020
title: "A thread's number is used again, and a thread is found whatever its number"
status: accepted
date: 2026-12-27
paths:
  - "uts/os/proc/sched.c"
  - "uts/os/proc/signal.c"
  - "include/kappara/proc/sched.h"
---

# ADR-0020: A thread's number is used again, and a thread is found whatever its number

## Context

- Every thread has a number. Programs use it to wait for a thread and to send it a signal, and `ps`
  shows it.
- The numbers count up from 1 and are never used again. The kernel finds a thread in a table with
  one place for each number, and the table ends at 256 (`KSCHED_MAX_TID`, `uts/os/proc/sched.c`). A
  thread with a higher number runs, but nothing finds it.
- 21 numbers are taken when kappara starts on 4 cores. So after about 235 commands:
  - the shell does not wait for a program: the prompt is back at once, and the two take the keys
    from each other
  - Ctrl-C does not reach the program, `kill` finds nobody, `ps` does not show it
- Nothing said so, because `wait` answers "ended with 0" at once for a number it does not find.
- **Measured** (QEMU, 4 cores): after 20 times `uptime` the shell waited for `ping`. After 250 times
  it did not, and `ps` did not show `ping`. `load all` starts more programs than that in its first
  seconds; the same in the app's emulator.
- **Trial on a copy outside the repository**: with a table for 32768 numbers `load all` passed four
  times in one start, `load proc -t 10` and `load mix` too. The last number was 4283.
- Read in the code, not seen to fail: the number a thread ended with is kept in a table of 64
  places, at "number modulo 64". The next thread that ends with the same remainder writes over it,
  and `wait` then answers 0.
- `docs/ARCHITECTURE.md` names the table in one sentence, as a limit of programs at one time. It is
  a limit of programs since the start.
- Where the answer comes from:
  - Research Unix counts process numbers up, begins again at the bottom, and skips a number that is
    in use (`newproc`, Sixth Edition). Since the Seventh Edition the top is 30000, and the number of
    a living process group is skipped too. System V Release 4 kept 30000.
  - In Unix a process that has ended keeps its number until its parent has asked for its end with
    `wait`.

## Decision

1. **Numbers go from 1 to 29999 and then begin again at 1.**
2. **A number is skipped while it is in use**: by a living thread, as the number of a group or
   session that a living thread is in, or by an end that nobody has asked for yet.
3. **The table holds the living threads, at most 256 at one time.** It has no relation any more to
   how high the numbers are. A thread's place is the remainder of its number by 256, so finding it
   stays one step. A number whose place is taken is skipped as well.
4. **When 256 threads are alive, a start is refused**: `fork`, `execve` and `sys_spawn` answer -1,
   and nothing half made stays behind.
5. **The end of a thread is kept until somebody asks for it.** The table has 256 ends. `wait` takes
   the end out. When the table is full, the oldest end goes.
6. **`wait` answers -1 for a number that kappara does not know.** Today it answers 0.
7. **`kill` answers -1 for such a number, and the kernel prints nothing.** Today it prints a line
   each time.
8. `load` loses its message "kappara cannot find a program", and `smoke-load` runs `load all`.

Done means, measured:

- After 300 times `uptime` the shell waits for `ping`, Ctrl-C ends it, and `ps` shows it.
- `load all` passes four times in one start, in QEMU and in the app's emulator.
- A test starts 31000 threads one after the other. The numbers begin again, and every `wait` gives
  the number its thread ended with.
- A program ends with 7. Its starter starts 1000 others, waits for each, and asks only then: the
  answer is 7. (Today it would be 0.)
- With 256 threads alive the next start answers -1. After one of them ended, a start works again.
- `make test` passes whole, with a new self-test.

*Measured when it was built, in QEMU with 4 CPUs.  After 300 times `uptime` the shell waited for
`ping`, which had the number 341; `ps` on a second terminal showed it, and Ctrl-C ended it.
`load all` passed four times in one start, there and in the app's emulator.  `load proc -j 1 -n
7800` started 31200 programs one after the other, 268 a second, and every `wait` gave what its
program ended with; the next `ps` had the number 4307, so the numbers had begun again.  The new
self-test, `test tid`: a program ends with 7, 1000 others come and go, and `wait` then says 7.  With
256 threads at one time `fork` answers -1, three times, and the free memory stays the same; after
one thread ended, `fork` works.  The 235 threads that the test had started left 235 ends, all kept
at the same time, and each `wait` gave the right one.  `make test` passes whole, with 24
self-tests.*

## Consequences

- kappara can stay on. On the phone the fault after about 235 commands is gone.
- 256 threads at one time is one constant. Memory ends long before: a program takes 2 MB for its
  stack alone.
- A number comes again after 30000 starts. A program that keeps a number that long can meet another
  thread under it. Unix has the same.
- A second `wait` for the same thread answers -1, as in Unix.
- After the numbers began again, `ps` no longer lists them in rising order.
  *Found when it was built:* `ps` lists by rising number in every case, because the kernel sorts
  the list.  What ends when the numbers begin again is that a higher number means a later start.
- *Found when it was built:* the numbers come round sooner than after 30000 starts.  About 20
  threads are always there (the shells, the helpers of the kernel), and their places are skipped
  in every 256 numbers: 1000 programs took the numbers 25 to 1108.
- *Found when it was built:* a start is also refused when a place is free and each of its 117
  numbers has an end that nobody asked for.  That takes 255 threads at one time and a program that
  starts others without ever asking for their end.
- *Found when it was built:* a thread that could not be started gives back its place for a stack
  as well, so a refused `sys_spawn` does not cost a program one of its 31 threads.
- Different from Unix, and it stays: every thread may ask for the end of every thread, not only the
  one that started it.
- Not in this decision:
  - Ctrl-C reaches only the first thread of a program, and the prompt comes back before the
    program's last lines. Both belong to the shell's job control, with background jobs (`cmd &`).
  - `wait` cannot tell "killed by a signal" from "interrupted" from "not known". All three are -1.

## Alternatives

- **A bigger table**, 65536 places. One line. The fault comes later: with `load proc` after 5
  minutes.
- **Use the lowest free number again at once**, as with open files. The table stays. A number from a
  moment ago would name another thread, and `wait` or `kill` would hit the wrong one. Unix never did
  that with processes.
- **A hash table with chains** (System V Release 4, `prfind`). No limit of living threads but
  memory. More code, and 256 is not what stops kappara first.
- **The Unix rule in full**: only the starter may ask, and the end stays until it did. Exact. It
  needs "who started whom", and somebody who asks for threads whose starter is gone, as `init` does
  in Unix. It belongs with background jobs.
- **Leave it and write it down.** No work. kappara has to be started again after about 235 commands.
