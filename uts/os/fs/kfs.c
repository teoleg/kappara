/*
 * uts/os/fs/kfs.c -- the kappara filesystem, v3
 *
 * What is on the disk, and in which order it is written, is in include/kappara/fs/kfs.h.
 *
 *   blocks       kfs_grow() and kfs_shrink() give a file blocks and take them back.  A
 *                file that grows gets more than it needs, so that it stays in few pieces when
 *                two are written at the same time.  The last close gives the rest back.
 *   nodes        struct kfs_node is a file or directory in memory, with a copy of its inode.
 *   operations   regfile_fops and kfs_dir_fops are what the VFS calls.
 *   mounting     kfs_check() follows everything from the top directory and only reads.  A disk
 *                that makes no sense is not mounted.  After that kfs_repair() takes back
 *                what an interrupted change left behind, and show_all() makes the tree of names:
 *                all of them, or the disk is not mounted either.
 *   v2           kfs_convert() makes a v3 disk of a v2 disk.
 *
 * The VFS has no "look this name up": the whole tree of names is made when mounting.
 *
 * No locks: only the first CPU runs kernel code, nothing preempts it there, and the disk
 * drivers wait without sleeping.  A block is 4 KB, a quarter of a kernel stack, so blocks
 * are used in the buffer cache and never copied to the stack.
 */

#include <stddef.h>
#include <stdint.h>

#include "kappara/abi/syscall.h"	/* EXDEV */
#include "kappara/fs/blkdev.h"
#include "kappara/fs/buf.h"
#include "kappara/fs/kfs.h"
#include "kappara/fs/vfs.h"
#include "kappara/core/kmem.h"
#include "kappara/core/pmm.h"
#include "kappara/core/printk.h"
#include "kappara/core/string.h"
#include "kappara/core/uaccess.h"

#define MAX_KFS_MOUNTS	4
#define BITS		(8u * BLK_SIZE)		/* in one block of the bitmap */
#define GROW_MIN	16			/* blocks that a growing file gets at once */

struct kfs_mnt {
	struct block_device *bd;		/* NULL: free */
	struct kfs_super     sb;
	uint32_t             nfree;
	uint32_t             low;		/* no block below this is free */
	uint32_t             next_ino;		/* where to look for a free inode */
	uint8_t             *bitmap[KFS_BITMAP_MAX];	/* the bitmap of the disk */
};

struct kfs_node {
	struct kfs_mnt   *m;
	uint32_t          ino;
	uint32_t          opens;
	struct kfs_inode  d;		/* as on the disk, or about to be */
	struct dentry    *dentry;	/* of a directory */
	struct kfs_node  *next;		/* directories still to do, when mounting */
	uint32_t          v2_block;	/* where it was, when converting */
};

static struct kfs_mnt kfs_mnts[MAX_KFS_MOUNTS];

static struct file_ops regfile_fops, kfs_dir_fops;

static uint32_t blocks_for(uint64_t bytes)
{
	return (uint32_t)((bytes + BLK_SIZE - 1) / BLK_SIZE);
}

static struct buf *get(struct kfs_mnt *m, uint32_t block)
{
	return bread(m->bd->bd_dev, block);
}

/* What was written so far is on the disk before anything that is written from now on. */
static int flush(struct kfs_mnt *m)
{
	return bflush(m->bd->bd_dev);
}

/* A block whose old contents do not matter: zeros. */
static struct buf *get_new(struct kfs_mnt *m, uint32_t block)
{
	struct buf *bp = getblk(m->bd->bd_dev, block);
	if (!bp) return NULL;
	kmemset(bp->b_data, 0, BLK_SIZE);
	bp->b_flags |= B_VALID;
	return bp;
}

/* ---- the bitmap ---------------------------------------------------- */

static int bit(uint8_t *const *map, uint32_t i)
{
	return map[i / BITS][i % BITS / 8] >> (i % 8) & 1;
}

static void put_bit(uint8_t **map, uint32_t i, int val)
{
	uint8_t *p = &map[i / BITS][i % BITS / 8];
	*p = (uint8_t)(val ? *p | 1u << (i % 8) : *p & ~(1u << (i % 8)));
}

/* Mark blocks as used or free, here and on the disk. */
static int mark(struct kfs_mnt *m, uint32_t start, uint32_t count, int used)
{
	for (uint32_t i = 0; i < count; i++) put_bit(m->bitmap, start + i, used);
	if (used) m->nfree -= count;
	else      m->nfree += count;
	if (!used && start < m->low) m->low = start;

	for (uint32_t i = start / BITS; i <= (start + count - 1) / BITS; i++) {
		struct buf *bp = getblk(m->bd->bd_dev, m->sb.bitmap_start + i);
		if (!bp) return -1;
		kmemcpy(bp->b_data, m->bitmap[i], BLK_SIZE);
		bp->b_flags |= B_VALID;
		if (bwrite(bp) < 0) return -1;
	}
	return 0;
}

/* How many blocks are free from this one on, at most `most`? */
static uint32_t run_at(struct kfs_mnt *m, uint32_t start, uint32_t most)
{
	uint32_t n = 0;
	while (n < most && start + n < m->sb.nblocks && !bit(m->bitmap, start + n)) n++;
	return n;
}

/* The first run of `want` free blocks, or else the longest.  Returns its length. */
static uint32_t find_run(struct kfs_mnt *m, uint32_t want, uint32_t *start)
{
	uint32_t longest = 0;
	int first = 1;
	for (uint32_t b = m->low; b < m->sb.nblocks; ) {
		if (b % 8 == 0 && m->bitmap[b / BITS][b % BITS / 8] == 0xff) { b += 8; continue; }
		uint32_t n = run_at(m, b, want);
		if (n && first) { m->low = b; first = 0; }
		if (n > longest) { longest = n; *start = b; }
		if (n == want) break;
		b += n + 1;
	}
	return longest;
}

/* ---- inodes and their blocks --------------------------------------- */

static uint32_t inode_block(struct kfs_mnt *m, uint32_t ino)
{
	return m->sb.inode_start + ino / (uint32_t)KFS_INODES_PER_BLOCK;
}

