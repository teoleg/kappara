---
id: ADR-0024
title: "STREAMS takes its memory from caches of its own, a message is one object, and a slab that is not needed goes back"
status: accepted
date: 2026-12-27
paths:
  - "uts/os/core/kmem.c"
  - "include/kappara/core/kmem.h"
  - "uts/os/io/streams.c"
  - "uts/os/io/stream_head.c"
  - "include/kappara/io/streams.h"
  - "uts/os/net/tcp.c"
---

# ADR-0024: STREAMS takes its memory from caches of its own, a message is one object, and a slab that is not needed goes back

## Context

- The kernel's allocator (`uts/os/core/kmem.c`) cuts a 4 KB page, a slab, into objects of one size,
  and keeps a cache for each kind of object. STREAMS has three caches of its own: `mblk`, `dblk`
  and `queue`. Everything else comes from eight general sizes, 16 to 2048 bytes (`kmalloc`).
- **Measured** on a copy outside the repository, with counters in the allocator: the kernel of
  `733feae` in QEMU, `load net` for 10 seconds.
  - A message is three allocations and three frees: the data block, the bytes, the message block.
    `allocb` has two places where it undoes the first steps because a later one found no memory.
  - Eight to nine of ten messages carry 16 bytes or less. They are the small headers that the
    protocols put in front of data. For each the kernel fetches 24, 16 and 56 bytes from three
    caches.
  - The test made 7.7 million allocations and as many frees for 298,000 packets on the loopback:
    26 allocations for each packet.
  - To find a slab with room, the allocator walks a cache's list from the start, past every full
    slab. With 13 connections at once it passed 83 full slabs for each 1 KB buffer: 4.9 million
    slabs read for 59,000 allocations.
  - A slab never goes back to the page allocator. Before the test with 13 connections the caches
    held 22 slabs, 88 KB. After it they held 236 slabs, 944 KB, with the same objects in use. The
    1 KB class alone kept 712 KB for 10 objects.
  - The `queue` cache was made and never used. Queues (104 bytes) come from `size-128`, stream
    heads (152) from `size-256`, TCP's connection blocks (264) from `size-512`; the test opened
    about 20,000 streams. `/proc/slabinfo` cannot say how many streams, queues or connections
    there are, so neither a person nor a test can count them. The faults of ADR-0023 are of the
    kind that such a count finds.
  - The two queues of a pair are two allocations, tied by a pointer. The header says of it:
    "pending later cleanup".
  - A TCP segment with 1 KB of data is 1064 bytes long and takes the 2048 class: one to a page.
- **Tried** on a second copy outside the repository: one object for a message (point 1) and the
  ordered list (point 4). `test all` passes 24 of 24 there, and `load all` says all ok.
  - The same traffic needs 55 % fewer allocations: 3.2 million in place of 7.1 million.
  - QEMU, 13 connections at once: 7.6 MB/s in place of 5.4, and 9,200 connections made and ended
    in a second in place of 6,900.
  - The iPhone app's emulator, on the same PC: 5.15 MB/s in place of 4.95, and 6,460 connections a
    second in place of 6,290. Single runs differ by 0.3 MB/s, so this is a small gain at best.
  - Why the two differ: every call to the allocator takes a lock that turns interrupts off and on
    again. QEMU makes that expensive, the app's emulator does not. Real ARM hardware was not
    measured.
  - A first try with only a pointer to the last slab that had room still passed 32 full slabs for
    each 1 KB buffer. The ordered list passed none. Neither changed the speed in the emulators.
  - With one connection the speed is 9.1 MB/s in every run, before and after, in both emulators.
    Something other than the processor sets it. Not looked into here.
- Where the answers come from:
  - The slab allocator is from SunOS 5.4 (Bonwick, 1994). A cache there keeps its slabs in order,
    the full ones first and the wholly free ones last, and gives free slabs back when the system
    runs low on memory. The paper could not be read here; the order of the list is written down
    from memory.
  - Solaris gives STREAMS caches of its own. Read in the illumos source (`uts/common/io/stream.c`,
    `uts/common/os/strsubr.c`): the caches `streams_dblk_16`, `streams_dblk_80` and so on hold a
    data block and its bytes as one object, and each data block keeps one message block with it,
    so `allocb` is one allocation. `streams_mblk` serves `dupb`. `stream_head_cache` holds stream
    heads. `queue_cache` holds a pair: "read queue - must be first", "write queue - must be
    second".
  - System V has the two queues of a pair side by side, the read queue first: `WR(q)` is `q + 1`.
    kappara's header says so. Not read in a System V source here.

## Decision

1. **A message is one object.** `allocb` takes the data block, the first message block and the
   bytes in one piece, from a cache for its size: `dblk_16`, `dblk_64`, `dblk_128`, `dblk_256`,
   `dblk_496`, `dblk_1272`, `dblk_1944`, `dblk_2048`. The sizes are picked so that 42, 28, 19, 12,
   7, 3, 2 and 1 objects fill a slab. `dupb` takes a message block from `mblk`, as today. `freeb`
   gives the object back when the last message block that points to it is freed. The largest
   message stays 2048 bytes.
   *Replaced by [ADR-0039](0039-a-message-block-comes-first.md) on 2026-12-30: the message block comes
   first, as in System V, and the bytes of a message with more than 64 lie apart.*
