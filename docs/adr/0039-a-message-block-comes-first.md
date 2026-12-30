---
id: ADR-0039
title: A message block comes first, as in System V
status: accepted
date: 2026-12-30
paths:
  - "include/kappara/io/streams.h"
  - "uts/os/io/streams.c"
---

# ADR-0039: A message block comes first, as in System V

## Context

**What is wrong.** A STREAMS message has three parts: the message block (`mblk_t`), its data block
(`dblk_t`) and the bytes. In System V a small message is one piece that begins with the message
block. In kappara the message block lies inside the data block, for every size. ADR-0024 put it
there to save two allocations, and did not say that System V has it the other way round.

**How to see it.** Start `load net send` and look at Memory, Kernel, or at `/proc/slabinfo`. The row
`mblk` says 0. Measured in QEMU: in eight looks 5 to 577 messages were on their way, and the row
said 0 each time.

**Where.** `include/kappara/io/streams.h`:

```c
struct dblk {
	unsigned char	*db_base;
	unsigned char	*db_lim;
	int		 db_ref;
	unsigned char	 db_type;
	mblk_t		 db_mblk;  /* the message block */
};
```

`allocb` in `uts/os/io/streams.c` takes this together with the bytes, from one of eight caches,
`dblk_16` to `dblk_2048`. The cache `mblk` serves only `dupb`, which kappara needs when two programs
get the same ping.

**The owner, 2026-12-30:** "mblk cant be 0", "i can understand when mblk includes dblk for small
messages but not vise versa", "yes create adr for fix of mblk structure".

**What System V says:**

- A message block points to a data block, and that says where the bytes are (allocb(9F), msgb(9S),
  datab(9S), read in the text of illumos).
- Several message blocks can point to one data block. It stays until the last of them is freed
  (datab(9S), dupb(9F)).
- These pages do not say how the parts lie in memory. System V Release 4 has `struct mdbblock` for
  that: a message block, its data block, and room for a small message. The bytes of a bigger one lie
  apart. This is written down from memory. A search confirms the name, and that it holds a message
  block and a data block (Vahalia, "UNIX Internals"). System V's own source was not seen.

**Which messages kappara sends.** Counted in today's kernel, 4 seconds each:

| | up to 64 bytes | bigger |
|---|---|---|
| `load net send` | 587,000 | 176,000 |
| `load net open` | 778,000 | 7 |
| `load streams push` | 227,000 | 7 |
| `load streams pipe` | 377 | 161,000 |

So 64 bytes are enough for everything but the data itself: the small headers of the protocols, and
TCP's segments without data.

## Decision

**1. One piece, and the message block comes first.**

```c
#define FASTBUF	64

struct mdbblock {
	mblk_t		msgblk;		  /* 56 bytes */
	dblk_t		datblk;		  /* 24 */
	unsigned char	databuf[FASTBUF]; /* 64 */
};
```

That is 144 bytes, and 28 of them fill a page. `db_mblk` goes out of `struct dblk`.

```
up to 64 bytes       bigger
+--------+           +--------+
|  mblk  |           |  mblk  |
+--------+           +--------+
|  dblk  |           |  dblk  |---> +---------+
+--------+           +--------+     |  bytes  |
|  bytes |           | unused |     +---------+
+--------+           +--------+
```

**2. Every message block comes from the cache `mblk`**, that of `dupb` too. So the row says how many
there are.

**3. The bytes of bigger messages come from six caches:** `databuf_128`, `databuf_264`,
`databuf_576`, `databuf_1352`, `databuf_2024` and `databuf_2048`. A page holds 31, 15, 7, 3, 2 or 1
of them. They replace the eight `dblk_…`. The longest message stays 2048 bytes.

**4. The lines that change** in `uts/os/io/streams.c`:

```diff
  /* allocb */
- dblk_t *db = kmem_cache_alloc(&dblk_caches[i].cache);
- if (!db)
+ struct mdbblock *m = kmem_cache_alloc(&mblk_cache);
+ if (!m)
  	return NULL;
- db->db_base = (unsigned char *)(db + 1);
+ dblk_t *db = &m->datblk;
+ db->db_base = size <= FASTBUF ? m->databuf
+             : kmem_cache_alloc(&databuf_caches[i].cache);
+ if (!db->db_base) {
+ 	kmem_cache_free(&mblk_cache, m);
+ 	return NULL;
+ }
- mblk_t *mp = &db->db_mblk;
+ mblk_t *mp = &m->msgblk;

  /* freeb */
- if (mp != &db->db_mblk)     /* dupb made it */
+ if (db != &((struct mdbblock *)mp)->datblk)
  	kmem_cache_free(&mblk_cache, mp);
- if (db->db_ref == 1 || atomic_dec_and_test(&db->db_ref))
- 	kfree(db);
+ if (db->db_ref == 1 || atomic_dec_and_test(&db->db_ref)) {
+ 	struct mdbblock *m = (struct mdbblock *)
+ 	    ((char *)db - offsetof(struct mdbblock, datblk));
+ 	if (db->db_base != m->databuf)
+ 		kfree(db->db_base);
+ 	kmem_cache_free(&mblk_cache, m);
+ }
```