static int inode_read(struct kfs_mnt *m, uint32_t ino, struct kfs_inode *d)
{
	struct buf *bp = get(m, inode_block(m, ino));
	if (!bp) return -1;
	kmemcpy(d, (struct kfs_inode *)bp->b_data + ino % KFS_INODES_PER_BLOCK, sizeof(*d));
	brelse(bp);
	return 0;
}

static int inode_write(struct kfs_mnt *m, uint32_t ino, const struct kfs_inode *d)
{
	struct buf *bp = get(m, inode_block(m, ino));
	if (!bp) return -1;
	kmemcpy((struct kfs_inode *)bp->b_data + ino % KFS_INODES_PER_BLOCK, d, sizeof(*d));
	return bwrite(bp);
}

static uint32_t blocks_of(const struct kfs_inode *d)
{
	uint32_t n = 0;
	for (int i = 0; i < KFS_EXTENTS; i++) n += d->extent[i].count;
	return n;
}

/* Where on the disk is block i of this file?  0: it has no such block. */
static uint32_t block_at(const struct kfs_inode *d, uint64_t i)
{
	for (int e = 0; e < KFS_EXTENTS; e++) {
		if (i < d->extent[e].count) return d->extent[e].start + (uint32_t)i;
		i -= d->extent[e].count;
	}
	return 0;
}

/* Give a file at least `need` blocks.  Returns how many it has then; the caller writes
 * the inode when there is something in the blocks. */
static uint32_t kfs_grow(struct kfs_node *n, uint32_t need)
{
	struct kfs_mnt *m = n->m;
	uint32_t have = blocks_of(&n->d);
	while (have < need) {
		uint32_t want = have < GROW_MIN ? GROW_MIN : have, start = 0, got = 0;
		if (want > m->nfree / 8) want = m->nfree / 8;
		if (want < need - have || n->d.type == KFS_DIR) want = need - have;

		int e = 0;
		while (e < KFS_EXTENTS && n->d.extent[e].count) e++;
		if (e) {
			start = n->d.extent[e - 1].start + n->d.extent[e - 1].count;
			got   = run_at(m, start, want);
		}
		if (got) {
			e--;
		} else {
			if (e == KFS_EXTENTS || !(got = find_run(m, want, &start))) break;
			n->d.extent[e].start = start;
		}
		if (mark(m, start, got, 1) < 0) {
			mark(m, start, got, 0);
			break;
		}
		n->d.extent[e].count += got;
		have += got;
	}
	return have;
}

/* The file has `size` bytes, at most as many as before, and no more blocks than it needs for them. */
static int kfs_shrink(struct kfs_node *n, uint64_t size)
{
	const int shorter = size < n->d.size;
	uint32_t keep = blocks_for(size);
	struct kfs_extent old[KFS_EXTENTS];
	kmemcpy(old, n->d.extent, sizeof(old));
	n->d.size = size;
	for (int e = 0; e < KFS_EXTENTS; e++) {
		struct kfs_extent *x = &n->d.extent[e];
		if (x->count > keep) x->count = keep;
		keep -= x->count;
		if (!x->count) x->start = 0;
	}
	if (inode_write(n->m, n->ino, &n->d) < 0) return -1;
	/* Before others get what was in the file.  Blocks behind its end were nobody's: inode_ok(). */
	if (shorter && flush(n->m) < 0) return -1;
	for (int e = 0; e < KFS_EXTENTS; e++) {
		uint32_t left = n->d.extent[e].count;
		if (old[e].count > left)
			mark(n->m, old[e].start + left, old[e].count - left, 0);
	}
	return 0;
}

/* From the kernel's own memory.  copy_from_caller() asks the current thread whose memory it
 * is, and while /usr/bin is made there is no thread yet. */
static long copy_kernel(void *dst, const void *src, size_t n)
{
	kmemcpy(dst, src, n);
	return 0;
}

typedef long copy_fn(void *dst, const void *src, size_t n);

/* Write into a file, or zeros when src is NULL.  Returns how much was written, or -1. */
static long node_write(struct kfs_node *n, uint64_t pos, const void *src, size_t len,
		       copy_fn *copy)
{
	if (!len) return 0;
	uint64_t room = (uint64_t)kfs_grow(n, blocks_for(pos + len)) * BLK_SIZE;
	if (pos >= room) return -1;
	if (len > room - pos) len = (size_t)(room - pos);

	uint32_t filled = blocks_for(n->d.size);	/* in the others there is nothing yet */
	size_t done = 0;
	while (done < len) {
		uint64_t at  = pos + done;
		uint32_t i   = (uint32_t)(at / BLK_SIZE), from = (uint32_t)(at % BLK_SIZE);
		uint32_t blk = block_at(&n->d, i);
		size_t   k   = BLK_SIZE - from;
		if (k > len - done) k = len - done;

		struct buf *bp = i >= filled ? get_new(n->m, blk)
		               : k == BLK_SIZE ? getblk(n->m->bd->bd_dev, blk) : get(n->m, blk);
		if (!bp) break;
		uint8_t *to = (uint8_t *)bp->b_data + from;
		if (!src) {
			kmemset(to, 0, k);
		} else if (copy(to, (const uint8_t *)src + done, k) < 0) {
			bp->b_flags &= ~B_VALID;	/* part of it may be there */
			brelse(bp);
			break;
		}
		bp->b_flags |= B_VALID;
		if (bwrite(bp) < 0) break;
		done += k;
	}
	if (done && pos + done > n->d.size) {
		n->d.size = pos + done;
		if (flush(n->m) < 0 || inode_write(n->m, n->ino, &n->d) < 0) return -1;
	}
	return done ? (long)done : -1;
}

/* A new file or directory that no name leads to yet.  Returns NULL when there is no room. */
static struct kfs_node *node_new(struct kfs_mnt *m, int type)
{
	struct kfs_node *n = kmalloc(sizeof(*n));
	if (!n) return NULL;
	kmemset(n, 0, sizeof(*n));
	n->m       = m;
	n->d.type  = (uint16_t)type;
	n->d.nlink = 1;

	uint32_t count = m->sb.inode_blocks * (uint32_t)KFS_INODES_PER_BLOCK;
	for (uint32_t tried = 0; tried < count; tried++) {
		uint32_t ino = (m->next_ino + tried) % count;
		struct kfs_inode d;
		if (ino < KFS_ROOT_INO) continue;
		if (inode_read(m, ino, &d) < 0) break;
		if (d.type != KFS_FREE) continue;
		if (inode_write(m, ino, &n->d) < 0) break;
		n->ino      = ino;
		m->next_ino = ino + 1;
		return n;
	}
	kfree(n);
	return NULL;
}

