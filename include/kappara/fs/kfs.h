/*
 * include/kappara/fs/kfs.h -- "kappara file system" v3 (ADR-0003)
 *
 * On the disk, in blocks of 4 KB:
 *
 *   block 0   superblock: how many blocks, and where the other parts are
 *             bitmap: one bit per block, 1 = in use; a block of it covers 128 MB
 *             inode table: 128 bytes per file or directory
 *             everything else is data
 *
 * An inode has the size and up to 12 extents, runs of blocks that lie side by side.
 * A directory is a file of 32-byte entries: the number of an inode and a name.
 * Inode 1 is the top directory; number 0 means that an entry is free.
 *
 * Only the first 512 bytes of block 0 belong to v3.  That is one sector, which a disk
 * writes whole or not at all, and so a v2 disk becomes a v3 disk in one step: see
 * kfs_convert() in uts/os/fs/kfs.c.
 *
 * What is written first
 * ---------------------
 * Something is written before anything points to it: data and bitmap, then the inode, then
 * the directory entry.  It goes away in the other order.  When kappara stops in between, blocks or an
 * inode are marked as used and nobody has them, and kfs_mount() takes them back.  Two files
 * never share a block.
 *
 * A disk may take writes in another order than it got them, except across a bflush()
 * (kappara/fs/buf.h).  There is one before an inode leads to new data, before a name leads
 * to a file, and before the blocks of a file that went away get into another one (ADR-0035).
 *
 * A file that gets another name has two for a moment.  The old one is marked then, with
 * KFS_LEAVES.  When kappara stops in between, the next kfs_mount() ends it: the marked name goes
 * when the file has the new one, and stays when it has not.
 */

#ifndef KAPPARA_KFS_H
#define KAPPARA_KFS_H

#include <stdint.h>

#include "kappara/fs/blkdev.h"

#define KFS_MAGIC	0x034b4653u	/* 'SFK\3' */
#define KFS_MAGIC_V2	0x024b4653u

#define KFS_EXTENTS	12
#define KFS_NAME_MAX	28		/* 27 letters and a NUL */
#define KFS_ROOT_INO	1
#define KFS_INODES_MAX	(8 * BLK_SIZE)	/* one block has a bit for each */
#define KFS_BITMAP_MAX	512		/* blocks of bitmap: 64 GB */

struct kfs_super {
	uint32_t magic;
	uint32_t nblocks;
	uint32_t bitmap_start, bitmap_blocks;
	uint32_t inode_start,  inode_blocks;
};

enum { KFS_FREE = 0, KFS_FILE = 1, KFS_DIR = 2 };

struct kfs_extent {
	uint32_t start, count;		/* count 0: this one and the rest are not used */
};

struct kfs_inode {
	uint16_t type;
	uint16_t nlink;
	uint32_t unused;
	uint64_t size;
	struct kfs_extent extent[KFS_EXTENTS];
	uint32_t spare[4];
};
_Static_assert(sizeof(struct kfs_inode) == 128, "on the disk");
#define KFS_INODES_PER_BLOCK	(BLK_SIZE / sizeof(struct kfs_inode))

#define KFS_LEAVES	0x80000000u	/* in ino, beside the number: the file gets another name */
struct kfs_dirent {
	uint32_t ino;
	char     name[KFS_NAME_MAX];
};
_Static_assert(sizeof(struct kfs_dirent) == 32, "on the disk");
#define KFS_DIRENTS_PER_BLOCK	(BLK_SIZE / sizeof(struct kfs_dirent))

struct dentry;

/* A file for kfs_mkimage(). */
struct kfs_payload {
	const char *name;
	const void *data;
	uint32_t    size;
};

/* Is the disk empty: only zeros in its first 64 KB?  Nothing else may be formatted. */
int  kfs_is_blank(struct block_device *bd);

/* Format bd, whatever is on it, and put these files into its top directory. */
int  kfs_mkimage(struct block_device *bd,
		 const struct kfs_payload *payloads, unsigned n);

/* Show the files of bd under the mountpoint.  A v2 disk is converted first.  Returns -1
 * when bd has no kfs or a damaged one, and then nothing was written.  Also when not every name can
 * be shown, for want of memory or because a block cannot be read; no file was changed then. */
int  kfs_mount  (struct block_device *bd, struct dentry *mountpoint);

/* The directory `name` at the top of the mounted disk becomes `place`, another directory, and is not seen
 * under the mountpoint any more: /etc (ADR-0036).  It is made when it is not there.  What `place` has
 * already stays, and no file of the disk gets such a name.  -1: no room, or it is a file. */
int  kfs_show_as(struct dentry *mountpoint, const char *name, struct dentry *place);

/* The size and the free space in KB.  -1: bd is not mounted. */
int  kfs_space(struct block_device *bd, uint64_t *total, uint64_t *unused);

/* Call cb for each mounted disk until it returns other than 0.  For /proc/mounts. */
int  kfs_for_each_mount(int (*cb)(struct block_device *bd,
				  struct dentry *mountpoint,
				  void *arg),
			void *arg);

#endif
