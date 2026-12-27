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

On a Linux PC, in kappara's source:

```sh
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

A Mac compiles the same program with another compiler: [On a Mac](#on-a-mac).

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
| Shared libraries loaded with `dlopen` | 4 at a time, each file at most 64 KB |

What a program gives back it can take again (ADR-0021).  `mmap` takes the lowest free stretch of
its 128 MB that is long enough, and `munmap` makes the addresses free, also for a part of a
block.  The place of a thread's stack is free when the thread has ended.  So a program can run
as long as it likes, take memory for each piece of work and start a thread for it.  An address
that was given back names new memory soon: a pointer that is still used after `munmap` reads
other data and gets no fault, as in Unix.

## The C library

The library `/lib/libc.so` is 26 KB and has 110 functions.  It is how a program gets at what the
system has: files, the terminal, memory, other programs, signals, the clock, the devices in
`/dev` and the state of the kernel in `/proc`.  Where a function needs the kernel, it makes one
of kappara's 47 system calls (`man syscalls`).

| Header | What is in it |
|---|---|
| `stdio.h` | `printf`, `snprintf`, `puts`, `getchar`, `fopen`, `fgets`, `getline`, `fread`, `fwrite`, `fseek`, `fclose`, `perror`; `proc_cat` prints a file of `/proc` |
| `stdlib.h` | `malloc`, `calloc`, `realloc`, `free`, `atoi`, `strtol`, `qsort`, `bsearch`, `getenv`, `exit` |
| `string.h`, `ctype.h` | `memcpy`, `memset`, `strlen`, `strcmp`, `strchr`, `strstr`, `strtok`, `strdup` and the others; `isdigit`, `toupper` and the others |
| `unistd.h` | `open`, `read`, `write`, `close`, `lseek`, `creat`, `unlink`, `mkdir`, `rmdir`, `chdir`, `getcwd`, `pipe`, `dup`, `dup2`, `fork`, `execve`, `wait`, `getpid`; `ls` and `ll` list a directory |
| `signal.h` | `sigaction`, `sigprocmask`, `sigsuspend`, `kill` |
| `time.h` | `time`, `clock_gettime` |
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
to it.  There is no `fcntl.h`.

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

`printf` knows `%d`, `%i`, `%u`, `%x`, `%X`, `%s`, `%c`, `%p` and `%%`, with `l` for long numbers,
a width, `-` and `0`.  It has no `%f`.

## Step by step

### 1. A computer to build on

kappara has no compiler of its own, so a program is compiled on another computer and copied in.
That computer needs Linux, the cross compiler `aarch64-linux-gnu-gcc`, and kappara's source.  On
Ubuntu or Debian:

```sh
sudo apt-get install gcc-aarch64-linux-gnu
git clone https://github.com/teoleg/kappara
```

The cross compiler `aarch64-linux-gnu-gcc` is the same one that builds kappara itself.  A Mac
does not have it and takes LLVM's compiler in its place: [On a Mac](#on-a-mac).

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
  bin/kappara-cc            the compiler command
  sysroot/include/          the headers of the C library
  sysroot/lib/libc.so       the C library, to link against
  sysroot/lib/crt0.o        the start code: it calls main
  sysroot/lib/prog_linker.ld
  sysroot/lib/ld-kappara.so
```

`make sdk-tarball` packs the SDK into `build/kappara-sdk.tar.gz`, 28 KB, for a computer without
kappara's source.  Unpacked anywhere, its `bin/kappara-cc` finds the rest beside itself.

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

The file `hello` is 8 KB.  `kappara-cc` is `aarch64-linux-gnu-gcc` with the settings that kappara
needs, so it takes the options of gcc, such as `-Wall` and `-I`.

| `kappara-cc` | What it does |
|---|---|
| `hello.c -o hello` | compiles and links a program |
| `-c part.c` | compiles only, to `part.o` |
| `-shared lib.c -o lib.so` | makes a shared library |
| `--fp` | allows floating point in the program |