/* The file is gone from the directory and nobody has it open. */
static void node_remove(struct kfs_node *n)
{
	n->d.type = KFS_FREE;
	kfs_shrink(n, 0);
	if (n->ino < n->m->next_ino) n->m->next_ino = n->ino;
}

/* ---- directories --------------------------------------------------- */

static int same_name(const char *a, const char *b)
{
	while (*a && *a == *b) a++, b++;
	return *a == *b;
}

/* Find a name, or with name "" a free place.  Returns its buffer, for the caller to release or
 * write, and which entry it is. */
static struct buf *dir_find(struct kfs_node *dir, const char *name, unsigned *which)
{
	for (uint32_t i = 0; i < blocks_for(dir->d.size); i++) {
		struct buf *bp = get(dir->m, block_at(&dir->d, i));
		if (!bp) return NULL;
		const struct kfs_dirent *e = bp->b_data;
		for (unsigned k = 0; k < KFS_DIRENTS_PER_BLOCK; k++)
			if (*name ? e[k].ino && same_name(e[k].name, name) : !e[k].ino) {
				*which = k;
				return bp;
			}
		brelse(bp);
	}
	return NULL;
}

static int dir_add(struct kfs_node *dir, const char *name, uint32_t ino)
{
	unsigned k;
	struct buf *bp = dir_find(dir, "", &k);
	if (!bp) {
		if (node_write(dir, dir->d.size, NULL, BLK_SIZE, NULL) != BLK_SIZE
		 || !(bp = dir_find(dir, "", &k))) return -1;
	}
	if (flush(dir->m) < 0) {
		brelse(bp);
		return -1;
	}
	struct kfs_dirent *e = (struct kfs_dirent *)bp->b_data + k;
	kmemset(e, 0, sizeof(*e));
	e->ino = ino;
	for (int i = 0; name[i] && i < KFS_NAME_MAX - 1; i++) e->name[i] = name[i];
	return bwrite(bp);
}

static int dir_drop(struct kfs_node *dir, const char *name)
{
	unsigned k;
	struct buf *bp = dir_find(dir, name, &k);
	if (!bp) return -1;
	kmemset((struct kfs_dirent *)bp->b_data + k, 0, sizeof(struct kfs_dirent));
	return bwrite(bp);
}

/* A name that is there leads to this inode from now on. */
static int dir_set(struct kfs_node *dir, const char *name, uint32_t ino)
{
	unsigned k;
	struct buf *bp = flush(dir->m) < 0 ? NULL : dir_find(dir, name, &k);
	if (!bp) return -1;
	((struct kfs_dirent *)bp->b_data + k)->ino = ino;
	return bwrite(bp);
}

static int too_long(const char *name)
{
	if (kstrlen(name) < KFS_NAME_MAX) return 0;
	kprintf("kfs: a name can have %d letters\n", KFS_NAME_MAX - 1);
	return 1;
}

/* Show a node in the tree of names. */
static int show(struct kfs_node *dir, const char *name, struct kfs_node *n)
{
	char *copy = kmalloc(KFS_NAME_MAX);
	if (!copy) return -1;
	kmemset(copy, 0, KFS_NAME_MAX);
	for (int i = 0; name[i] && i < KFS_NAME_MAX - 1; i++) copy[i] = name[i];
	if (n->d.type == KFS_FILE) {
		if (vfs_mknod_regfile(dir->dentry, copy, &regfile_fops, n)) return 0;
	} else if ((n->dentry = vfs_mkdir(dir->dentry, copy))) {
		n->dentry->d_inode->i_fops    = &kfs_dir_fops;
		n->dentry->d_inode->i_private = n;
		return 0;
	}
	kfree(copy);
	return -1;
}

/* Is this name in use, on the disk or by somebody else?  /etc also has files of the kernel's own
 * (kfs_show_as). */
static int taken(struct kfs_node *dir, const char *name)
{
	struct dentry *c = dir->dentry->d_child;
	while (c && !same_name(c->d_name, name)) c = c->d_sibling;
	unsigned k;
	struct buf *bp = c ? NULL : dir_find(dir, name, &k);
	if (bp) brelse(bp);
	return c || bp;
}

static int dir_make(struct inode *parent, const char *name, int type)
{
	struct kfs_node *dir = parent->i_private;
	if (!dir || too_long(name) || taken(dir, name)) return -1;
	struct kfs_node *n = node_new(dir->m, type);
	if (!n) {
		kprintf("kfs: no room for another file\n");
		return -1;
	}
	if (dir_add(dir, name, n->ino) == 0) {
		if (show(dir, name, n) == 0) return 0;
		dir_drop(dir, name);
	} else {
		kprintf("kfs: the disk is full\n");
	}
	node_remove(n);
	kfree(n);
	return -1;
}

static int kfs_dir_creat(struct inode *dir, const char *name)
{
	return dir_make(dir, name, KFS_FILE);
}

static int kfs_dir_mkdir(struct inode *dir, const char *name)
{
	return dir_make(dir, name, KFS_DIR);
}

/* The file or directory with this name, or NULL. */
static struct dentry *dir_has(const struct kfs_node *dir, const char *name)
{
	struct dentry *c = dir->dentry->d_child;
	while (c && !same_name(c->d_name, name)) c = c->d_sibling;
	return c && (c->d_inode->i_fops == &regfile_fops || c->d_inode->i_fops == &kfs_dir_fops)
	     ? c : NULL;
}

/* Take a name away.  The file itself goes when nobody has it open: node_inactive(). */
static int dir_remove(struct inode *parent, const char *name, int type)
{
	struct kfs_node *dir = parent->i_private;
	struct dentry *c = dir ? dir_has(dir, name) : NULL;
	if (!c) return -1;
	struct kfs_node *n = c->d_inode->i_private;
	if (n->d.type != type || c->d_child) return -1;
	if (dir_drop(dir, name) < 0) return -1;
	n->d.nlink = 0;
	return 0;
}

