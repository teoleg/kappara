---
id: ADR-0035
title: Corrections after an outside review
status: accepted
date: 2026-12-30
paths:
  - "uts/os/fs/kfs.c"
  - "uts/os/fs/vfs.c"
  - "include/kappara/fs/kfs.h"
  - "include/kappara/fs/bdevsw.h"
  - "uts/os/proc/sched.c"
  - "uts/virt/virtio_blk.c"
  - "ios/emu/dev/virtio_blk.c"
  - "cmd/mv.c"
  - "tools/test-kfs.c"
---

# ADR-0035: Corrections after an outside review

## Context

An outside review of `3981f0a` found nine points.  Eight are right.  Two can cost files.

## Decision

The lines that matter in each change:

**1. `mv` on a full disk destroys the file it replaces.**  New system call `rename`, number 49.

```diff
- copy_file("mv", from, to);  /* empties to */
- unlink(from);
+ rename(from, to);
```

kfs changes the names in this order.  The mark tells the next start what to finish.

```diff
+ dir_set(from, name, ino | KFS_LEAVES);
+ dir_add(to, as, ino);
+ dir_drop(from, name);
```

**2. A stop of the iPhone while it writes can cost all of `/home`.**  Data goes to the disk before what
leads to it.

```diff
+ flush(n->m);           /* kfs, 3 places */
  inode_write(n->m, n->ino, &n->d);

- ok = fsync(disk) == 0;         /* the app */
+ ok = fcntl(disk, F_BARRIERFSYNC) == 0;
```

**3. A disk can be mounted with files missing.**

```diff
- show_all(root);
+ if (show_all(root) < 0) return -1;
```

**4. The clock can disturb the switch of the scheduler.**

```diff
+ spin_lock(&MASTER->cpu_disp_lock);
  gone = sclass[t->t_cid]->cl_tick(t);
+ spin_unlock(&MASTER->cpu_disp_lock);
```

**5. Screens.**  `0.05 s, full` for a snapshot that ended early.  `in memory` for `/home` without a disk.

**6. Texts.**  The README shows the scheduler experiment after `make run`.  The manual is corrected about
Linux, vnodes and loss of power.

The ninth point does not apply: kappara has one multiplexor.

Done means: stopped at any write, no finished file is lost and no disk is refused.  500,000 switches, no
wrong priority.  `make test` checks both.

## Consequences

- Files are written more slowly on the phone.  `load fs write` will show how much.
- The last moment before a stop can still be lost.
- `cp`, `vi`, `ked` and uploads can still cost the old file on a full disk.
- 2.0.34 and older refuse a disk that stopped in the middle of a `rename`.

## Alternatives

- Correct only the manual: both dangers stay.
- A journal in kfs: much more code.

Unix before: `rename` came with 4.2BSD.