A program may not use floating point unless it is built with `--fp`.  Without it the compiler
refuses `float` and `double`.  The reason is speed: kappara saves the floating-point registers
only for a program that has used them (ADR-0002).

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
up 12s
```

Addresses from 0x20000000 are in the program, those from 0x38000000 in the C library.  The PC
turns an address in the program, less 0x20000000, into a line of the source, because `kappara-cc`
keeps the notes for a debugger in the file:

```sh
$ aarch64-linux-gnu-addr2line -e crash 0x1c4
crash.c:8
```

## On a Mac

A Mac can compile a program for kappara.  Two things differ from the steps above: the compiler,
and where the SDK comes from.  Copying the program into kappara and running it are the same,
steps 4 to 6.

What was tried: the steps below were run on a Linux PC with the compiler that the Mac gets,
LLVM's clang and lld, in the versions 15.0.7 and 18.1.3.  `hello`, the shared library, the program
that loads it, a program with floating point and one with a mistake were built this way and ran
in kappara.  The archive for the Mac was looked into and holds both programs.  On a Mac itself
the steps have not been tried yet.

### The compiler

The compiler that comes with a Mac, the `clang` of Xcode, builds programs for macOS, and its
linker cannot write the ELF files that kappara runs.  LLVM's `clang` with LLVM's linker `lld`
can: it is one compiler for every kind of computer, and the option `--target` says for which.
LLVM publishes both in one archive.  Version 15.0.7 has one for each kind of Mac:

| Mac | Archive |
|---|---|
| Intel processor, macOS 12 or newer | `clang+llvm-15.0.7-x86_64-apple-darwin21.0.tar.xz`, 728 MB |
| Apple processor, macOS 13 or newer | `clang+llvm-15.0.7-arm64-apple-darwin22.0.tar.xz`, 644 MB |

In the Terminal, for the first of the two:

```sh
cd ~
curl -LO https://github.com/llvm/llvm-project/releases/download/llvmorg-15.0.7/clang+llvm-15.0.7-x86_64-apple-darwin21.0.tar.xz
tar xf clang+llvm-15.0.7-x86_64-apple-darwin21.0.tar.xz
```

`kappara-cc` uses the compiler that the variable `KAPPARA_CC` names.  A small script makes
LLVM's clang that compiler:

```sh
cat > ~/kappara-clang <<'EOF'
#!/bin/sh
LLVM=$HOME/clang+llvm-15.0.7-x86_64-apple-darwin21.0
exec "$LLVM/bin/clang" --target=aarch64-linux-gnu --ld-path="$LLVM/bin/ld.lld" \
     -Wno-unused-command-line-argument "$@"
EOF
chmod +x ~/kappara-clang
export KAPPARA_CC=$HOME/kappara-clang
```

`--target=aarch64-linux-gnu` asks for 64-bit ARM code in an ELF file, and `--ld-path` names
LLVM's linker.  The last option keeps clang quiet about options that one step does not use.  The
word `linux` in the target names the conventions of the file, as it does in
`aarch64-linux-gnu-gcc`.  `kappara-cc` switches off the compiler's own libraries and start code,
so nothing of another system gets into the program.

### The SDK

`make sdk` builds the C library with `aarch64-linux-gnu-gcc`, which a Mac does not have.  So the
SDK comes to the Mac as the file `kappara-sdk.tar.gz`, 28 KB, which `make sdk-tarball` makes on
a Linux PC (step 2).  It works wherever it is unpacked:

```sh
mkdir ~/kappara-sdk
tar xzf kappara-sdk.tar.gz -C ~/kappara-sdk
~/kappara-sdk/bin/kappara-cc hello.c -o hello
curl -T hello ftp://ADDRESS:2121/
```

### What is different with clang

- A program that uses floating point without `--fp` is refused by the linker, with
  `undefined symbol: __muldf3` or a similar name.  gcc names the line of the source.
- In step 6, `llvm-addr2line -e crash 0x1c4` takes the place of `aarch64-linux-gnu-addr2line`.
  It is in the `bin` of the archive, beside `clang`.

## A shared library of your own

A program can load a shared library while it runs.  `kappara-cc -shared` makes the library, and
the program finds a function in it by name with `dlopen` and `dlsym`.  These are
`tools/sdk-test/libtwice.c` and `tools/sdk-test/usetwice.c`:

```c
int twice(int x)
{
	return 2 * x;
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
	if (!twice) {
		printf("usetwice: %s\n", dlerror());
		return 1;
	}

	printf("twice 21 is %d\n", twice(21));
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
kappara:/# nm /home/libtwice.so
0000000000000270 T twice
```

## Reaching what the system has

kappara's own small programs are the examples to read.  Those of the first five rows use only
the C library, and build with `kappara-cc` as they are.  The last four also need headers of
kappara's source.

| To use | A program does | Read |
|---|---|---|
| A file | `open`, `read`, `write`, `close`, or `fopen` and `fgets` | `cmd/cat.c`, `cmd/wc.c`, `cmd/grep.c` |
| The state of the kernel | reads a file of `/proc`, which is text ([`PROCFS.md`](PROCFS.md)) | `cmd/ps.c` |
| The clock | `clock_gettime` | `cmd/uptime.c` |
| The terminal: single keys, the size of the window | `tcgetattr`, `tcsetattr` | `cmd/more.c` |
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

The directory `/usr/bin` has 27 programs, and its one block of names is full.  So a new program
goes into `/bin`, as `tellme`, `modeld` and `load` did.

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
- **Floating point in `printf`.**
- **The headers of bigger systems.**  A program written for another Unix needs changes: there
  is no `fcntl.h`, `pthread.h`, `sys/socket.h` or `dirent.h`.
- **Users and permissions.**  Every program may do whatever a program can do.
- **A way from the phone alone.**  Another computer in the same Wi-Fi has to send the file.

## Tests

`make smoke-sdk` builds `hello.c`, `libtwice.c` and `usetwice.c` from `tools/sdk-test` with
`kappara-cc`, in a directory outside kappara's source.  It starts kappara in QEMU, copies the
three files in over FTP, runs the two programs over telnet, and lets `nm` read them.  It is a
part of `make test`.  The way with clang, [On a Mac](#on-a-mac), is not a part of it.