/*
 * Another name for a file or a directory, also in another directory of the same disk.  What has that
 * name already goes: a file for a file, an empty directory for a directory.
 *
 * The old name is marked, then the new one leads to the file, then the old one goes.  So the file
 * always has a name, and the next start can end what was begun (kappara/fs/kfs.h).
 */
static int kfs_dir_rename(struct inode *from, const char *name, struct inode *to, const char *as)
{
	struct kfs_node *a = from->i_private, *b = to->i_private;
	if (!a || !b || too_long(as)) return -1;
	if (a->m != b->m) return -EXDEV;
	struct dentry *c = dir_has(a, name), *there = dir_has(b, as);
	if (!c || (!there && taken(b, as))) return -1;
	struct kfs_node *n = c->d_inode->i_private, *old = there ? there->d_inode->i_private : NULL;
	if (old && (old->d.type != n->d.type || there->d_child)) return -1;

	if (dir_set(a, name, n->ino | KFS_LEAVES) < 0) return -1;
	if ((old ? dir_set(b, as, n->ino) : dir_add(b, as, n->ino)) < 0) {
		dir_set(a, name, n->ino);
		return -1;
	}
	if (flush(a->m) == 0) dir_drop(a, name);	/* if not, the next start does it */
	if (old) old->d.nlink = 0;
	return 0;
}

static int kfs_dir_unlink(struct inode *dir, const char *name)
{
	return dir_remove(dir, name, KFS_FILE);
}

static int kfs_dir_rmdir(struct inode *dir, const char *name)
{
	return dir_remove(dir, name, KFS_DIR);
}

/* BSD's VOP_BMAP, of a file and of a directory. */
static int node_bmap(struct inode *ino, uint64_t lbn, uint64_t *bn, uint64_t *run)
{
	const struct kfs_node *n = ino->i_private;
	for (int e = 0; n && e < KFS_EXTENTS; e++) {
		const struct kfs_extent *x = &n->d.extent[e];
		if (lbn < x->count) {
			if (bn)  *bn  = x->start + lbn;
			if (run) *run = x->count - lbn - 1;
			return 0;
		}
		lbn -= x->count;
	}
	return -1;
}

/* System V's VOP_GETATTR, of a file and of a directory. */
static int node_getattr(struct inode *ino, struct vattr *vap)
{
	const struct kfs_node *n = ino->i_private;
	if (!n) return -1;
	vap->va_nodeid = n->ino;
	vap->va_size   = n->d.size;
	return 0;
}

/* SVR4 vop_inactive: the last reference is gone. */
static void node_inactive(struct inode *ino)
{
	struct kfs_node *n = ino->i_private;
	ino->i_private = NULL;
	if (!n) return;
	if (!n->d.nlink) node_remove(n);
	kfree(n);
}

static struct file_ops kfs_dir_fops = {
	.creat    = kfs_dir_creat,
	.mkdir    = kfs_dir_mkdir,
	.unlink   = kfs_dir_unlink,
	.rmdir    = kfs_dir_rmdir,
	.rename   = kfs_dir_rename,
	.bmap     = node_bmap,
	.getattr  = node_getattr,
	.inactive = node_inactive,
};

/* ---- files --------------------------------------------------------- */

struct regfile_cursor {
	struct kfs_node *n;
	uint64_t         pos;
};

static int regfile_open(struct file *f)
{
	struct kfs_node *n = f->f_inode->i_private;
	struct regfile_cursor *c = kmalloc(sizeof(*c));
	if (!c) return -1;
	c->n   = n;
	c->pos = 0;
	if (f->f_flags & O_TRUNC && blocks_of(&n->d) && kfs_shrink(n, 0) < 0) {
		kfree(c);
		return -1;
	}
	n->opens++;
	f->f_private = c;
	return 0;
}

static int regfile_close(struct file *f)
{
	struct regfile_cursor *c = f->f_private;
	if (!c) return 0;
	struct kfs_node *n = c->n;
	if (--n->opens == 0 && blocks_of(&n->d) > blocks_for(n->d.size))
		kfs_shrink(n, n->d.size);
	kfree(c);
	f->f_private = NULL;
	return 0;
}

static long regfile_read(struct file *f, void *buf, size_t len)
{
	struct regfile_cursor *c = f->f_private;
	struct kfs_node *n = c->n;
	if (c->pos >= n->d.size) return 0;
	if (len > n->d.size - c->pos) len = (size_t)(n->d.size - c->pos);

	size_t done = 0;
	while (done < len) {
		uint32_t from = (uint32_t)(c->pos % BLK_SIZE);
		size_t   k    = BLK_SIZE - from;
		if (k > len - done) k = len - done;
		struct buf *bp = get(n->m, block_at(&n->d, c->pos / BLK_SIZE));
		if (!bp) break;
		long bad = copy_to_caller((uint8_t *)buf + done, (uint8_t *)bp->b_data + from, k);
		brelse(bp);
		if (bad) break;
		done   += k;
		c->pos += k;
	}
	return done || !len ? (long)done : -1;
}

static long regfile_write(struct file *f, const void *buf, size_t len)
{
	struct regfile_cursor *c = f->f_private;
	struct kfs_node *n = c->n;
	uint64_t most = (uint64_t)n->m->sb.nblocks * BLK_SIZE;
	if (!len) return 0;
	if (c->pos >= most) return -1;
	if (len > most - c->pos) len = (size_t)(most - c->pos);
	if (c->pos > n->d.size) {
		/* The program went past the end: zeros in between, if there is room. */
		if (blocks_for(c->pos) > blocks_of(&n->d) + n->m->nfree) return -1;
		while (c->pos > n->d.size)
			if (node_write(n, n->d.size, NULL,
			               (size_t)(c->pos - n->d.size), NULL) < 0) return -1;
	}
	long k = node_write(n, c->pos, buf, len, copy_from_caller);
	if (k > 0) c->pos += (uint64_t)k;
	return k;
}

static long regfile_seek(struct file *f, long offset, int whence)
{
	struct regfile_cursor *c = f->f_private;
	long from = whence == 0 ? 0 : whence == 1 ? (long)c->pos : (long)c->n->d.size;
	long to;
	if (whence < 0 || whence > 2 || __builtin_add_overflow(from, offset, &to) || to < 0)
		return -1;
	c->pos = (uint64_t)to;
	return to;
}

