---
id: ADR-0018
title: "Device files can be made and removed: mknod, and strsetup after Digital UNIX"
status: accepted
date: 2026-12-27
paths:
  - "include/kappara/abi/syscall.h"
  - "include/kappara/io/cdevsw.h"
  - "uts/os/io/cdevsw.c"
---

# ADR-0018: Device files can be made and removed: `mknod`, and `strsetup` after Digital UNIX

## Context

A device file is a name with two numbers: which driver, and which of its devices.  `ll /dev` shows
both.  Driver 30 is the clone driver: (30, 19) means "driver 19, a new device for every open".

Only the kernel made device files, at boot, from lists in its code.  There was no `mknod`, neither as
a system call nor as a command.  `rm /dev/udp` answered "'/dev' has no unlink op".

The owner: "mknod is essntial tool has to be added".  For the tool: "shall show or create delelete",
"make it close to dec".

Where it comes from:

- `mknod` is from Research Unix, as a call and as a command.  Both are in the manual of the Sixth
  Edition.
- System V Release 4 gave the call the shape `mknod(path, mode, dev)`.
- Digital UNIX had `strsetup`.  `-c` lists the STREAMS drivers and modules that the kernel has.  `-i`
  makes their device files from a table, `/etc/strsetup.conf`.  `-d` removes the files of that table
  whose driver the kernel does not have.

DEC's manual page itself could not be read when this was written, because the two sites that hold it
were blocked.  The three options are confirmed by search results.  The exact look of `-c` is not.

**Measured in a trial on a copy outside the repository.**  The copy's kernel made 24 device files with
wrong or unusual numbers.  Each was opened, written or read once, and closed.

- **2 hurt the kernel.**
  - Terminal 9, which does not exist (14, 9): the open succeeds although the driver says no.  After
    one write and the close the kernel stops with a fault.  The address it fails on is made of the two
    letters that were written.
  - A clone file of the terminal driver (30, 14): after the open the console takes no more commands.
- **4 were refused at the open**, as it should be: clone files for drivers that are not there.
- **15 survived**, among them null, the console, tcp and `/proc/ps` under other numbers.  Whether each
  does something useful was not checked.
- **3 could not be tried**: their drivers were not there in the trial.

Nobody could reach the two faults, because nothing could make such a file.  With `mknod` everybody
can, so this decision closes both.

## Decision

1. **System call 46: `mknod(path, mode, dev)`**, in the shape of System V Release 4.  `mode` says
   character or block device.  `dev` holds both numbers; a program makes it with
   `makedev(major, minor)`.  The C library gets `mknod` in `<sys/stat.h>` and `makedev`, `major`,
   `minor` in `<sys/mkdev.h>`, where System V has them.
2. **`mknod` makes the file whatever the numbers are**, as Unix does.  A wrong number shows at the
   open.
3. **Device files are made and removed in `/dev` only.**  `/proc`, `/etc` and `/bin` stay as the kernel
   makes them.
4. **`rm` removes a device file.**  A device that is open stays open; only the name goes.
5. **A wrong number never hurts the kernel.**  An open fails when no driver has the number, when the
   driver refuses it, and when a clone file names a driver that was not made for clone opens.  A
   driver says at registration whether it takes them.
6. **The command `mknod name c|b major minor`**, as in Research Unix.
7. **The command `strsetup`**, after Digital UNIX:
   - `strsetup -c` shows one table of all drivers and modules: name, device or module, number.
   - `strsetup -i` makes every device file of the table that is missing and whose driver is there.
   - `strsetup -d` removes the device files in `/dev` whose driver is not there.
8. **The table is the kernel's own.**  The kernel notes each device file that it makes in `/dev` at
   boot, the disks too.  `/etc/strsetup.conf` shows that list: driver, file, kind, and the device's
   number or the word `clone`.  It cannot be edited.
9. **The list of drivers by number in `/proc/streams`** belongs to this decision.  It was built on
   2026-12-26 on the owner's "streams yes" (commit `0d8a72b`).  `strsetup` reads the numbers there.

Done means, measured:

- The 24 files of the trial, made with `mknod` on the real kernel: each opens or is refused, and the
  kernel and the console go on.  The two that hurt are refused.
- After `mknod /dev/t c 30 19`, `/dev/t` opens the same stream as `/dev/tcp`.
- After `rm /dev/udp` the command `host` finds no name any more; after `strsetup -i` it does.
- `make test` passes whole, with a new self-test for this.

*Measured when it was built, in QEMU with 4 CPUs (`test mknod`): of the 24 files 10 open and 14 are
refused, the two that hurt among them, and the kernel and the console go on.  More are refused than
in the trial: a clone file is refused for every driver that is made for one device (null, the
console, the frame buffer, `upper`), and so is the file of a disk that is not there.  The 3 that
could not be tried then are among the 24 now.  `/dev/t`, made as `c 30 19`, carries a TCP
connection whose other end was opened through `/dev/tcp`.  In the app's emulator, where the network
knows the name: `host localhost` says 127.0.0.1; after `rm /dev/udp` it says "cannot open
/dev/udp"; after `strsetup -i` it says 127.0.0.1 again.*

## Consequences

- `/dev` is no longer fixed at boot.  What is made by hand is gone after a restart, because `/dev`
  lives in memory.
- kappara has no users, so every program can make a device file.  That is why point 5 has to hold.
- 47 system calls.  Number 46 means `mknod` from then on.
- The two faults of the trial are fixed with it.
- `rm /dev/console` becomes possible, as on every Unix.  `strsetup -i` puts the name back.
- *Found when it was built:* a file made with `mknod` can name a device that another program has
  open, such as its TCP connection (`c 19 0`), and then both use that device.  Unix shares a device
  in this way, and kappara has no permissions that could forbid it.
- Different from Digital UNIX: there the administrator edits the table, and `-i` runs at every boot.
  On kappara the kernel makes its files itself, and `/etc` lives in memory, so an edit could not stay.
  *Since ADR-0036 `/etc` is on the disk.  The kernel's list in it can still not be edited.*
- kappara keeps its split of the device number: 8 bits for the driver and 24 for the device, where
  System V has 14 and 18.  Programs use `makedev`, so only that header knows the split.
- Not in this decision:
  - device files on the disk file system (kfs has no place for the two numbers; its format would
    change)
  - named pipes
  - a `stat` call
  - a table that the owner can edit
  - the driver numbers that the modules `upper` and `delay` have

## Alternatives

- **Refuse a number without a driver already at `mknod`.**  Finds a typing mistake at once.  Unix does
  not do it, and `strsetup -d` would have nothing to do.
- **Only a command built into the shell, without a system call.**  Smaller.  A program written with
  the SDK could not make a device file.
- **Device files in every directory, on disk too.**  As Unix has it.  Needs a new format of kfs.
- **A table in a file that the kernel reads at boot**, as DEC ran `strsetup -i` at every boot.  One
  mistake in the file could keep kappara from starting.
- **System V's `strconf` and `strchg`.**  They show and change the modules of one open stream.  The
  shell's `push` and `pop` and `/proc/streams` do that already.
- **Solaris' `/etc/name_to_major` and `devfsadm`.**  Made for drivers that come and go while the
  system runs.  kappara's are fixed when it is built.