2. **A queue pair is one object** from the `queue` cache: the read queue first, the write queue
   behind it. `WR`, `RD` and `OTHERQ` find the other queue by its place, with a flag `QREADR` in
   the read queue, as Solaris has them. The pointer `q_link` goes.
3. **A stream head comes from a cache `stream_head`, a TCP connection block from `tcp_tcb`.**
4. **A cache keeps its slabs in order**: the full ones, then those with room, the wholly free ones
   last, and a pointer to the first with room. No allocation walks the list.
5. **A slab that was not needed for 15 seconds goes back to the page allocator.** A kernel thread
   looks every 15 seconds. In each cache it gives back as many wholly free slabs as were free the
   whole time since it looked last.
6. This is built after ADR-0023, which makes the one place where a queue pair is made and freed.

Done means, measured:

- A self-test in `test all`: 200 pipes, 200 streams with a module pushed, and 200 TCP connections
  to itself that carry data, are opened and closed. When they have ended, `/proc/slabinfo` shows
  the same number in use as before for `queue`, `stream_head`, `tcp_tcb`, `mblk` and every `dblk_`
  cache.
- `load net -j 13`, then 40 seconds of rest: the caches hold at most 16 slabs more than before the
  test.
- In `load net -j 13` no allocation passes a full slab, counted once on a copy with a counter.
- `load net -j 13 -t 4` in QEMU carries 7 MB/s or more. In the app's emulator it is not slower
  than today.
- `make test` passes whole.

*Point 2 was built first, on 2026-12-27: the owner had seen the row `queue` at 0 all through a
load test and asked for it in version 0.20 of the app.  Measured in QEMU with 4 CPUs: at the
prompt the row shows 39 pairs in use, and 39 again after `load all -t 4`, during which the cache
grew to 84 pairs.  `size-128`, where the queues came from, has no object in use.*

*The rest was built on 2026-12-29.  Measured against the kernel before it, on a PC with 4 CPUs:*

- *`load net -j 13 -t 4` in QEMU: 18 MB/s in place of 10.  In the app's emulator: 10.9 in place of
  10.3, the mean of four runs each.*
- *The caches held 40 slabs before that test, 474 at its end, and 36 after 40 seconds of rest.*
- *On a copy with counters `load net -j 13 -t 10` made 2.8 million allocations.  None passed a full
  slab, nothing was written after it was freed, and nothing was freed twice.*
- *The self-test is `test slabs`.  It also sends pings to two streams at one time, because nothing
  else uses `dupb`.*
- *A TCP connection block has 312 bytes today and a queue pair 192, so 13 and 21 fill a slab.*
- *`/proc/meminfo` counts all caches now.  Before, it left out those of STREAMS.*
- *Point 2 had made the self-test `push` of ADR-0023 blind.  It wrote letters into the memory of a
  freed queue, and that memory had become the queues' own.  Now it looks whether a queue that waits
  behind the freed one gets its turn.*

## Consequences

- An allocation of a message is one call, and nothing has to be undone when memory is missing.
- `/proc/slabinfo` names what STREAMS holds: messages by size, queue pairs, stream heads, TCP
  connections. A test can count them, and a leak shows as a number that does not come back.
- A 1 KB segment takes a third of a page in place of a whole one. A TCP block takes 264 bytes in
  place of 512, a queue pair 208 in place of 256, a stream head 152 in place of 256.
- Memory that a burst of traffic took comes back after 15 to 30 seconds.
- The gain in speed on the phone is small. The count of calls, the memory and what can be seen are
  the reasons for this decision.
- The table has 20 rows in place of 11. The row `dblk` goes, and `mblk` counts only the message
  blocks that `dupb` made. The app's dashboard reads 16 rows and has to follow.
- 52 places use `WR`, `RD` or `OTHERQ`. Each is read once, to see that it asks for the queue it
  means.
- Not in this decision:
  - Constructors, which keep an object ready between two uses (SunOS 5.4).
  - Counters of allocations and of failures for each cache.
  - The one lock for all caches. Only the first CPU runs kernel code.
  - The state that `ldterm`, UDP and other modules keep for a stream. It stays in the general
    sizes.
  - A largest message of more than 2048 bytes.

## Alternatives

- **Constructors, as SunOS 5.4 and Solaris have them.** The data block keeps a message block from
  the `mblk` cache with it between uses. The allocator gets constructors and destructors, and
  `freeb` a rule for which message block stays with the data block after a `dupb`. The same one
  allocation, with more code.
- **Only the order of the list and the giving back (points 4 and 5).** Nothing changes in STREAMS.
  The three allocations for a message stay.
- **Data block and bytes as one object, the message block apart.** Two allocations in place of
  three.
- **A store of free objects for each CPU (Solaris, 2001).** It spares the shared lock. Interrupt
  routines allocate too, so interrupts are still turned off and on for each call, and that is what
  costs here.
- **Leave it.** It works today. The costs are the ones in the context.
