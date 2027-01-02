# ksh — kappara shell reference

`help` opens with one line that says what kappara is, shows how to
ask `tellme` and how to read a manual page, and then lists the
commands to begin with in four groups: files, programs, network,
the rest.  Among them are `status`, `load all`, `mknod` and
`strsetup -c`.  `man` alone lists every page.  `help` is written as
several `cwrite` calls because a single write of the full text would
exceed allocb's 2 KB cap and silently print nothing.

The `/proc`-reading commands (`cat`, `ps`, `netstat`, `ifconfig`,
`mount`) accept a leading `-` that strips each entry's educational
`# ` preamble -- `cat - /proc/tcp`, `ps -` -- for bare data.

`ksh` is the userspace shell, running at EL0.  The kernel spawns one
instance per `/dev/ttyN` (eight), so there's a separate shell
PID waiting on each virtual console: `user-init-0` on tty0,
`user-init-1` on tty1, etc.  Each shell opens its own `/dev/ttyN` as
fds 0/1/2.  `uart_rx_main` routes UART bytes only to the active tty,
so the background shells sleep in `sys_read` until you
`Ctrl-X N` (0 to 3) to switch the active console.  Those on tty4 to tty7 are for other
computers, over telnet or `nc`.

Each shell prints a prompt with its current working directory:
`kappara:/#`.  The opening banner names the version and the tty, e.g.
`kappara 0.392 shell on tty0 -- type 'help' for commands`.

The shell and its programs fit what they show to the window, when its size is known
(`stty`): a command that is longer than a row goes on in the next one, and Backspace
goes back over the edge; `help`, `ps`, `netstat` and the files of `/proc` shorten or
fold their tables; `man`, `more` and `tellme` break lines between words; `vi` and
`kc` fill the window and draw again when it changes.  Without a known size `vi`
and `kc` take 80 columns and 24 rows, `more` shows 20 lines at a time, and
tables are written as the kernel made them.