static struct file_ops regfile_fops = {
	.open     = regfile_open,
	.close    = regfile_close,
	.read     = regfile_read,
	.write    = regfile_write,
	.seek     = regfile_seek,
	.bmap     = node_bmap,
	.getattr  = node_getattr,
	.inactive = node_inactive,
};

/* ---- formatting ---------------------------------------------------- */

static void mnt_free(struct kfs_mnt *m)
{
	for (int i = 0; i < KFS_BITMAP_MAX; i++)
		if (m->bitmap[i]) pmm_free(m->bitmap[i]);
	kmemset(m, 0, sizeof(*m));
}

/* A place for a disk with this superblock, and an empty bitmap for it in memory. */
static struct kfs_mnt *mnt_new(struct block_device *bd, const struct kfs_super *sb)
{
	struct kfs_mnt *m = NULL;
	for (int i = 0; i < MAX_KFS_MOUNTS && !m; i++)
		if (!kfs_mnts[i].bd) m = &kfs_mnts[i];
	if (!m) return NULL;
	kmemset(m, 0, sizeof(*m));
	m->bd       = bd;
	m->sb       = *sb;
	m->nfree    = sb->nblocks;
	m->next_ino = KFS_ROOT_INO;
	for (uint32_t i = 0; i < sb->bitmap_blocks; i++) {
		if (!(m->bitmap[i] = pmm_alloc())) {
			kprintf("kfs: no memory for the bitmap\n");
			mnt_free(m);
			return NULL;
		}
		kmemset(m->bitmap[i], 0, BLK_SIZE);
	}
	return m;
}

/* In memory only: these blocks are used.  -1 when one is outside the disk or already used. */
static int claim(struct kfs_mnt *m, uint32_t start, uint32_t count)
{
	if (start >= m->sb.nblocks || count > m->sb.nblocks - start) return -1;
	for (uint32_t i = 0; i < count; i++) {
		if (bit(m->bitmap, start + i)) return -1;
		put_bit(m->bitmap, start + i, 1);
	}
	m->nfree -= count;
	return 0;
}

static int claim_tables(struct kfs_mnt *m)
{
	return claim(m, 0, 1) < 0
	    || claim(m, m->sb.bitmap_start, m->sb.bitmap_blocks) < 0
	    || claim(m, m->sb.inode_start, m->sb.inode_blocks) < 0 ? -1 : 0;
}

/* Bring the bitmap on the disk in line with the one in memory.  Returns how many blocks
 * of it were different, or -1. */
static int bitmap_sync(struct kfs_mnt *m)
{
	int changed = 0;
	for (uint32_t i = 0; i < m->sb.bitmap_blocks; i++) {
		struct buf *bp = get(m, m->sb.bitmap_start + i);
		if (!bp) return -1;
		if (!kmemcmp(bp->b_data, m->bitmap[i], BLK_SIZE)) {
			brelse(bp);
			continue;
		}
		kmemcpy(bp->b_data, m->bitmap[i], BLK_SIZE);
		if (bwrite(bp) < 0) return -1;
		changed++;
	}
	return changed;
}

/* Make an empty filesystem whose tables begin at this block.  Without the superblock,
 * so nobody sees it yet.  Returns its top directory. */
static struct kfs_node *format(struct block_device *bd, uint32_t at)
{
	struct kfs_super sb = { .magic = KFS_MAGIC, .nblocks = bd->bd_nblocks };
	if (sb.nblocks > KFS_BITMAP_MAX * BITS) sb.nblocks = KFS_BITMAP_MAX * BITS;
	uint32_t inodes = sb.nblocks / 2;	/* one for each 8 KB */
	if (inodes > KFS_INODES_MAX) inodes = KFS_INODES_MAX;
	sb.bitmap_start  = at;
	sb.bitmap_blocks = (sb.nblocks + BITS - 1) / BITS;
	sb.inode_start   = at + sb.bitmap_blocks;
	sb.inode_blocks  = (inodes + (uint32_t)KFS_INODES_PER_BLOCK - 1)
	                 / (uint32_t)KFS_INODES_PER_BLOCK;

	struct kfs_mnt *m = mnt_new(bd, &sb);
	if (!m) return NULL;
	if (claim_tables(m) < 0) goto bad;
	m->low = sb.inode_start + sb.inode_blocks;
	for (uint32_t i = 0; i < sb.inode_blocks; i++) {
		struct buf *bp = get_new(m, sb.inode_start + i);
		if (!bp || bwrite(bp) < 0) goto bad;
	}
	if (bitmap_sync(m) < 0) goto bad;
	struct kfs_node *root = node_new(m, KFS_DIR);
	if (root) return root;
bad:
	mnt_free(m);
	return NULL;
}

/* The last step: now it is a v3 disk.  The rest of the block stays as it is. */
static int write_super(struct kfs_mnt *m)
{
	struct buf *bp = flush(m) < 0 ? NULL : get(m, 0);
	if (!bp) return -1;
	kmemset(bp->b_data, 0, SECTOR_SIZE);
	kmemcpy(bp->b_data, &m->sb, sizeof(m->sb));
	return bwrite(bp);
}

/* A file with these contents.  Returns 0 or -1. */
static int add_file(struct kfs_node *dir, const char *name, const void *data, size_t size)
{
	struct kfs_node *n = node_new(dir->m, KFS_FILE);
	if (!n) return -1;
	int ok = (!size || node_write(n, 0, data, size, copy_kernel) == (long)size)
	      && kfs_shrink(n, size) == 0
	      && dir_add(dir, name, n->ino) == 0;
	if (!ok) node_remove(n);
	kfree(n);
	return ok ? 0 : -1;
}

int kfs_is_blank(struct block_device *bd)
{
	for (uint32_t i = 0; i < 16 && i < bd->bd_nblocks; i++) {
		struct buf *bp = bread(bd->bd_dev, i);
		if (!bp) return 0;	/* cannot tell */
		const uint64_t *p = bp->b_data;
		uint64_t any = 0;
		for (unsigned k = 0; k < BLK_SIZE / sizeof(*p); k++) any |= p[k];
		brelse(bp);
		if (any) return 0;
	}
	return 1;
}

