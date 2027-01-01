/*
 * include/kappara/fs/buf.h -- block-IO buffer cache
 *
 * The fs-agnostic byte cache that sits between filesystems and
 * block-device drivers.  Filesystems call bread(dev, blkno) to
 * read a block; the cache either hands back an in-memory copy or
 * blocks while the driver pulls it from the disk.  bwrite(buf)
 * commits a dirty buffer; bdwrite(buf) marks it for delayed
 * write-back: it is written when its place is needed (no bdflush yet).
 *
 * Phase S1.  SVR4 buffer-cache shape with the standard verbs;
 * implementation in uts/os/io/buf.c.
 *
 * Memory model:
 *   - A fixed pool of BUF_POOL_SIZE struct buf headers.
 *   - Each buf owns BUF_BLOCK_SIZE bytes of data.
 *   - Lookup via hash on (dev, blkno).
 *   - Eviction: pick the head of the LRU free list.
 *
 * Concurrency:
 *   - The pool + hash + LRU are protected by buf_lock (a single
 *     global spinlock for now).  Per-bucket locks would help under
 *     a real multi-process workload but aren't needed yet.
 *   - A buf marked B_BUSY is owned by the caller; concurrent
 *     getblk() on the same (dev, blkno) sleeps until the owner
 *     calls brelse().
 *
 * Flags:
 *   B_READ     I/O direction: read into b_data on miss.
 *   B_WRITE    I/O direction: write b_data out on commit.
 *   B_DONE     I/O completed (successfully or otherwise).
 *   B_ERROR    I/O failed.
 *   B_BUSY     Buffer is checked out; another getblk() must wait.
 *   B_DELWRI   Delayed write -- dirty, written when it is evicted.
 *   B_VALID    Data in b_data reflects the on-disk content.
 */
#ifndef KAPPARA_BUF_H
#define KAPPARA_BUF_H

#include <stdint.h>

#include "kappara/io/cdevsw.h"
#include "kappara/proc/sched.h"
#include "kappara/core/spinlock.h"

/* A slot is one block, which is also one page: the disk writes to and reads from
 * one piece of physical memory. */
#define BUF_BLOCK_SIZE	4096
#define BUF_POOL_SIZE	64		/* total cache slots          */
#define BUF_HASH_BUCKETS 16

#define B_READ		0x0001	/* direction: device -> b_addr  */
#define B_WRITE		0x0002	/* direction: b_addr -> device  */
#define B_DONE		0x0004	/* I/O completed (any outcome)  */
#define B_ERROR		0x0008	/* B_DONE + transfer failed     */
#define B_BUSY		0x0010	/* owned by a thread, in flight */
#define B_DELWRI	0x0020	/* dirty, deferred write-back   */
#define B_VALID		0x0040	/* b_addr reflects on-disk data */
#define B_ASYNC		0x0080	/* don't wait -- iodone brelses */

struct buf {
	dev_t      b_dev;
	uint64_t   b_blkno;
	uint32_t   b_bcount;	/* bytes the driver should transfer */
	uint32_t   b_resid;	/* bytes NOT transferred (error only) */
	uint32_t   b_flags;
	int        b_error;	/* errno-ish code when B_ERROR is set */
	unsigned long b_uses;	/* so often somebody asked for this block since it is here */
	void      *b_addr;	/* read INTO / write FROM this buffer */
	void      *b_data;	/* owned cache page (alias of b_addr
				 * for buffer-cache flow) */
	void     (*b_iodone)(struct buf *);
	void      *b_private;

	/* LRU + hash linkage */
	struct buf *lru_prev;
	struct buf *lru_next;
	struct buf *hash_next;

	struct wait_queue wait;	/* sleepers waiting for B_BUSY clear   */
};

/* Initialise the buffer cache.  Allocates the pool of buf headers
 * + a page for each.  Called once from kmain, after
 * pmm_init but before any fs touches it. */
void buf_init(void);

/* Find (or allocate) the buf for (dev, blkno).  On return the buf
 * is marked B_BUSY -- caller owns it until brelse().  If the
 * cache had to evict a dirty buffer to make room, that buffer is
 * written back synchronously first. */
struct buf *getblk(dev_t dev, uint64_t blkno);

/* Release a buf back to the LRU free list.  Wakes any thread
 * sleeping on it. */
void brelse(struct buf *bp);

