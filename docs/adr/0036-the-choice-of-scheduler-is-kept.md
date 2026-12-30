---
id: ADR-0036
title: The choice of scheduler is kept in /etc/scheduler.conf
status: accepted
date: 2026-12-30
paths:
  - "uts/os/fs/kfs.c"
  - "include/kappara/fs/kfs.h"
  - "uts/os/user/user.c"
  - "uts/virt/virtio_console.c"
  - "user/init.c"
  - "cmd/dispadmin.c"
---

# ADR-0036: The choice of scheduler is kept in /etc/scheduler.conf

## Context

**What is wrong.** kappara always starts with System V's scheduler. Whoever chose EEVDF has to
choose it again after every restart.

**How to see it.** Type `dispadmin -d EEVDF`, restart, type `dispadmin -d`. It says TS.

**Where.** The choice is one variable in the kernel, `defaultcid` in `uts/os/proc/sched.c`. Nothing
writes it to the disk. `/etc` cannot hold it yet: `uts/os/user/user.c` makes it new in memory at
every start, with three files of the kernel.

**The owner, 2026-12-30:** "yes its a gap!! pls fix it", "all config must go to /etc", "it has to be
named as schdeuler config".

**What Solaris does** (dispadmin(8) and inittab(5), read in the text of illumos):

- `dispadmin -d class` saves the name in a file in `/etc`, and the next start uses it. There the
  file is `/etc/dispadmin.conf`, with the line `DEFAULT_SCHEDULER=FSS`.
- `dispadmin -d` alone shows the class.
- `init` first runs the entries of the kind `sysinit` and waits for each. Only then comes the first
  prompt.

## Decision

**1. One file, and one line in it decides.**

```
# The scheduler that kappara starts with: TS or EEVDF.
# dispadmin -d writes this file, and you can too (man dispadmin).
DEFAULT_SCHEDULER=TS
```

The first start makes it, with TS.

**2. `dispadmin -d EEVDF` writes it.** The scheduler changes at once, as today. Then the new text
goes into a second file, and that file gets the name of the first. So the file is whole at every
moment, even when the power goes.

```diff
  /* cmd/dispadmin.c, save() */
+ fd = open("/etc/scheduler.conf.new", 0);
+ ok = write(fd, text, n) == n;
+ close(fd);
+ if (ok && rename("/etc/scheduler.conf.new",
+                  "/etc/scheduler.conf") == 0)
+ 	return 0;
```

**3. The button on Overview runs the same command.** There is one way to change the scheduler.

```diff
  /* uts/virt/virtio_console.c, thread monitor */
- if (cls) sched_use(cls);
+ if (cls) dispadmin(cls);  /* /bin/dispadmin -d cls */
```

**4. Every start reads it**, before the first prompt.

```diff
  /* user/init.c */
+ const char *sched[] = { "/bin/dispadmin", "-u", 0 };
+ (void)sys_waitpid((int)sys_execve(sched[0], sched), 0, 0);
```

**5. `/etc` is on the disk.** It is the directory `etc` at the top of the disk that holds `/home`.
The format of the disk stays as it is.

```diff
  /* uts/os/user/user.c, after /home is mounted */
+ if (mounted && kfs_show_as(home, "etc", vfs_lookup("/etc")) < 0)
+ 	kprintf("exec: /etc has no place on the disk, "
+ 	        "so no setting is kept\n");
```

`kfs_show_as` is new, about 20 lines in `uts/os/fs/kfs.c`. The mount hangs the top of the disk into
the tree as `/home`. This does the same with one directory, as `/etc`.

The kernel's files `motd`, `readme` and `strsetup.conf` stay in `/etc` and stay read-only. Their
names now count as taken. Without that, `mv` onto `motd` would free a name that the kernel never
allocated.

```diff
  /* uts/os/fs/kfs.c, making a file */
- struct buf *bp = dir_find(dir, name, &k);
- if (bp) { brelse(bp); return -1; }
+ if (taken(dir, name)) return -1;
  /* renaming a file */
- if (!c) return -1;
+ if (!c || (!there && taken(b, as))) return -1;
```

**What you see then:**

| you | kappara |
|---|---|
| choose EEVDF by command or button, then restart or lose power | starts with EEVDF |
| edit the file with `vi` | uses it at the next start, or at once after `dispadmin -u` |
| write nonsense into it | says which line is missing, and starts with TS |
| delete it | makes it again at the next start, with TS |
| have a full disk | runs EEVDF, and says that it is not kept |
| have no disk | keeps it in memory, like `/home`, until the restart |

**Different from Solaris:**

- The file's name is the owner's choice. kappara makes the file at the first start.
- The scheduler changes at once, not at the next start (ADR-0034).
- `dispadmin -u` is not in Solaris's manual page. That Solaris uses it at the start is written down
  from memory.
- Everybody may change it, because kappara has no users.
- Left out: `-l` and `-c`, which list the classes and change their numbers.
- Solaris would hang such a directory in with a mount of its own, lofs. kappara has no lofs, and
  lofs would hide the kernel's three files.

**Files, 20 in all:**

- Kernel and programs: `uts/os/fs/kfs.c`, `include/kappara/fs/kfs.h`, `uts/os/user/user.c`,
  `uts/virt/virtio_console.c`, `user/init.c`, `cmd/dispadmin.c`
- Tests: `tools/test-kfs.c`, `tools/test-app.sh`, `Makefile`
- Documents: `man/dispadmin.txt`, `docs/ARCHITECTURE.md`, `docs/SHELL.md`, `docs/KED.md`,
  `docs/APP.md`, `docs/BUILDING.md`, a note in ADR-0018 and one in ADR-0034
- This ADR, its link in `.claude/rules/`, its line in `docs/ADR.md`

**Not changed:** both schedulers, STREAMS, the network, the format of the disk, and everything under
`ios/`.

**Done means.** Measured on a copy outside the repository, in real QEMU (`virt`, 4 cores):

| check | result |
|---|---|
| the disk stops at any write, 440 different moments | the file has all of the old or all of the new text |
| the plug is pulled after a change, both ways | the last choice runs |
| `rm`, `mv`, `cp`, `touch`, `mkdir` on the kernel's files in `/etc` | refused, nothing breaks |
| 200 changes the way the button makes them, beside `load cpu` and `load fs write` | 56 ms in the middle, 149 ms at most, the last one counts |
| 90 changes from many shells at once | the file is whole, no memory is lost |
| a disk of 2.0.35 goes to the new kernel, back, and again | every file is there, and so is the choice |
| full disk, foreign disk, a file named `etc` in the way | it says so, and no other file changes |
| the start | 17 ms longer |
| the kernel file | 12,607,488 bytes, as before |
| `make test` | ALL TESTS PASS |
| the AWS image with an NVMe disk, `make smoke-ami` | passes, the choice is kept |

`make test` ran before the last line of code and the documents. It runs again in the repository.

## Consequences

- The next setting has a place: a file in `/etc`.
- 2.0.35 and older show the directory as `/home/etc`. A directory `/home/etc` that you made yourself
  becomes `/etc`. A file with that name stays; then no setting is kept, and kappara says so at the
  start.
- Your own comments in the file are gone after the next `dispadmin -d`.
- FTP still writes only under `/home`.

## Alternatives

- lofs, as in Solaris: a whole file system for one directory.
- The file in `/home`: fewer lines, but settings belong in `/etc`.
- A part of the disk of its own for `/etc`: every disk would have to be divided anew.
- Leave it: the choice is lost at every restart.

Unix before: settings have been in `/etc` since Research Unix. `dispadmin -d` and its file are from
Solaris.