int kfs_mkimage(struct block_device *bd, const struct kfs_payload *payloads, unsigned count)
{
	struct kfs_node *root = format(bd, 1);
	if (!root) {
		kprintf("kfs: cannot format %s\n", bd->bd_name);
		return -1;
	}
	for (unsigned i = 0; i < count; i++)
		if (add_file(root, payloads[i].name, payloads[i].data, payloads[i].size) < 0)
			kprintf("kfs: no room for %s, it is left out\n", payloads[i].name);
	int rc = write_super(root->m);
	mnt_free(root->m);
	kfree(root);
	return rc;
}

/* ---- v2 ------------------------------------------------------------ */

/* v2 had blocks of 512 bytes: superblock, bitmap, the top directory, and then runs of 64
 * blocks for files and single ones for directories.  Its bitmap was one block, so it never
 * used more than the first 2 MB.  A directory had 26 of these: */
struct v2_dirent {
	char     name[11];
	uint32_t start;			/* the top bit: a directory */
	uint32_t size;
} __attribute__((packed));

#define V2_BLOCKS	4096u
#define V2_ROOT		2u
#define V2_DIRENTS	26
#define V2_FILE_MAX	(64u * SECTOR_SIZE)
#define V2_DIR		0x80000000u
#define V2_END		(V2_BLOCKS * SECTOR_SIZE / BLK_SIZE)	/* in blocks of v3 */

static int v2_read(struct kfs_mnt *m, uint32_t block, void *to)
{
	struct buf *bp = get(m, block / (BLK_SIZE / SECTOR_SIZE));
	if (!bp) return -1;
	kmemcpy(to, (uint8_t *)bp->b_data + block % (BLK_SIZE / SECTOR_SIZE) * SECTOR_SIZE,
	        SECTOR_SIZE);
	brelse(bp);
	return 0;
}

static int v2_name_ok(const char *name)
{
	int n = 0;
	while (n < 11 && name[n] && name[n] != '/') n++;
	return n && n < 11 && !name[n];
}

/* Copy one v2 file.  `page` has room for a block. */
static int v2_file(struct kfs_node *dir, const struct v2_dirent *e, uint8_t *page)
{
	if (e->size > V2_FILE_MAX || e->start <= V2_ROOT
	 || e->start > V2_BLOCKS - V2_FILE_MAX / SECTOR_SIZE) return -1;
	struct kfs_node *n = node_new(dir->m, KFS_FILE);
	if (!n) return -1;
	int ok = 1;
	for (uint32_t at = 0; ok && at < e->size; ) {
		uint32_t k = 0;
		for (; ok && k < BLK_SIZE && at + k < e->size; k += SECTOR_SIZE)
			ok = v2_read(dir->m, e->start + (at + k) / SECTOR_SIZE, page + k) == 0;
		if (k > e->size - at) k = e->size - at;
		ok = ok && node_write(n, at, page, k, copy_kernel) == (long)k;
		at += k;
	}
	ok = ok && kfs_shrink(n, e->size) == 0 && dir_add(dir, e->name, n->ino) == 0;
	kfree(n);
	return ok ? 0 : -1;
}

/*
 * Make a v3 disk of a v2 disk, with all its files.
 *
 * The new filesystem is written behind the first 2 MB, where v2 has nothing.  Writing the
 * superblock is what turns it on.  When kappara stops before that, the disk is still the v2 disk
 * it was, and the next start begins again.
 */
static int kfs_convert(struct block_device *bd)
{
	if (bd->bd_nblocks < 2 * V2_END + 64) {
		kprintf("kfs: %s is too small for the new format\n", bd->bd_name);
		return -1;
	}
	struct kfs_node *root = format(bd, V2_END), *todo = root, *last = root;
	uint8_t *page = pmm_alloc(), *seen = pmm_alloc();
	unsigned files = 0, bad = !root || !page || !seen;
	if (!bad) {
		kmemset(seen, 0, PAGE_SIZE);
		root->v2_block = V2_ROOT;
	}
	while (todo) {
		struct kfs_node *dir = todo;
		struct v2_dirent e[V2_DIRENTS + 1];	/* the whole block */
		bad = bad || v2_read(dir->m, dir->v2_block, e) < 0;
		for (int i = 0; !bad && i < V2_DIRENTS; i++) {
			if (!e[i].name[0]) continue;
			if (!v2_name_ok(e[i].name)) { bad = 1; break; }
			files++;
			if (!(e[i].start & V2_DIR)) {
				bad = v2_file(dir, &e[i], page) < 0;
				continue;
			}
			uint32_t block = e[i].start & ~V2_DIR;
			struct kfs_node *sub = NULL;
			if (block > V2_ROOT && block < V2_BLOCKS && !bit(&seen, block))
				sub = node_new(dir->m, KFS_DIR);
			if (!sub) { bad = 1; break; }
			put_bit(&seen, block, 1);
			sub->v2_block = block;
			last = last->next = sub;
			bad = dir_add(dir, e[i].name, sub->ino) < 0;
		}
		todo = dir->next;
		if (dir != root) kfree(dir);
	}
	if (!bad) bad = write_super(root->m) < 0;
	if (root) {
		mnt_free(root->m);
		kfree(root);
	}
	if (page) pmm_free(page);
	if (seen) pmm_free(seen);
	kprintf(bad ? "kfs: the old files on %s cannot be converted\n"
	            : "kfs: %s has the new format now, with all its files (%u)\n",
	        bd->bd_name, files);
	return bad ? -1 : 0;
}

/* ---- mounting ------------------------------------------------------ */

static int dirent_ok(const struct kfs_dirent *e, uint32_t inodes)
{
	int n = 0;
	while (n < KFS_NAME_MAX && e->name[n] && e->name[n] != '/') n++;
	return (e->ino & ~KFS_LEAVES) < inodes && n && n < KFS_NAME_MAX && !e->name[n];
}

/* Does this inode make sense?  Claims its blocks, but not those behind its end. */
static int inode_ok(struct kfs_mnt *m, const struct kfs_inode *d)
{
	uint64_t need = d->size / BLK_SIZE + (d->size % BLK_SIZE != 0);
	if (d->type != KFS_FILE && d->type != KFS_DIR) return 0;
	if (d->type == KFS_DIR && d->size % BLK_SIZE) return 0;
	for (int e = 0; e < KFS_EXTENTS && need; e++) {
		uint32_t k = d->extent[e].count;
		if (!k) return 0;
		if (k > need) k = (uint32_t)need;
		if (claim(m, d->extent[e].start, k) < 0) return 0;
		need -= k;
	}
	return !need;
}

