# Writing a program for kappara

An app for kappara is a program written in C.  You compile it on another computer, copy the file
into `/home` over FTP, and start it with `exec`.  The program reaches the system through kappara's
own small C library, `/lib/libc.so`, which all programs share.

kappara is not Linux, and a program for kappara is not a Linux program.  The C library is
kappara's own, in the line of Unix: its names are those of Unix and POSIX where kappara has the
thing, and a few calls take fewer parts.
[Where the ideas come from](ARCHITECTURE.md#where-the-ideas-come-from) says which Unix gave what.

The chapter `docs/DEVELOP.md` shows the steps of writing a program for kappara, what a program can
use, and what is missing.  `make smoke-sdk` does the same steps with the same files, so what is
written in the chapter is tested with every build.

## In short

On a Linux PC or a Mac, in kappara's source:

```sh
make cross                                       # once, and only where no cross compiler is
make sdk                                         # once: the library, its headers, kappara-cc
build/sdk/bin/kappara-cc hello.c -o hello        # compile
curl -T hello ftp://127.0.0.1:2121/              # copy into /home of kappara in QEMU
```

In kappara:

```
kappara:/# exec /home/hello 42
hello from outside the tree
argc=2 argv[0]=/home/hello
first arg: 42 (atoi: 42)
```

[On a Mac](#on-a-mac) says what a Mac needs before these steps.

## Three kinds of program

| Kind | Built with | How it gets into kappara | What it can use |
|---|---|---|---|
| A program of your own | `kappara-cc` from the SDK | over FTP into `/home` | kappara's whole C library |
| A program of kappara itself, in `cmd/` | `make` | inside the kernel file, in `/bin` or `/usr/bin` | the same, and the kernel's headers |
| A program made for Linux | a compiler for Linux on 64-bit ARM | over FTP into `/home` | 13 system calls of Linux |

The first kind is the subject of this chapter.  The other two have a section each near the end.

## What a program is

A program for kappara is an ELF file for 64-bit ARM that can be loaded at any address.  It does not
carry the C library in itself.  When the program starts, the kernel puts three files into a memory
of the program's own: the program, the C library and the dynamic linker.  The linker connects the
program to the library, and then the program's `main` runs.  `man library` tells it step by step.

A program runs in user mode, with its own memory.  A mistake in a program, such as a wrong
pointer, ends that program with the signal SIGSEGV and a message on the console.  kappara and
the other programs go on.

| What | At most |
|---|---|
| The file of a program | 256 KB |
| Its code and data in memory | 16 MB |
| The stack | 2 MB; 64 KB for each thread, also the first, once the program has more than one |
| The heap of `malloc` | 4 MB |
| Memory from `mmap` | 128 MB at one time |
| Threads of one program at one time | 31 beside the first |
| Programs and threads at one time, in all of kappara | 256 |
| Words on the command line, with the name | 32, each shorter than 128 characters |
| Shared libraries loaded with `dlopen` | 4 at a time, each file at most 128 KB |

What a program gives back it can take again (ADR-0021).  `mmap` takes the lowest free stretch of
its 128 MB that is long enough, and `munmap` makes the addresses free, also for a part of a
block.  The place of a thread's stack is free when the thread has ended.  So a program can run
as long as it likes, take memory for each piece of work and start a thread for it.  An address
that was given back names new memory soon: a pointer that is still used after `munmap` reads
other data and gets no fault, as in Unix.

## The C library

The library `/lib/libc.so` is 91 KB and has 239 functions, half of them for mathematics.  It is
how a program gets at what the system has: files, the terminal, memory, other programs, signals,
the clock, the devices in `/dev` and the state of the kernel in `/proc`.  Where a function needs
the kernel, it makes one of kappara's 54 system calls (`man syscalls`).

| Header | What is in it |
|---|---|
| `stdio.h` | `printf`, `snprintf`, `puts`, `getchar`, `fopen`, `fgets`, `getline`, `fread`, `fwrite`, `fseek`, `fclose`, `perror`; `rename`; `proc_cat` prints a file of `/proc` |
| `stdlib.h` | `malloc`, `calloc`, `realloc`, `free`, `atoi`, `strtol`, `atof`, `strtod`, `qsort`, `bsearch`, `getenv`, `exit` |
| `math.h` | the functions of C99 for `double` and `float`: `sqrt`, `pow`, `exp`, `log`, `sin`, `floor`, `fmod` and the others |
| `string.h`, `ctype.h` | `memcpy`, `memset`, `strlen`, `strcmp`, `strchr`, `strstr`, `strtok`, `strdup` and the others; `isdigit`, `toupper` and the others |
| `unistd.h` | `open`, `read`, `write`, `close`, `lseek`, `creat`, `unlink`, `mkdir`, `rmdir`, `chdir`, `getcwd`, `pipe`, `dup`, `dup2`, `fork`, `execve`, `wait`, `getpid`; `stime` sets the clock; `ls` and `ll` list a directory |
| `fcntl.h` | `fcntl`: whether calls on an open file wait (`F_SETFL` with `O_NONBLOCK`), and whether a program that is started gets the file (`F_SETFD` with `FD_CLOEXEC`) |
| `poll.h` | `poll` waits for several files at once, or only for a time (`man poll`) |
| `signal.h` | `sigaction`, `sigprocmask`, `sigsuspend`, `kill` |
| `sys/wait.h` | `waitpid`, and `WIFEXITED`, `WIFSIGNALED`, `WIFSTOPPED` and the others for what it says |
| `time.h` | `time`, `clock_gettime`, `clock_settime`; `gmtime`, `localtime`, `mktime`, `strftime`, `asctime`, `ctime`, `tzset`: a time as a date, in the time zone of `/etc/TIMEZONE` |
| `sys/time.h` | `gettimeofday`, `adjtime`; also what is in `sys/select.h` |
| `sys/select.h` | `select`, `FD_SET` and the others (`man select`) |
| `sys/mman.h` | `mmap`, `munmap` |
| `sys/stat.h`, `sys/mkdev.h` | `mknod` makes a device file in `/dev`, as in SVR4; `makedev`, `major` and `minor` pack and unpack its two numbers (`man mknod`) |
| `dlfcn.h` | `dlopen`, `dlsym`, `dlclose`, `dlerror` |
| `stropts.h` | `putmsg`, `getmsg`, `ioctl`: messages to a STREAMS device, as in SVR4 |
| `termios.h` | `tcgetattr`, `tcsetattr`, and the size of the terminal's window |
| `netdb.h` | `dns_lookup`, `host_to_ip`: a name to an address |
| `setjmp.h`, `errno.h`, `sys/auxv.h` | `setjmp`, `longjmp`; the error numbers; which instructions the CPU has |

Some calls take fewer parts than in other Unix systems, because kappara has no users and no
permissions.  `creat(path)` and `mkdir(path)` take only the name.  `open(path, 0)` opens a file
as it is, and `open(path, 1)` makes it empty first; either way the program can read it and write
to it.

**A pipe holds 16 KB.**  A `write` into a full pipe waits until somebody reads, as in every Unix.  So a
program that writes more than that into a pipe has to have a reader in another program or thread: when
only it reads the pipe itself, it waits for ever, and Ctrl-C ends it.  After
`fcntl(fd, F_SETFL, O_NONBLOCK)` the calls on that file never wait: they give -1 and `EAGAIN`, and a long
`write` gives the number of bytes that it could send.  A write into a pipe that nobody can read any
more ends the program with `SIGPIPE`.  A program that has said `SIG_IGN` for that signal gets `EPIPE`
instead.  Each thread has to say so for itself: in kappara a new thread starts with no answers to
signals.  [`ARCHITECTURE.md`](ARCHITECTURE.md), "Pipes", tells how it works.

**Waiting for several files, or for a time, is `poll`** (ADR-0044).  Here a program waits for a key or
for the network, and after a second it does something else:

```c
struct pollfd in[2] = { { .fd = 0, .events = POLLIN }, { .fd = net, .events = POLLIN } };

if (poll(in, 2, 1000) == 0)
	printf("nothing for a second\n");
```

`poll(NULL, 0, 200)` only waits, 0.2 seconds.  There is no `sleep` and no `usleep`.  `select` is there
for programs that have it already.

A new file is made with `creat(path)`.  `open` and `fopen` do not make one: `fopen(path, "w")`
on a name that is not there fails, and after `creat` it works.

Starting another program is one call in kappara.  `execve(path, argv)` starts the program beside
the one that calls, and gives back its number.  `wait(number)` waits until that program ends and
gives back what it returned.  `fork` is there too, and makes a copy of the program that calls.

A number is between 1 and 29999.  The numbers count up and begin again, so a number names
another program after about 30000 starts.  kappara keeps what a program ended with until a
`wait` has asked for it, once: a second `wait` for the same number gives -1.  So do `wait` and
`kill` for a number that kappara does not know.  kappara has 256 places for programs and threads
at one time.  When all are taken, `execve`, `fork` and `sys_spawn` give -1, and work again as
soon as a thread has ended.

`waitpid(number, &status, options)` also says which signal ended the program, or that it was stopped
(`WUNTRACED`).  With `WNOHANG` it does not wait, and gives 0 when there is nothing new.  A wrong
number gives -1 and `ECHILD` in `errno`.  It has no "any child": the number has to be that of a
program.

Ctrl-Z stops a program and `fg` lets it go on ([`SHELL.md`](SHELL.md), "Jobs").  A program needs
nothing for that, unless it draws the whole window: then it draws again when it gets `SIGCONT`, as
`cmd/vi.c` does.

`printf` knows `%d`, `%i`, `%u`, `%x`, `%X`, `%s`, `%c`, `%p` and `%%`, and for floating point `%f`,
`%e` and `%g`.  Before the letter go the flags `-`, `0`, `+`, `#` and blank, a width, a precision
such as `%.2f`, and `l` for long numbers.  There is no `%o` and no `%a`, and no `h`, `ll` or `z`
before a letter.

## Step by step

### 1. A computer to build on

kappara has no compiler of its own, so a program is compiled on another computer and copied in.
That computer is a Linux PC or a Mac.  It needs `make`, `git`, kappara's source, and a cross
compiler: a gcc that runs on that computer and makes code for 64-bit ARM.

```sh
git clone https://github.com/teoleg/kappara
cd kappara
```

On Ubuntu and Debian the cross compiler is a package, `aarch64-linux-gnu-gcc`, the same one
that builds kappara itself:

```sh
sudo apt-get install gcc-aarch64-linux-gnu
```

A Mac has no such package, and not every Linux has.  There `make cross` fetches a compiler:

```sh
make cross
```

`make cross` downloads one archive of about 150 MB, checks it against its SHA-256, and unpacks
it into the directory `cross/` of the source, 430 MB.  It is gcc 15.2.1 for 64-bit ARM without
a system (`aarch64-none-elf`) as the xPack project builds it, for Linux and for the Mac, each
with an Intel or an ARM processor.  When `cross/` holds a compiler, `make` uses it for all it
builds.  Nothing is installed outside the source, and `rm -rf cross` takes the compiler away.

### 2. The SDK

```sh
cd kappara
make sdk
```

`make sdk` makes the directory `build/sdk`.  It holds everything a program needs to be built
outside kappara's source: the C library, its headers, the start code, and the command
`kappara-cc`.

```
build/sdk/
  COPYRIGHT                 what you may do with it, and the notices of Sun and BSD, whose
                            <math.h> is in libc.so
  bin/kappara-cc            the compiler command
  sysroot/include/          the headers of the C library
  sysroot/lib/libc.so       the C library, to link against
  sysroot/lib/crt0.o        the start code: it calls main
  sysroot/lib/prog_linker.ld
  sysroot/lib/ld-kappara.so
  sysroot/lib/libm.a        empty, for programs that are built with -lm
```

`make sdk-tarball` packs the SDK into `build/kappara-sdk.tar.gz`, 72 KB, for a computer without
kappara's source.  Unpacked anywhere, its `bin/kappara-cc` finds the rest beside itself.  It
starts the compiler that built the SDK; where that one has another name or place, the variable
`KAPPARA_CC` says which.

### 3. Write and compile

This is `tools/sdk-test/hello.c`:

```c
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
	printf("hello from outside the tree\n");
	printf("argc=%d argv[0]=%s\n", argc, argv[0]);
	if (argc > 1)
		printf("first arg: %s (atoi: %d)\n", argv[1], atoi(argv[1]));
	return 0;
}
```

```sh
build/sdk/bin/kappara-cc hello.c -o hello
```

The file `hello` is 8 KB.  `kappara-cc` is the cross compiler that built the SDK, with the
settings that kappara needs, so it takes the options of gcc, such as `-Wall` and `-I`.

| `kappara-cc` | What it does |
|---|---|
| `hello.c -o hello` | compiles and links a program |
| `-c part.c` | compiles only, to `part.o` |
| `-shared lib.c -o lib.so` | makes a shared library |
| `--fp` | allows floating point at once, see below |

**Floating point** needs no flag.  `double`, `float`, `printf("%.2f")` and `<math.h>` work as in any
C program, with `-lm` or without it.  `kappara-cc` compiles with whole numbers only at first, and
when the compiler refuses that, once more with floating point.  So only a program that calculates
with such numbers pays for their registers (ADR-0031).  There is no `long double`.

The functions of `<math.h>` are as exact as those of a PC, up to the last digit.  Only `lgamma` has
fewer right digits, below 0 near the places where its result is 0.

One case needs `--fp`: a function of your own with `...`, such as `say(const char *format, ...)`,
in a file without floating point that is compiled alone with `-c`.  Such a function gets a `double`
from another file and writes `%f` as it stands, until its file is compiled with `--fp`.

### 4. Copy it into kappara

kappara's FTP server takes files into `/home`.  Any FTP program can send them; `curl` is on every
Mac and on most Linux PCs.

| Where kappara runs | The command on the other computer |
|---|---|
| In QEMU on the same PC (`make run`) | `curl -T hello ftp://127.0.0.1:2121/` |
| In the iPhone app | `curl -T hello ftp://ADDRESS:2121/` |

On the phone, the switch "Let other computers in" in the dashboard must be on, and the dashboard
shows the command with the phone's address.  The other computer must be in the same Wi-Fi
([`APP.md`](APP.md)).  There is no password, so the switch is off whenever the app starts.

On the phone the files in `/home` stay when kappara restarts and when the app gets a new version.
With `make run`, `/home` is in memory and is empty again at the next start.

### 5. Run it

```
kappara:/# ll /home
reg     8408 hello
kappara:/# exec /home/hello 42
hello from outside the tree
argc=2 argv[0]=/home/hello
first arg: 42 (atoi: 42)
```

`exec /home/hello 42` starts the program and gives it the word 42.  The path alone, `/home/hello
42`, does the same.  A name without a path is looked for only in `/bin` and `/usr/bin`: `hello`
alone starts the example program that comes with kappara, also in the directory `/home`.

### 6. Look inside, and when it fails

Three commands of kappara look into a program file.  `ldd /home/hello` shows the libraries that
the program needs, `nm /home/hello` the names it takes from them and the names it gives, and
`objdump /home/hello` its headers and sections.

```
kappara:/# nm /home/usetwice
0000000000000000 U dlerror
0000000000000000 U printf
0000000000000000 U dlclose
0000000000000000 U dlopen
0000000000000000 U dlsym
```

When a program does something that is not allowed, the kernel prints the kind of the fault, the
address of the instruction (`elr`), the address that the program wanted (`far`) and the registers,
and ends the program.  Here a program wrote to the address 8:

```
kappara:/# exec /home/crash
before the mistake

!! trap: sync_lo64  ec=0x24 (data abort (lower EL))  iss=0x4e
   elr=0x00000000200001c4  spsr=0x80000000
   esr=0x9200004e  far=0x0000000000000008
   ...
   killing tid=28 with SIGSEGV
kappara:/# uptime
up 12s, load average: 0.00, 0.00, 0.00
```

Addresses from 0x20000000 are in the program, those from 0x38000000 in the C library.  The PC
turns an address in the program, less 0x20000000, into a line of the source, because `kappara-cc`
keeps the notes for a debugger in the file:

```sh
$ aarch64-linux-gnu-addr2line -e crash 0x1c4
crash.c:8
```

The compiler from `make cross` has this command as `aarch64-none-elf-addr2line`, in
`cross/xpack-aarch64-none-elf-gcc-15.2.1-1.1/bin`.

## On a Mac

A Mac builds a program for kappara with the same steps as a Linux PC.  First it needs Apple's
Command Line Tools, which bring `make` and `git`.  `make --version` tells whether they are
there.  If not:

```sh
xcode-select --install
```

A window asks whether to install them.  That is needed once.  Then, in the Terminal:

```sh
git clone https://github.com/teoleg/kappara
cd kappara
make cross                                       # once: fetches the compiler
make sdk                                         # once: the library, its headers, kappara-cc
build/sdk/bin/kappara-cc hello.c -o hello        # compile
curl -T hello ftp://ADDRESS:2121/                # copy into /home of kappara on the phone
```

The compiler that comes with a Mac, the `clang` of Xcode, builds programs for macOS, and its
linker cannot write the ELF files that kappara runs.  So `make cross` fetches a gcc that can
(step 1), by the processor of the Mac:

| Mac | What `make cross` fetches | Needs |
|---|---|---|
| Intel processor | `xpack-aarch64-none-elf-gcc-15.2.1-1.1-darwin-x64.tar.gz`, 146 MB | macOS 11 or newer |
| Apple processor | `xpack-aarch64-none-elf-gcc-15.2.1-1.1-darwin-arm64.tar.gz`, 142 MB | macOS 11 or newer |

`make cross` fetches the archive with `curl`.  That matters on a Mac: macOS marks a file that a
browser downloaded and refuses to start the programs in it.  What `curl` fetched has no mark.

`make cross` and `make sdk` work with the `make` of a Mac, GNU make 3.81.  Building kappara
itself, plain `make`, needs GNU make 4, which a Mac does not have.  Homebrew has it ready-made:
`brew install make`, and then it is called `gmake`.  Starting kappara on the Mac needs QEMU
(`brew install qemu`).  For a Mac with an Intel processor Homebrew has no ready-made QEMU: it
compiles QEMU and 19 things that QEMU needs, and on GitHub's Mac it had 4 of the 20 after 20
minutes.  kappara in the iPhone app, or in UTM on the phone, needs none of this.

What was tried.  On a Linux PC: `make cross`, `make sdk` and `make smoke-sdk` with the Linux
archive of the same compiler, and all of `make test` with a kernel built by it.  With the `make`
of a Mac, built on that PC from the source that Apple publishes: `make sdk`.  The two archives
for the Mac were fetched, their sums checked and their programs looked into: they are for an
Intel and for an ARM processor and ask for macOS 11.
On a Mac with an Intel processor and macOS 15 GitHub did the steps until 28 December 2026, and
they passed: `make cross`, `make sdk` and a program compiled, and the kernel built with GNU make 4
from Homebrew, but not started.  Nothing checks that since then.  On macOS 12 nothing was tried.

## A shared library of your own

A program can load a shared library while it runs.  `kappara-cc -shared` makes the library, and
the program finds a function in it by name with `dlopen` and `dlsym`.  The functions of a library
can call each other and the C library, but nothing of the program or of another library.  These
are `tools/sdk-test/libtwice.c` and `tools/sdk-test/usetwice.c`:

```c
int twice(int x)
{
	return 2 * x;
}

int four_times(int x)
{
	return twice(twice(x));
}
```

```c
#include <dlfcn.h>
#include <stdio.h>

int main(void)
{
	void *lib = dlopen("/home/libtwice.so", 0);
	if (!lib) {
		printf("usetwice: %s\n", dlerror());
		return 1;
	}

	int (*twice)(int) = (int (*)(int))dlsym(lib, "twice");
	int (*four_times)(int) = (int (*)(int))dlsym(lib, "four_times");
	if (!twice || !four_times) {
		printf("usetwice: %s\n", dlerror());
		return 1;
	}

	printf("twice 21 is %d\n", twice(21));
	printf("four times 21 is %d\n", four_times(21));
	return dlclose(lib);
}
```

```sh
build/sdk/bin/kappara-cc -shared libtwice.c -o libtwice.so
build/sdk/bin/kappara-cc usetwice.c -o usetwice
curl -T libtwice.so ftp://127.0.0.1:2121/
curl -T usetwice ftp://127.0.0.1:2121/
```

```
kappara:/# exec /home/usetwice
twice 21 is 42
four times 21 is 84
kappara:/# nm /home/libtwice.so
00000000000002a0 T four_times
0000000000000290 T twice
```

## Reaching what the system has

kappara's own small programs are the examples to read.  Those of the first five rows use only
the C library, and build with `kappara-cc` as they are.  The last four also need headers of
kappara's source.

| To use | A program does | Read |
|---|---|---|
| A file | `open`, `read`, `write`, `close`, or `fopen` and `fgets` | `cmd/cat.c`, `cmd/wc.c`, `cmd/grep.c` |
| The state of the kernel | reads a file of `/proc`, which is text ([`PROCFS.md`](PROCFS.md)) | `cmd/ps.c` |
| The clock and the date | `time`, `localtime`, `strftime`; `clock_gettime(CLOCK_MONOTONIC, ...)` to measure how long something takes | `cmd/date.c`, `cmd/uptime.c` |
| The terminal: single keys, the size of the window | `tcgetattr`, `tcsetattr` | `cmd/more.c` |
| Several files at once, or a pause | `poll` | `man poll` |
| A name in the internet | `dns_lookup` | `cmd/host.c` |
| A TCP connection | opens `/dev/tcp` and sends TPI messages with `putmsg` and `getmsg` | `cmd/tcpconnect.c` |
| A TCP server | the same, with the helpers of `cmd/tpi.h` | `cmd/ftpd.c` |
| The language model | maps `/dev/weights`; where a machine computes, opens `/dev/model` and asks with `putmsg` and `getmsg` ([The language model in the system](ARCHITECTURE.md#the-language-model-in-the-system)) | `cmd/devmodel.h`, `cmd/modeld.c` |
| Threads, other programs, pipes and signals | `sys_spawn` of `user/syscall.h`; `fork`, `execve`, `wait`, `pipe` and `sigaction` of the C library | `cmd/load.c` |

The network is reached as in SVR4, and not with sockets.  A program opens `/dev/tcp`, `/dev/udp`
or `/dev/icmp`, each open gives a connection of its own, and the program talks to it in messages.
The layouts of these messages are in `include/kappara/net/tcp.h`.  The SDK does not carry that
header yet, so such a program is built with `-I` and the `include` directory of kappara's source.

## A program that belongs to kappara

A program that every copy of kappara should have lives in `cmd/`, as `ls`, `ps`, `ftpd` and
`tellme` do.  It is built by `make` and is inside the kernel file, so it comes with the next
version of the iPhone app and needs no copying.

A new one, called `name` here, needs these:

1. `cmd/name.c`, the program.
2. `Makefile`: its name in `CMD_ELFS`, as `tellme` and `modeld` are there.
3. `uts/aarch64/usrblobs.S`: a few lines that put `build/cmd/name.elf` into the kernel file.
4. `uts/os/user/user.c`: a `vfs_mknod_regfile(bin, "name", ...)`, which makes `/bin/name`.
5. `man/name.txt`, its manual page, and a line in [`SHELL.md`](SHELL.md).

The 30 programs in `/usr/bin` are copied at every start to a small disk in memory.  A file in `/bin`
stays in the kernel file and takes no memory.  So a new program goes there, as `tellme`, `modeld` and
`load` did.

A program in `cmd/` can use more than the C library.  With `user/syscall.h` it makes system calls that
the library does not wrap, such as `sys_spawn`, which starts a thread in the same program: 31 at
one time beside the first, each on a stack of 64 KB.  With
the kernel's headers in `include/kappara` it knows the layouts of the devices.

`load` (`cmd/load.c`, `man load`) is such a program, and the biggest example: threads, memory,
files, TCP, other programs, pipes and signals in one file.  It needs those two things of the
source and nothing else, so the SDK builds it too, in kappara's source directory:

```sh
build/sdk/bin/kappara-cc -Iinclude cmd/load.c -o load
```

## A program made for Linux

kappara is not Linux, but it understands 13 of Linux's system calls: `read`, `write`, `writev`,
`close`, `ioctl`, `exit`, `exit_group`, `getpid`, `brk`, `mmap`, `munmap`, `mprotect` and
`set_tid_address`.  A program made for Linux runs if it is a static-pie file for 64-bit ARM and
asks for nothing else.

A program made for Linux can read from the terminal, write to it and use memory on kappara.  It
cannot open a file, because kappara does not know Linux's call for that.  `make smoke-linux` and
`make smoke-linux-mmap` run two such programs, written without any C library
(`tools/sdk-test/linux-hello.c`).  A program built with a C library of Linux has not been tested.
[`INDIE.md`](INDIE.md) has the details and what is not done.

## What is missing

- **A compiler in kappara.**  A program cannot be built on the phone alone.
- **Other languages.**  C and assembly; there is no library for C++.
- **Threads in the C library.**  The kernel has them (`sys_spawn`), and `tellme` uses them for
  the model, but only programs in `cmd/` reach them.
- **Sockets.**  The network is `/dev/tcp` with messages, see above.
- **The headers of bigger systems.**  A program written for another Unix needs changes: there
  is no `pthread.h`, `sys/socket.h` or `dirent.h`, and `open` and `fcntl` know only the flags and
  commands named above.
- **Users and permissions.**  Every program may do whatever a program can do.
- **A way from the phone alone.**  Another computer in the same Wi-Fi has to send the file.

## Tests

`make smoke-sdk` builds `hello.c`, `libtwice.c`, `usetwice.c` and `float.c` from `tools/sdk-test`
with `kappara-cc`, in a directory outside kappara's source.  It starts kappara in QEMU, copies the
four files in over FTP, runs the three programs over telnet, and lets `nm` read files.  `float.c`
calculates, prints and reads 20,000 numbers, and must write the same as on the PC.  It is a part of
`make test`.  The steps of [On a Mac](#on-a-mac) are not a part of it.