`dupb` needs no change. It gets a whole piece and uses only the message block in it. How System V's
`dupb` takes its block is not known here.

**5. "Messages in use" on the app's Streams screen** adds up the rows `dblk_…`. It takes the row
`mblk`, one word in the app's own code.

**Files, 16 in all:**

- Kernel: `include/kappara/io/streams.h`, `uts/os/io/streams.c`, `uts/os/core/kmem.c` (a comment)
- App: `ios/app/StreamsPage.m` (one word), `ios/app/status.h` (a comment)
- Tests: `cmd/test.c`, `tools/check-screens.py`, `tools/test-status.c`
- Documents: `docs/ARCHITECTURE.md`, `docs/PROCFS.md`, `docs/SHELL.md`, `man/memory.txt`, a note in
  ADR-0024
- This ADR, its link in `.claude/rules/`, its line in `docs/ADR.md`

**Not changed:** the about 80 calls of `allocb` in modules, drivers and the network; nobody outside
these functions sets `b_datap`, `db_base` or `db_lim`. Queues, flow control and service routines
stay as they are, so none of the steps of ADR-0038 is in here.

**What it costs:**

| | today | then |
|---|---|---|
| allocations, up to 64 bytes | 1 | 1 |
| allocations, bigger | 1 | 2 |
| memory with 577 messages on their way | 456 KB | 512 KB |
| `load streams pipe` | 37.5 MB/s | about 36.3 |
| `load net send` | 12.2 MB/s | about 11.8 |

The last two rows compare today's kernel with a throwaway copy of it that only does one more
allocation for each bigger message, 4 and 13 runs each. Single runs of `load net send` differ by
more than that.

*Built on a copy on 2026-12-30 and measured again, five runs each on the same PC. Each run had the
kernel's code at another place in memory, because in QEMU that alone changes the speed:*

| | before | with this |
|---|---|---|
| the app's emulator: `load net send` | 10.6 MB/s | 10.5 |
| the app's emulator: `load streams pipe` | 33.9 MB/s | 33.5 |
| QEMU: `load net send` | 16.5 MB/s | 14.7 |
| QEMU: `load streams pipe` | 40.3 MB/s | 38.7 |
| QEMU: `load streams push`, times a second | 25,000 to 32,200 | 24,000 to 27,200 |
| QEMU: `load net open`, connections a second | 4,710 | 4,620 |
| memory of the messages at the peak of `load net send` | 568 KB | 640 KB |

*So in QEMU the network loses 11% and not 3%. The throwaway copy took one more piece of memory but
never used it. The kernel executes 1.7% more instructions for each megabyte. The rest comes, most
likely, from message block and bytes lying in two pages now, which QEMU has to look up again after
each change to another program. That was not proven. The owner saw these numbers and said "go 39".*

*All self-tests passed with a pattern behind every buffer. During `load net send` the row `mblk`
said 79 to 596. After the second and third round of `test slabs`, `test pipefull` and `load all` as
many pages were free as after the first.*

**Done means**, in real QEMU, first on a copy and then in the repository:

- While 100 messages wait in a pipe, the row `mblk` says 100 more than before. After the read it
  says as many as before. This is new in `test slabs`, which also tries the new sizes at their
  borders.
- During `load net send` the row is not 0 while messages are on their way.
- All self-tests pass with a pattern behind every buffer, so nobody writes more bytes than it asked
  for.
- `test slabs`, `test pipefull` and `load all` lose no memory.
- The speeds above again, five runs each, against today's kernel. The owner sees the numbers before
  anything goes into the repository.
- `make test` and `make smoke-ami` pass.

## Consequences

- This replaces point 1 of ADR-0024. Its other points stay.
- In `/proc/slabinfo` the eight rows `dblk_…` go, and six rows `databuf_…` come.
- When the second allocation finds no memory, `allocb` gives the first one back and returns NULL, as
  the manual page says.

## Alternatives

- **Only count.** The row also counts the message blocks inside the data blocks. A few lines and no
  cost, but the structure stays wrong.
- **One piece for every size, message block first.** One allocation for each message, so no loss of
  speed. But in System V the bytes of a big message lie apart, and the messages would still be
  counted in eight rows.
- **Solaris's shape.** Data block and bytes in one piece, and each data block keeps a message block
  from the cache `mblk`. One allocation, and the row is right. It needs constructors and destructors
  in the slab allocator.
- **Leave it.** The row stays 0.

Unix before: message block and data block are System V's. The one piece for small messages is from
Release 4, as far as remembered.