/* Follow everything from the top directory.  Only reads the disk.  Sets a bit in `seen` for each
 * inode that a name leads to, and fills the bitmap in memory.  `leaves` gets the inodes with a marked
 * name that goes, because the file has another one. */
static int kfs_check(struct kfs_mnt *m, uint8_t *seen, uint8_t *done, uint8_t *leaves)
{
	uint32_t inodes = m->sb.inode_blocks * (uint32_t)KFS_INODES_PER_BLOCK;
	put_bit(&seen, KFS_ROOT_INO, 1);
	for (int more = 1; more; ) {
		more = 0;
		for (uint32_t ino = KFS_ROOT_INO; ino < inodes; ino++) {
			struct kfs_inode d;
			if (!bit(&seen, ino) || bit(&done, ino)) continue;
			put_bit(&done, ino, 1);
			more = 1;
			if (inode_read(m, ino, &d) < 0) return -1;
			if (d.type == KFS_FREE && ino != KFS_ROOT_INO) continue;
			if (!inode_ok(m, &d) || (ino == KFS_ROOT_INO && d.type != KFS_DIR)) return -1;
			if (d.type != KFS_DIR) continue;
			for (uint32_t i = 0; i < blocks_for(d.size); i++) {
				struct buf *bp = get(m, block_at(&d, i));
				if (!bp) return -1;
				const struct kfs_dirent *e = bp->b_data;
				int ok = 1;
				for (unsigned k = 0; ok && k < KFS_DIRENTS_PER_BLOCK; k++) {
					if (!e[k].ino) continue;
					uint32_t to = e[k].ino & ~KFS_LEAVES;
					uint8_t *had = to == e[k].ino ? seen : leaves;
					ok = dirent_ok(&e[k], inodes) && !bit(&had, to);
					if (ok) put_bit(&had, to, 1);
				}
				brelse(bp);
				if (!ok) return -1;
			}
		}
		/* All names are followed.  A marked one that is the only one stays. */
		for (uint32_t ino = KFS_ROOT_INO; !more && ino < inodes; ino++) {
			if (!bit(&leaves, ino) || bit(&seen, ino)) continue;
			put_bit(&leaves, ino, 0);
			put_bit(&seen, ino, 1);
			more = 1;
		}
	}
	return 0;
}

/* Take back what a change that was interrupted has left: inodes without a name, and
 * blocks behind the end of a file. */
static int kfs_repair(struct kfs_mnt *m, uint8_t *seen)
{
	int fixed = 0;
	if (flush(m) < 0) return -1;	/* what was read so far has to stay as it is */
	for (uint32_t b = 0; b < m->sb.inode_blocks; b++) {
		struct buf *bp = get(m, m->sb.inode_start + b);
		if (!bp) return -1;
		struct kfs_inode *d = bp->b_data;
		int dirty = 0;
		for (unsigned i = 0; i < KFS_INODES_PER_BLOCK; i++, d++) {
			uint32_t ino = b * (uint32_t)KFS_INODES_PER_BLOCK + i;
			if (d->type == KFS_FREE) continue;
			if (!bit(&seen, ino)) {
				kmemset(d, 0, sizeof(*d));
				dirty++;
				continue;
			}
			uint32_t keep = blocks_for(d->size);
			if (blocks_of(d) == keep) continue;
			for (int e = 0; e < KFS_EXTENTS; e++) {
				if (d->extent[e].count > keep) d->extent[e].count = keep;
				keep -= d->extent[e].count;
				if (!d->extent[e].count) d->extent[e].start = 0;
			}
			dirty++;
		}
		fixed += dirty;
		if (!dirty) brelse(bp);
		else if (bwrite(bp) < 0) return -1;
	}
	int maps = bitmap_sync(m);
	if (maps < 0) return -1;
	if (fixed || maps)
		kprintf("kfs: took back the space of changes that were interrupted\n");
	return 0;
}

/* Make the tree of names, directory by directory.  Ends each change of a name that was interrupted.
 * Returns -1 when a name cannot be shown. */
static int show_all(struct kfs_node *root, uint8_t *leaves)
{
	struct kfs_node *last = root;
	for (struct kfs_node *dir = root; dir; dir = dir->next)
		for (uint32_t i = 0; i < blocks_for(dir->d.size); i++)
			for (unsigned k = 0; k < KFS_DIRENTS_PER_BLOCK; k++) {
				struct buf *bp = get(dir->m, block_at(&dir->d, i));
				if (!bp) return -1;
				struct kfs_dirent e = ((struct kfs_dirent *)bp->b_data)[k];
				brelse(bp);
				if (!e.ino) continue;
				uint32_t ino = e.ino & ~KFS_LEAVES;
				if (ino != e.ino) {
					if (bit(&leaves, ino)) {
						dir_drop(dir, e.name);
						continue;
					}
					dir_set(dir, e.name, ino);
				}
				struct kfs_node *n = kmalloc(sizeof(*n));
				if (!n) return -1;
				kmemset(n, 0, sizeof(*n));
				n->m   = dir->m;
				n->ino = ino;
				int read = inode_read(n->m, n->ino, &n->d);
				if (read == 0 && n->d.type == KFS_FREE) {
					dir_drop(dir, e.name);	/* its inode never reached the disk */
					kfree(n);
					continue;
				}
				n->d.nlink = 1;		/* this name */
				if (read < 0 || show(dir, e.name, n) < 0) {
					kfree(n);
					return -1;
				}
				if (n->d.type == KFS_DIR) last = last->next = n;
			}
	return 0;
}

static int super_ok(const struct kfs_super *sb, const struct block_device *bd)
{
	return sb->nblocks && sb->nblocks <= bd->bd_nblocks
	    && sb->nblocks <= KFS_BITMAP_MAX * BITS
	    && sb->bitmap_blocks == (sb->nblocks + BITS - 1) / BITS
	    && sb->inode_blocks
	    && sb->inode_blocks <= KFS_INODES_MAX / KFS_INODES_PER_BLOCK;
}

/* Show the files of bd under the mountpoint.  A v2 disk is converted first.  Returns -1
 * when bd has no kfs or a damaged one, and then nothing was written.  Also when not every name can
 * be shown, for want of memory or because a block cannot be read; no file was changed then. */