**Up and Down** bring back the last 8 commands.  In the line, Left and Right, Home and End
(or Ctrl-A and Ctrl-E) move the cursor, Backspace and Delete take away a letter, and Ctrl-U
everything before the cursor.  A plain `nc` sends the line only with Enter, and none of this
is seen before that; the shell says what to do then ([`APP.md`](APP.md), "Other computers
come in").

All shells run in one address space, but each has its own directory, history, `open` file
and jobs (`struct shell` in `user/init.c`, found by the stack).  The buffers of `kc` are
shared, so use it in one shell at a time.

## File system

| Command                    | What it does                                                |
|----------------------------|-------------------------------------------------------------|
| `ls [path]`                | List directory entries.  Standalone `/usr/bin/ls`.           |
| `ll [path]`                | "ls -l": each row is `type size name`.  Standalone `/usr/bin/ll`. |
| `cd [path]`                | Change directory.  `.`, `..`, mixed `..` are all canonicalized.  No arg = `/`.  `sys_chdir` checks the target -- non-existent paths and regular files are rejected without mutating cwd.  Builtin (cwd lives in the shell process). |
| `pwd`                      | Print working directory.  Builtin.                          |
| `cat <path> [...]`         | Dump file bytes to stdout.  Standalone `/usr/bin/cat`.       |
| `cp <src> <dst>`           | Copy a regular file.  A file that is there is replaced; one is never copied onto itself.  Standalone `/usr/bin/cp`. |
| `mv <src> <dst>`           | Another name for a file or a directory, also in another directory (`rename`).  To another disk a file is copied, and the old one goes only when all of it is there; until then a file that has the new name stays as it is.  Standalone `/usr/bin/mv`. |
| `echo <path> <text>`       | Overwrite an existing file with `<text>`; make it with `touch` first.        |
| `vc <n> <text>`            | Write `<text>` to `/dev/tty<n>` (one-digit minor) without doing the cwd-relative open the `echo` command does.  Lets you put bytes into an inactive virtual console's cell buffer; switch to that tty via `Ctrl-X <n>` to see them.  See ARCHITECTURE.md "Virtual consoles" for the bigger picture. |
| `append <path> <text>`     | Append `<text>` + newline to an existing file.                        |
| `touch <path>`             | Create an empty file in `/home`.                           |
| `mkdir <path>`             | Create a directory in `/home`.                             |
| `rm <path> [...]`          | Remove regular files (kfs blocks reclaimed via the bitmap), and device files in `/dev`.  Standalone `/usr/bin/rm`. |
| `rmdir <path>`             | Remove an empty directory.                                  |
| `ked <path>`               | Tiny ed-like line editor.  See [KED.md](KED.md).             |
| `vi <path>`                | Modal full-screen editor (vi-lite).  See [VI.md](VI.md).     |
| `kc`                       | Two-panel file manager, Norton-Commander-style.  Blue background, F-keys along the bottom.  See the `kc` section below. |

## Processes

| Command                    | What it does                                                |
|----------------------------|-------------------------------------------------------------|
| `help`                     | List the commands.                                          |
| `pid`                      | Print the current thread id.                                |
| `spawn [arg]`              | Spawn a long-running worker thread in init space (returns its tid).  The eight shells have 24 such workers at one time; the place of one that has ended is used again (ADR-0021). |
| `kill <tid> [sig]`, `kill %<job> [sig]` | Send a signal to a thread, or to all programs of a job.  Default is `SIGTERM=15`.  The numbers are in `include/kappara/proc/signal.h`. |
| `<command> &`, `jobs`, `fg [%n]`, `bg [%n]` | Programs in the background and stopped ones: "Jobs" below. |
| `exec <path> [args...]`    | Load an ELF64 executable into the exec address space (VA 0x20000000), spawn an exec thread, and wait for it.  The exec'd program inherits the shell's fd table so stdout (fd 1) goes to the same tty.  Trailing words are passed through as `argv` to the child's `main(argc, argv)`; `argv[0]` is the name as it was typed.  How to write such a program: [`DEVELOP.md`](DEVELOP.md). |
| `exit`, or Ctrl-D in an empty line | End the telnet connection of this terminal; its shell waits for the next one.  When jobs are stopped, it says so, and only the next `exit` ends them and the connection.  The terminals of the screen have no connection. |
| `halt`                     | Switch the machine off.  Everything in `/home` is already on the disk, if there is one. |
| `stty [rows N] [columns N]` | Print how many rows and columns the window of this terminal has, or set them.  The iPhone app tells kappara by itself.  Over telnet and `nc` kappara asks the terminal at the other end, once, at the first key.  On a serial line nobody knows the size until you set it. |
| `ftrace [command]`         | Which functions of the kernel run, what each calls, and how long it took.  Also what happens there: interrupts, threads that are woken, system calls, disks.  The commands are in [FTRACE.md](FTRACE.md). |
| *(unknown)*                | If a command is not a builtin, the shell runs `/bin/<name>` if `/bin` lists it and `/usr/bin/<name>` otherwise, with the original `argv` (so the program's `argv[0]` is the bare command name, not the full path).  Type any `/usr/bin/` binary name without the `exec` prefix. |

## /usr/bin — standalone ELF programs

These programs are ELF blobs embedded in the kernel image (in
`uts/aarch64/usrblobs.S`) that get copied at boot into a kfs ramdisk
mounted at `/usr/bin`.  Typing their name without `exec` works because
the shell's PATH fallback automatically tries `/usr/bin/<name>` for any
unrecognised command.  Source lives in `cmd/`.

| Program                 | What it does                                            |
|-------------------------|---------------------------------------------------------|
| `ps`                    | Read and display `/proc/ps` (thread list with TID/state/name). |
| `ping [host] [count]`   | Send ICMP echo requests via `/dev/icmp`, and say how long each answer took.  `host` is an IPv4 address or a name.  Default target `127.0.0.1`, count 4. |
| `ping -s [host]`        | One every second until Ctrl-C, then how many came back, and the shortest, the average and the longest time (ADR-0070). |
| `host <name>`           | Look up a name's IPv4 addresses, using the DNS server the DHCP lease named. |
| `ifconfig`              | Show interfaces; `ifconfig eth0 <ip> [netmask <m>] [gw <g>]` plumbs one (SIOCSIF* over /dev/udp). |
| `dhcpagent`             | Userland DHCP client over /dev/eth0 raw datalink; spawned by init at boot, plumbs the lease, starts `ntpd`, exits. |
| `netstat`               | Dump `/proc/netif` + `/proc/slip` + `/proc/tcp`.        |
| `test <name>`           | Run one selftest (see subcommand list below).  `test all` runs every test, `test` with no args prints the list. |
| `load [options] <test> ...` | Test one part of the system under load.  `load` alone lists the tests, for example `mem write`, `net send` and `streams pipe`; `all` runs each of them for 2 seconds, `mix` those after it at the same time.  A test says what it is going to do before it starts, and at the end `ok` and how fast, or `WRONG` and why; `load` ends with 0 or 1.  Ctrl-C stops it.  In `/bin`.  `man load` has the options and examples. |
| `tcpconnect <host> <port>`| Userland TCP dial-out via SVR4 STREAMS / TPI.  See [FTPD.md](FTPD.md) step 1 for the motivation. |
| `ftpd`                  | In-EL0 FTP server, spawned at boot by user-init-0.  Anonymous, passive-only, uploads land under `/home`. See [FTPD.md](FTPD.md). |
| `modeld [port]`         | Let other machines use the big language model over HTTP, port 8080 by default; Ctrl-C ends it, and `modeld &` leaves the prompt free.  In `/bin`.  Without the big model it only says so and ends.  For benchmarks, see [BENCHMARK.md](BENCHMARK.md). |
| `ls [path]`             | List a directory.                                       |
| `ll [path]`             | "ls -l": each row is `type size name`.                  |
| `cat <path> [...]`      | Concatenate files to stdout.                            |
| `cp <src> <dst>`        | Copy a regular file.                                    |
| `mv <src> <dst>`        | Move or rename.                                         |
| `rm <path> [...]`       | Unlink regular files, and device files in `/dev`: only the name goes, and a program that has the device open keeps it. |
| `head [-n N] <file>`    | Print the first N lines (default 10) of each file.      |
| `tail [-n N] <file>`    | Print the last N lines (default 10) of each file.       |
| `wc <file> [...]`       | Print line / word / byte counts for each file plus a totals row. |
| `grep <pattern> <file> [...]` | Print lines containing the fixed-string pattern.  Case-sensitive; no regex. |
| `echo <args...>`        | Print args separated by space, then a newline.  Reachable via `/usr/bin/echo` -- the bare `echo` resolves to the shell builtin (which writes to a file, different semantics). |
| `uptime`                | Print the time of day, the time since boot and the load average of `/proc/cpuload`: ` 2:10am  up 42s, load average: 0.00, 0.00, 0.00`; the time since boot is also `up 5m 03s` or `up 1h 23m 45s`. |
| `date [-u] [+format]`   | Print the date and the time, in the time zone of `/etc/TIMEZONE`; `-u` in UTC.  `date mmddHHMM[[cc]yy][.SS]` sets the clock, `date -a seconds` corrects it slowly.  As in System V (`man date`). |
| `ntpd`                  | Keep the clock right with a time server of `/etc/ntp.conf`, in the background.  `dhcpagent` starts it.  See [ARCHITECTURE.md](ARCHITECTURE.md#the-time-of-day). |
| `ntpdate [-q] <server>` | Ask a time server once and correct the clock; `-q` only shows how far off it is. |
| `more <file> [...]`     | Show files a screen at a time.  With `nc` press Enter after the key.                          |
| `mount`                 | Show what is mounted (`/proc/mounts`).                  |
| `mkfs <device>`         | Erase a disk, after asking, so that the next start formats it for `/home`.  Refuses a disk that is in use. |
| `mknod <name> c\|b <major> <minor>` | Make a device file in `/dev`: `c` for a character device or `b` for a disk, then the driver's number and the device's (`ll /dev` shows both).  The file is made whatever the numbers are; a wrong number shows at the open, which fails.  As in Research Unix.  In `/bin`. |
| `strsetup -c \| -i \| -d` | `-c` shows the drivers, modules and disk drivers that the kernel has, with their numbers.  `-i` makes the device files of `/etc/strsetup.conf` that are missing in `/dev`.  `-d` removes the device files in `/dev` whose driver is not there.  After Digital UNIX.  In `/bin`. |
| `dispadmin -d [TS \| EEVDF]` | Show the scheduler that all programs use, or change it at once and keep it (ADR-0034, ADR-0036): `TS`, time sharing as in System V, or `EEVDF`, the same time for each thread (`man scheduler`).  `dispadmin -u` takes the one that `/etc/scheduler.conf` names, as kappara does at every start.  After Solaris.  In `/bin`. |
| `nm <elf>`              | Dump dynamic symbols of an ELF, one per line: `value type name`.  T=text, D=data, U=undefined.  Covers `.dynsym` (stripped libraries hide `.symtab`).  Reads the first 256 KB of the file, and says so when the symbols lie beyond. |
| `ldd <elf>`             | List `DT_NEEDED` entries of an ELF -- typically just `libc.so`. |
| `objdump [-h\|-p\|-x] <elf>` | Dump ELF header, program headers, and/or section headers (subset of GNU objdump). |

### `man`, `status`, `tellme` and `teach`: the manual and questions

`man` lists the commands and, apart from them, the pages about other subjects; `man vi`
shows one.  A page about a subject says under its title that there is no command of that name.
`status` prints the state of the system now: how long it has run, the network, the memory, the
busy cores, the disks, the programs in the background and the connections.  It is the page
`man status`.  `tellme [-v | -n | -m] [question]` lets the language model answer a question, from
the pieces of the manual, the documents and the source code that it finds for it
(`tellme how much memory is free`).  Without a question it keeps asking, until an empty line.
`teach question = answer` adds a text of your own, `teach -l` lists them.  All four are
`cmd/tellme.c`, in `/bin`.  How an answer comes to be, and what the options show, is in
[`TELLME.md`](TELLME.md).

A command line can have 32 words, as many as `execve` takes.

---

`/usr/bin` is a ramdisk of 512 KB, and a name there can have 27 letters.  New selftests go into `cmd/test.c` as another entry in its
registry, not a new ELF -- the registry shares one slab.

`test` subcommands (the registry lives in `cmd/test.c`):

| Subcommand     | What it does                                                |
|----------------|-------------------------------------------------------------|
| `fork`         | parent forks; child mutates a global, exits with status 42; parent waits and verifies the mutation didn't leak across the address-space boundary. |
| `wait`         | spawn a short-lived worker thread via `sys_spawn`, `sys_wait` for it. |
| `sig`          | install a SIGTERM handler, signal self, verify delivery (smoke test for `sigaction`/`sendsig`/`sigreturn`). |
| `sigpriv`      | a handler forges its signal frame to ask for EL1 with interrupts off; the program must carry on as an ordinary EL0 program (and the kernel must not panic). |
| `mask`         | `sigprocmask` + `sigsuspend` round-trip: block SIGTERM, queue it, atomically unblock-and-wait. |
| `segv`         | spawn a worker that installs a SIGSEGV handler then deref NULL -- proves one-shot handler delivery. |
| `pipe`         | create a pipe, write a message, read it back in the same thread. |
| `pipework`     | spawn writer + reader threads connected by a pipe; demonstrates blocking-read EOF detection. |
| `pipefull`     | a full pipe (ADR-0037).  With `O_NONBLOCK`: it takes 16 KB, says `EAGAIN` and goes on when 8 KB are read.  Without: a write of 256 KB waits until all of it is read, a signal ends the wait, and a reader that goes ends it with what was sent before; the next write says `EPIPE`, and `SIGPIPE` ends a program that has not said anything else.  Two threads that write at one time never mix their pieces.  `/dev/loop` and a TCP connection know `O_NONBLOCK` too.  A program that is started does not get a file with `FD_CLOEXEC`.  4000 times `pipe` without a free descriptor says `EMFILE` and keeps no memory. |
| `clock`        | the time of day (ADR-0041): it is set to the year 2000 and back, while the time since the start goes on; `adjtime` makes it 0.0002 s later and earlier at 0.05 %, and it never goes back; wrong times are refused; the calendar knows 29 February 2000, and `mktime` undoes `localtime`. |
| `poll`         | waiting for several files (ADR-0044).  One thread waits in `poll`, and another one does something meanwhile that has to wake it: it writes into a pipe, reads from a full one or closes it; it sends to a TCP connection, reads from a full one, ends it, closes it or resets it; it sends a signal.  Then two files at once, one that is not open, 17 files, a stream that is linked under another one, and three threads that wait for one pipe, one of them stopped meanwhile.  100 ms last at least 100, and at most two interrupts of the clock longer.  `select` with its three sets, with a file that is not open, and when the time is over. |
| `malloc`       | exercise libc `malloc`/`free`/`calloc`/`realloc` end-to-end. |
| `udp`          | TPI smoke test for `/dev/udp`: bind, send, recv, verify payload round-trip. |
| `pktfilt`      | composability proof: open `/dev/udp`, `I_PUSH` the pktfilter module at runtime, configure it to drop one dst port, verify the drop counter, `I_POP` it, verify traffic flows again. |
| `tcp`          | TPI smoke test for `/dev/tcp`: 3-fd flow (listener / client / responder), 3-way handshake, bidirectional data, graceful close. |
| `tcpmulti`     | multi-accept proof: two clients connect to one listener, listener stays in LISTEN, both accepted onto separate responder fds, cross-traffic verified. |
| `tcpbig`       | RFC 5681 slow-start proof: ship 2000 bytes from C to R (well over IW=2*MSS), drain on the receiver until everything arrives intact.  Exercises MSS segmentation + cwnd growth across multiple RTTs.  Then flow control (ADR-0044): 1 MB for a reader that begins late, with TCP alone, with `upper` and with `delay` on top of it; the writer waits, and each byte arrives.  A writer that waits goes on when the reader closes, when its connection is ended, and at a signal. |
| `dl`           | DYNAMIC.md stage 7 smoke: dlopen `/lib/libdltest.so`, resolve `dltest_answer` + `dltest_get_label`, check `answer == 42` and the RELATIVE-relocated string pointer reads "dltest". |
| `mmap`         | map a file and anonymous memory, check the contents, unmap. |
| `badptr`       | gives every system call that takes an address bad ones: the kernel, a device, the shells, a hole, the last byte of a page (ADR-0008).  Each call has to fail, the three for the time and `poll` with `EFAULT`, and what was in a pipe or a file has to stay.  Also a signal without a stack to put it on, and a program that reads the shells' memory. |
| `fp`           | per-thread FP/SIMD state (ADR-0002): two processes hold different values in all 32 registers across yields and timer preemption; also fork inheritance, zeroed registers in a new thread, a signal handler that uses FP, and `longjmp`. |
| `sve`          | the same for SVE state (ADR-0004): all z and p registers and FFR across switches, fork, first use in a new thread, and signal handlers.  Passes at once on a CPU without SVE. |
| `cpus`         | several CPUs: threads that calculate while they move, a page freed while another CPU reads it, and how much faster all CPUs are than one.  Also that `/proc/cpuload` counts the switches and system calls of those threads, and the kernel's time: much of it while a program reads a file of `/proc` again and again, hardly any while programs compute. |
| `sigcpu`       | signals for programs that make no system call (ADR-0009): four computing threads end, and one with a handler still computes the right result after 20 signals. |
| `model`        | The module `model` on a pipe, where the test plays the machine: one request is below at a time, what is no request gets an answer that says so, and 200 closes with requests under way leave the kernel's memory as it was (ADR-0019).  `/dev/weights`: two processes map it and read the same, a write ends the program, and the memory comes back.  Where the machine computes the model, as in the iPhone app, `/dev/model`: the two pieces in `/proc/streams`, wrong requests, the driver alone after `I_POP`, two open files that each keep a text of their own (ADR-0015), 40 closes that the machine must hear of, and 40 files that ask at one time. |
| `mknod`        | device files (ADR-0018): `mknod` makes them, a file with a wrong number is refused when it is opened, `rm` removes one, and `strsetup -i` brings back a file of the kernel's own. |
| `rename`       | another name for a file (ADR-0035): a new one, one that another file has, the same one again, one in another directory, and a new one for a directory.  Who has a replaced file open can still read it.  Six wrong ones are refused and change nothing: a directory into itself, a file over a directory and the other way round, a file that is not there, a name of 28 letters, another disk. |
| `tid`          | the numbers of threads (ADR-0020): 1000 programs one after the other each end with the right value, an end is kept until `wait` asks for it and is given once, 256 threads are there at one time, the next start is refused and leaves nothing behind, and a start works again after one thread has ended. |
| `push`         | a module goes on a stream and off (ADR-0023): a byte is through a module with a service routine and back in less than 1 ms (ADR-0044); a stream with such a module is closed, and the module popped, 200 times each, and a queue behind it must still get its turn; the same 100 times each while messages wait in the module, because the pipe behind it is full; a writer that waits for room goes on when the full module is popped, and when another one is pushed; `ldterm` goes on and off 1000 times and the kernel has as much memory in use as before; a module that says no at its open is not on the stream; a write into a pipe that nobody reads answers `EPIPE` (the test says that it does not want `SIGPIPE`); a module on one end of a pipe goes with its end. |
| `munmap`       | the addresses of `mmap` come back (ADR-0021): 256 KB are taken, written and given back 10000 times, 2.5 GB in sum, and as much memory is free as before; of three blocks the middle one is given back and the next block gets its addresses, in a child of `fork` too; a part of a block is given back and taken again; `munmap` refuses an address in the middle of a page; an `mmap` for more memory than there is answers -1 and keeps nothing. |
| `threads`      | the places for the stacks of threads come back (ADR-0021): 1000 threads start and end one after the other; 31 run at one time, each on a place of its own, and a 32nd is refused; after one has ended, the next thread has its place; a child of `fork` has all 31 places, and the child of a thread 30.  The console lines "sys_spawn: every place for a stack is taken" belong to it. |
| `tcpfind`      | TCP finds a connection by its four numbers (ADR-0022): a second bind to port 7777 is refused, and the port is free again after its owner is closed; a port where nobody waits refuses a caller; a listener accepts a connection and is closed, and 1 MB then goes each way through the connection, right to the byte; a second listener at the same port takes a second connection beside the first; 40 streams in 5 programs are connected at one time, and each carries its data; 16500 streams ask for a port one after the other, and none gets the port of a living connection. |
| `turn`         | a program that computes still gets its turn at the kernel (ADR-0025): 8 threads pass 4 bytes round through two pipes without a pause for 8 seconds, which keeps the first CPU busy with threads of priority 30; a ninth computes for some milliseconds, asks the kernel for the time, computes again, and so on; none of its questions may wait longer than 3 seconds. |
| `jobs`         | a program that is stopped goes on where it was (ADR-0030): one that computes, reads, sleeps, waits for a program or waits for a signal, each with a second thread, is stopped with each of the four signals; what it waits for comes while it is stopped, or after it.  Also that `waitpid` tells every stop, start and end, and says no to what is wrong. |
| `dispq`        | what the scheduler writes down fits together (ADR-0032): while six threads compute, `/proc/dispq` is looked at twice and its steps are played.  Each has to fit what was before it: a thread takes a CPU only when it waited, the first CPU takes the one that waited longest in the highest queue (not in the class EEVDF), no thread runs on two CPUs, and only on the first is one in the kernel.  An interrupt (ADR-0047) stops the thread that this CPU had, and what it says comes true: so many threads get ready, and the CPU goes to another one.  `/proc/cpuload` has counted all of them, and the clock came to each CPU that computed. |
| `queues`       | busy programs go down through the run queues and up again (ADR-0033): two more threads than there are CPUs compute, and in the record of a second each of the queues 25, 20, 15, 10, 5 and 0 has had one of them, and then a high one again.  A machine that does not keep up gets up to 10 seconds.  A thread that starts meanwhile has to wait in queue 30 first, and no program in a queue of the kernel.  The programs are in the class `TS` for that long. |
| `eevdf`        | the two schedulers, and the change between them (ADR-0034): twice as many threads as CPUs compute, and one more computes 40 ms and naps, again and again.  In the class `TS` this one gets more time than the others.  Then the class changes while they run, 51 times, and with several CPUs 50,000 times more as fast as it goes (500,000 when the test runs alone, about 10 seconds).  In the class `EEVDF` the busy ones have to get the same time within 10%, and the one that naps no more than they do.  Where fewer than half of the clock interrupts come, the test says so and does not judge whether the one that naps gets more and the busy ones the same (ADR-0069).  At the end what all are owed together is 0.  Then one computes alone, and in ten looks at `/proc/runq` its deadline has to move (ADR-0040). |
| `slabs`        | the kernel's memory comes back (ADR-0024): 200 pipes, 200 streams with a module on them and 200 TCP connections to itself that carry data are opened and closed, messages of every size go through a pipe, and 20 pings go to two streams at one time.  After each part `/proc/slabinfo` has to show as many stream heads, pairs of queues, messages and TCP connections in use as before.  While 100 messages wait in a pipe, it has to show 100 more (ADR-0039). |
| `tcpidle`      | a connection of kappara to itself can rest (ADR-0026): 4 KB go through it, it rests 3 seconds, and 4 KB more go.  After the rest `/proc/tcp` has to show the end that sent as ESTABLISHED with `ssthresh=65535` and `rto=1000 ms`, as at the start.  Before, TCP's timer ran on with nothing on the way: 2920 and 2000 after a second, and the connection closed after a minute. |

To see what the kernel does with a crashing program, run `test segv`.  `test spin` only computes and never
ends by itself, to try Ctrl-C or `kill`.

Exec-space programs can call `sys_spawn` to create sub-threads.  Their
stacks are 64 KB apart in the program's own 2 MB stack area, below
`EXEC_STACK_TOP`.  A program has 31 such places beside its first thread's,
and a place is free again when its thread has ended (ADR-0021).

`/usr/bin` programs are linked against the freestanding `lib/libc` (see
`docs/ARCHITECTURE.md`).  `crt0.S` parses the exec stack and calls
`int main(int argc, char **argv, char **envp)`; `argv[0]` is the name as it was typed.
The libc provides
`printf`/`puts`, `FILE*` (`fopen`/`fread`/`fwrite`/`fprintf`,
`stdin`/`stdout`/`stderr` on fds 0/1/2), and `malloc`/`free` against
a free-list allocator backed by `SYS_brk`.

## Streams / device I/O

These all act on a single "current" fd kept in the shell, set by `open`.

| Command                    | What it does                                                |
|----------------------------|-------------------------------------------------------------|
| `open <path>`              | `sys_open(path, 0)`; remembers the fd for the next commands.|
| `close`                    | Close the remembered fd.                                    |
| `read [n]`                 | Read up to `n` bytes from the fd (default 128, at most 256).              |
| `write <text...>`          | Write text to the fd (no trailing newline).                 |
| `push <module>`            | `ioctl(I_PUSH, "module")` — push a module on the stream.    |
| `pop`                      | `ioctl(I_POP)`.                                             |

## Examples

A small session that exercises most of it:

```
kappara:/# ls
home
usr
lib
etc
bin
proc
dev
kappara:/# ll /bin
reg    59824 man
reg    59824 teach
reg    59824 tellme
reg     4688 hello
kappara:/# test malloc
malloc: PASS
kappara:/# open /dev/loop
fd=3
kappara:/# push upper
push: 0
kappara:/# write hello
5 bytes
kappara:/# read
HELLO
kappara:/# close
kappara:/# ping 10.0.2.2 1
PING 10.0.2.2
PONG from 10.0.2.2: seq=1 rtt=0.15ms
1 transmitted, 1 received
```

Device files (`man mknod`, `man strsetup`): a second name for `/dev/tcp`, a file of the
kernel removed and made again, and a file whose driver is not there.

```
kappara:/# mknod /dev/t c 30 19
kappara:/# rm /dev/udp
kappara:/# strsetup -i
made /dev/udp (c 30, 18)
kappara:/# mknod /dev/x c 77 1
kappara:/# open /dev/x
stream_open: no driver at major 77
open: failed
kappara:/# strsetup -d
removed /dev/x (c 77, 1): the kernel has no driver 77
```

## `kc` — Norton Commander-style file manager

Two-panel file manager.  Lives in `user/kc.c`, textually `#include`d
from `user/init.c` so it shares the shell's helpers (`cwrite`,
`cputc`, `cwd`, `resolve_path`, `path_canon`, ...) without a separate
user binary.

### Layout

`kc` fills the window, and draws again when its size changes.  Without a
known size it takes 80 columns and 24 rows.  Double-line borders (UTF-8 box
drawing) with the title embedded in the top border, Norton-style:

```
╔═════════════ /home/user ═════════════╦═══════════ Info ═══════════════╗
║ ..                            UP-DIR ║   Kappara Commander -- Info    ║
║ etc                              DIR ║                                ║
║ motd                              31 ║   Name: motd                   ║
║ readme                            93 ║   Path: /home/user/motd        ║
║                                      ║                                ║
║                                      ║   Type: regular file           ║
║                                      ║   Size: 31 bytes               ║
║                                      ║                                ║
║                                      ║   -- content ----              ║
║                                      ║   welcome to kappara! ...      ║
║                                      ║                                ║
║ ... (rows 2..21)                     ║   ... (info content)           ║
╚══════════════════════════════════════╩════════════════════════════════╝
 /home/user/motd  31 bytes
 1Help 3View 4Edit 5Copy 6Move 7Dir 8Del qQuit
```

Left panel is the file listing (navigable with arrow keys); right
panel is the **Info pane** showing the properties of the highlighted
entry: name, full path, and either a directory summary or, for
regular files, a content preview.  In a window of fewer than 80
columns, as on a phone held upright, there is no Info pane and the
listing has the whole width.  The last row fits 46 columns.  The preview is sniffed first:

- **Text** files (no NUL, no 0x7F, no control bytes outside
  HT/LF/CR in the first 256 bytes) get rendered as plain text with `?` for
  non-printables, from the beginning until the pane is full.
- **Binary** files get a compact hex dump:
  ```
    -- hex ----
    000  7f 45 4c 46 02 01 01 00 .ELF....
    008  03 00 b7 00 01 00 00 00 ........
    ...
  ```
  8 bytes per row + ASCII column on the right, ~14 rows shown
  (112 bytes total).  Non-printable ASCII bytes are rendered as `.`.

Classic Norton Commander palette: panel background **blue** (ANSI
`\033[44m`), regular files in light grey, directories in bold
bright-white, selected entry inverted to black-on-cyan,
function-key footer black-on-cyan.

### Keys

| Key                | Action                                        |
|--------------------|-----------------------------------------------|
| Arrow up / down    | Move cursor within active panel.              |
| Arrow left / right | Nothing yet.  |
| PgUp / PgDn        | Page through entries.                         |
| Home / End         | Jump to first / last entry.                   |
| `Tab`              | Switch to the second listing, which is not shown (Info is in its place). |
| `Enter`            | Enter directory; on a regular file, view it.  |
| `F1` or `1`        | Help overlay.                                 |
| `F3` or `3`        | View file (pager: `q`/Esc to dismiss).        |
| `F4` or `4`        | Edit the selected file: runs `/bin/vi`, and draws `kc` again when that ends. |
| `F5` or `5`        | Copy selected file.  Type the target.  |
| `F6` or `6`        | Move / rename, as `mv` does it.               |
| `F7` or `7`        | Make directory (prompts for name).            |
| `F8` or `8`        | Delete (file → `unlink`, dir → `rmdir`).      |
| `q`, `Q`, `Esc`, `Ctrl-X`, `F10` | Quit and return to the shell.  F10 is the classic NC binding but terminals and QEMU's GTK display routinely steal it -- prefer `q` or `Ctrl-X`. |

F-key escape sequences accepted: VT100 `ESC O P/Q/R/S` (F1..F4) and
xterm `ESC [ 11~ ... 21~` (F1..F10).  Number keys 1..0 fire F1..F10
unconditionally as a fallback for terminals whose function keys send
something exotic.

### Implementation notes

- Listing is parsed from `sys_ll`'s output.  The size field is
  8-char right-justified (or `MMMM,NNN` for chrdevs), so the parser
  splits each line at the *last* space before `\n` — everything to
  the right is the name, everything to the left is metadata.
- All paint paths funnel through a 4 KB output buffer (`kc_obuf`)
  flushed in 1 KB chunks, the size of the messages that the
  kernel cuts a write into.  Without the buffer, each `cputc`
  was its own `sys_write` and a full repaint took multiple seconds.
- `kc` is part of the shell and is invoked as a function call, not an
  exec.  When it returns, control goes back to the shell's
  dispatch loop.

## Jobs

What one line starts is a job: a program, or the two of a pipe (ADR-0030).

```
kappara:/# load cpu -t 60 -q &
[1] 26
kappara:/# vi /home/notes
^Z
[2] Stopped   vi /home/notes
kappara:/# jobs
[1] Running   load cpu -t 60 -q
[2] Stopped   vi /home/notes
kappara:/# kill %1
kill: sig 15 -> job 1
[1] Signal 15 load cpu -t 60 -q
kappara:/# fg
vi /home/notes
```

| You type | What it does |
|---|---|
| `command &`, `one \| two &` | Starts it in the background.  `[1] 26` is the number of the job, and those of its programs. |
| Ctrl-Z | Stops the job in front. |
| `jobs` | Lists the jobs: `Running`, `Stopped`, or how one ended: `Done`, `Exit 1`, `Signal 15`. |
| `fg [%n]` | Goes on with a job in front.  Without a number: the one that was stopped last, or else the one that was started last in the background. |
| `bg [%n]` | Lets a stopped job go on in the background. |
| `kill %n [sig]` | Sends a signal to all programs of the job, and lets a stopped one go on so that it can end. |
| Ctrl-C | Ends all programs of the job in front, and no other.  At the prompt it throws the line away. |

- Before each prompt the shell says which jobs have ended or stopped.
- A job in the background is stopped when it reads the keyboard or changes the settings of the
  terminal, until `fg`.  What it writes appears on the screen, between your own lines.
- `vi` and `more` draw their window again after `fg`.  The shell keeps the settings of the terminal
  for each job.
- The shell's own commands, such as `cd` and `kc`, cannot run in the background, and the shell says
  so.  `vi` that `kc` started can be stopped; `fg` goes on with it after `kc`.
- Each terminal has 64 jobs at most.
- `vi`, `ked` and `kc` ignore Ctrl-C; use their own command to leave.
- When a telnet connection ends, the job in front and the stopped ones get SIGHUP, which ends
  them.  Jobs in the background go on, and the next caller of that terminal finds them with `jobs`.

How the kernel does it is in [`ARCHITECTURE.md`](ARCHITECTURE.md), "Jobs".

## How input is implemented

- Every keystroke at the console arrives in the PL011 RX FIFO; telnet feeds tty4 to tty7 through
  `tty_remote_feed_byte`.
- `uart_rx_main` (a kernel thread) empties the FIFO once per tick (100 Hz),
  allocates an `mblk_t`, and `putnext`s it into the active `/dev/ttyN`.
- The shell is blocked in `sys_read(fd_console)` on the stream head's
  read wait queue.  The arrival wakes it; the byte gets echoed by the
  shell as it appends to the line buffer.

While a program runs, the terminal does this work instead of the shell.  Before it
starts one, the shell turns on `ICANON` and `ECHO` in `ldterm` (`tty_line()` in
`user/init.c`).  The terminal then shows what is typed, Backspace and Ctrl-U work, Ctrl-D
ends the input, and the program gets whole lines.  The shell turns both off again when the
program ends or is stopped.  `more` turns them off for its one key, which it reads from the terminal
of stderr.

The whole input path is SVR4 STREAMS — `uart_rx_main` is just a tiny
driver-shaped feeder, and a module pushed on the tty (such as `upper`)
would change every keystroke on its way to the shell.