/* Blocking read: getblk + (if !B_VALID) driver read.  Returns the
 * busy buf, or NULL on driver error. */
struct buf *bread(dev_t dev, uint64_t blkno);

/* Synchronous write: pushes b_addr to the device, marks B_VALID,
 * clears B_DELWRI.  Returns 0 on success, -1 on driver error. */
int  bwrite(struct buf *bp);

/* Delayed write: mark B_DELWRI; written when it is evicted.  Cheap. */
void bdwrite(struct buf *bp);

/* Everything written to this disk so far is there before anything that is written from now
 * on, also what bdwrite has put off.  Returns 0 or -1.  A disk may otherwise keep writes for a
 * while and take them in another order (ADR-0035). */
int  bflush(dev_t dev);

/* Optional callback: hint that this buf is unlikely to be reused
 * soon.  Just brelse for now -- the LRU does the work. */
void bawrite(struct buf *bp);

/* Driver-side completion call.  Sets B_DONE (and B_ERROR if the
 * transfer failed -- which the driver signals by storing
 * b_resid > 0 + setting b_error), wakes anyone waiting, and runs
 * b_iodone.  Sync drivers call this from inside d_strategy before
 * returning; async drivers call it from the completion IRQ. */
void biodone(struct buf *bp);

/* Wait until B_DONE is set.  Sync drivers complete inside
 * d_strategy so this is usually a no-op; the call exists for the
 * async path. */
int  biowait(struct buf *bp);

/* Diagnostic: dump cache stats via kprintf. */
void buf_stats(void);

/* How many blocks the disk `dev` has read and written since the start, for
 * /proc/mounts.  A block that the cache still had is not among them. */
void buf_io_counts(dev_t dev, unsigned long *reads, unsigned long *writes);

/* The same of all disks together, as `sar -b` of System V counts it: lread, the blocks that bread was
 * asked for; bread, those of them that came from a disk; bwrite, the blocks written to a disk. */
void buf_counts(unsigned long *asked, unsigned long *reads, unsigned long *writes);

/* Buffer number i, only to look at it, for /proc/buf.  NULL: there is none. */
const struct buf *buf_nth(unsigned i);

/* The record of what read() and write() did with files, for /proc/bio (ADR-0062).  A look ends it and begins a new one.
 * When it is full, and before the first look, `on` is 0 and nothing is written down.  vfs.c notes the calls, and buf.c
 * what was asked of the buffers for them. */
struct file_ops;
struct inode;
struct vfs;

enum bio_fn { BIO_BREAD, BIO_BWRITE, BIO_BFLUSH };

struct bio_block {		/* one of these three functions was called */
	uint64_t    blkno;	/* for this block; bflush has none */
	const char *kind;	/* what that is for, or NULL: it is one of the file's own */
	dev_t       dev;
	uint32_t    took;	/* microseconds in the driver */
	uint8_t     fn, driver;	/* enum bio_fn, and whether the driver was called */
	uint8_t     buf, call;	/* the numbers of the buffer and of the call */
};

struct bio_call {		/* a read() or a write() */
	char     who[32];	/* the thread's name: its program can be over before somebody looks */
	char     path[64];
	const struct file_ops *ops;
	const struct vfs      *vfsp;	/* the file system that the file is in, or NULL */
	struct inode          *ino;	/* only until the call returns */
	uint64_t pos, len;
	long     result;
	int      tid, fd;
	unsigned more;		/* so many blocks had no room in the record */
	uint8_t  writes, open;	/* it is a write(); it has not returned */
};

#define BIO_CALLS	32
#define BIO_BLOCKS	64

extern struct bio_record {
	int      on;
	unsigned calls, blocks;
	unsigned open;		/* so many of the calls have not returned */
	int64_t  since;		/* when it began (clock_up), or 0: there was no look yet */
	struct bio_call  call[BIO_CALLS];
	struct bio_block block[BIO_BLOCKS];
} bio;

void bio_begin(void);

/* The call of this thread that has not returned, or NULL. */
struct bio_call *bio_call_of(const struct kthread *t);

/* In-memory test block device + selftest harness.  bram_init
 * registers BDEV_MAJ_RAM minor 0 backed by a buffer in
 * memory; buf_selftest exercises the cache through it. */
void bram_init    (void);
void buf_selftest (void);

#endif