static int kfs_mount(struct vfs *vfsp, struct dentry *mountpoint, struct block_device *bd)
{
	struct kfs_super sb = { 0 };
	for (int i = 0; i < 2; i++) {
		struct buf *bp = bread(bd->bd_dev, 0);
		if (!bp) return -1;
		kmemcpy(&sb, bp->b_data, sizeof(sb));
		brelse(bp);
		if (sb.magic != KFS_MAGIC_V2) break;
		if (kfs_convert(bd) < 0) return -1;
	}
	if (sb.magic != KFS_MAGIC) return -1;
	if (!super_ok(&sb, bd)) {
		kprintf("kfs: the superblock of %s makes no sense\n", bd->bd_name);
		return -1;
	}

	struct kfs_mnt *m = mnt_new(bd, &sb);
	uint8_t *seen = pmm_alloc(), *done = pmm_alloc(), *leaves = pmm_alloc();
	struct kfs_node *root = kmalloc(sizeof(*root));
	int ok = m && seen && done && leaves && root;
	if (ok) {
		kmemset(seen, 0, PAGE_SIZE);
		kmemset(done, 0, PAGE_SIZE);
		kmemset(leaves, 0, PAGE_SIZE);
		ok = claim_tables(m) == 0 && kfs_check(m, seen, done, leaves) == 0;
		if (!ok) kprintf("kfs: the filesystem on %s is damaged\n", bd->bd_name);
	}
	ok = ok && kfs_repair(m, seen) == 0;
	if (ok) {
		kmemset(root, 0, sizeof(*root));
		root->m      = m;
		root->ino    = KFS_ROOT_INO;
		root->dentry = mountpoint;
		ok = inode_read(m, KFS_ROOT_INO, &root->d) == 0;
	}
	if (ok) {
		mountpoint->d_inode->i_fops    = &kfs_dir_fops;
		mountpoint->d_inode->i_private = root;
		ok = show_all(root, leaves) == 0;
		if (!ok) {
			kprintf("kfs: %s has names that cannot be shown: no memory, or a "
				"block cannot be read\n", bd->bd_name);
			vfs_empty(mountpoint);
			mountpoint->d_inode->i_fops    = NULL;
			mountpoint->d_inode->i_private = NULL;
		}
	}
	if (seen)   pmm_free(seen);
	if (done)   pmm_free(done);
	if (leaves) pmm_free(leaves);
	if (!ok) {
		if (m)    mnt_free(m);
		if (root) kfree(root);
		return -1;
	}
	vfsp->vfs_data = m;
	return 0;
}

int kfs_show_as(struct dentry *mountpoint, const char *name, struct dentry *place)
{
	struct inode *top = mountpoint->d_inode;
	struct dentry *d = dir_has(top->i_private, name);
	if (!d && dir_make(top, name, KFS_DIR) == 0) d = dir_has(top->i_private, name);
	if (!d || d->d_inode->i_type != INODE_DIR) return -1;

	struct dentry **last = &d->d_child;
	for (; *last; last = &(*last)->d_sibling) (*last)->d_parent = place;
	*last = place->d_child;			/* what is there already comes last */
	place->d_child = d->d_child;
	d->d_child = NULL;

	struct kfs_node *n = d->d_inode->i_private;
	d->d_inode->i_private = NULL;		/* the place has it now */
	n->dentry = place;
	place->d_inode->i_fops    = &kfs_dir_fops;
	place->d_inode->i_private = n;
	place->d_inode->i_vfsp    = top->i_vfsp;
	return vfs_remove_child(mountpoint, name);
}

static int kfs_statvfs(struct vfs *vfsp, struct statvfs *sp)
{
	const struct kfs_mnt *m = vfsp->vfs_data;
	sp->f_frsize = BLK_SIZE;
	sp->f_blocks = m->sb.nblocks;
	sp->f_bfree  = m->nfree;
	return 0;
}

static const char *const kfs_areas[] = { "inodes", "bitmap", "superblock", "free", NULL };

static const char *kfs_area(struct vfs *vfsp, uint64_t bn, uint64_t *run)
{
	const struct kfs_mnt *m = vfsp->vfs_data;
	const struct kfs_super *s = &m->sb;
	const struct { const char *kind; uint64_t start, end; } own[] = {
		{ "inodes",     s->inode_start,  (uint64_t)s->inode_start + s->inode_blocks },
		{ "bitmap",     s->bitmap_start, (uint64_t)s->bitmap_start + s->bitmap_blocks },
		{ "superblock", 0, 1 },
	};
	const char *kind = NULL;
	uint64_t end = s->nblocks;		/* where something else begins */

	if (bn >= end) {			/* the disk is bigger than what kfs uses of it */
		if (run) *run = m->bd->bd_nblocks - bn - 1;
		return NULL;
	}
	for (unsigned i = 0; i < sizeof own / sizeof own[0]; i++) {
		if (bn >= own[i].start && bn < own[i].end) {
			kind = own[i].kind;
			end  = own[i].end;
		} else if (own[i].start > bn && own[i].start < end) {
			end = own[i].start;	/* of a disk that was a v2 disk, files can be before them */
		}
	}
	if (!kind) {
		const int used = bit(m->bitmap, (uint32_t)bn);
		uint32_t b = (uint32_t)bn + 1;
		while (run && b < end && bit(m->bitmap, b) == used)	/* eight at once where that goes */
			b += b % 8 == 0 && m->bitmap[b / BITS][b % BITS / 8] == (used ? 0xff : 0) ? 8 : 1;
		if (b < end) end = b;
		kind = used ? "file" : "free";
	}
	if (run) *run = end - bn - 1;
	return kind;
}

static uint64_t kfs_itod(struct vfs *vfsp, uint64_t ino)
{
	return inode_block(vfsp->vfs_data, (uint32_t)ino);
}

static struct vfsops kfs_vfsops = {
	.vfs_mount   = kfs_mount,
	.vfs_statvfs = kfs_statvfs,
	.vfs_area    = kfs_area,
	.vfs_areas   = kfs_areas,
	.vfs_itod    = kfs_itod,
};

int kfs_init(struct vfssw *vswp, int fstype)
{
	(void)fstype;
	vswp->vsw_vfsops = &kfs_vfsops;
	return 0;
}
