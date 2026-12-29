/*
 * tools/test-kfs.c -- try the filesystem on a PC, with a disk that stops at any moment
 *
 *   make check-kfs, or build/test-kfs and the name of one part
 *
 * This is uts/os/fs/kfs.c itself, with a small VFS and a disk in memory around it.
 *
 *   random      thousands of random changes, compared with a simple list of what should be there
 *   stops       the same changes, but the disk takes only the first N writes, for every N.
 *               After a new start all files that were finished before must be right, and no
 *               space may be lost
 *   convert     a v2 disk becomes a v3 disk with all its files, also when it is stopped
 *               after any write and started again
 *   damage      random bytes on the disk: it may be refused, but nothing may crash, and a
 *               refused disk is not changed
 */
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#define dev_t kernel_dev_t		/* the PC has another one */
#include <string.h>

/* What kfs.c needs of the kernel. */
#define KAPPARA_BUF_H
#define B_VALID 1
struct buf {
	uint64_t b_blkno;
	int b_flags, busy;
	void *b_data;
};
#include "kappara/fs/blkdev.h"
#include "kappara/fs/vfs.h"

static struct buf *bread(dev_t dev, uint64_t blkno), *getblk(dev_t dev, uint64_t blkno);
static int  bwrite(struct buf *bp);
static void brelse(struct buf *bp);

#include "../uts/os/fs/kfs.c"

#define CHECK(x) do { if (!(x)) { printf("test-kfs: line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

/* ---- the disk ------------------------------------------------------ */

#define DISK_MAX	2048			/* blocks: 8 MB */
static uint8_t disk[DISK_MAX][BLK_SIZE], saved[DISK_MAX][BLK_SIZE];
static struct block_device bd = { .bd_name = "disk", .bd_nblocks = DISK_MAX };
static long writes, stop_at = -1;		/* the disk is gone after so many writes */
static jmp_buf stopped;
static int bufs, blocks_held, quiet = 1;

static struct buf *getblk(dev_t dev, uint64_t blkno)
{
	(void)dev;
	if (blkno >= bd.bd_nblocks) return NULL;
	struct buf *bp = malloc(sizeof(*bp));
	bp->b_blkno = blkno;
	bp->b_flags = 0;
	bp->b_data  = malloc(BLK_SIZE);
	memset(bp->b_data, 0xee, BLK_SIZE);	/* the cache has old contents there */
	bufs++;
	return bp;
}

static struct buf *bread(dev_t dev, uint64_t blkno)
{
	struct buf *bp = getblk(dev, blkno);
	if (bp) memcpy(bp->b_data, disk[blkno], BLK_SIZE);
	if (bp) bp->b_flags = B_VALID;
	return bp;
}

static void brelse(struct buf *bp)
{
	free(bp->b_data);
	free(bp);
	bufs--;
}

static int bwrite(struct buf *bp)
{
	CHECK(bp->b_flags & B_VALID);
	if (writes == stop_at) longjmp(stopped, 1);
	writes++;
	memcpy(disk[bp->b_blkno], bp->b_data, BLK_SIZE);
	brelse(bp);
	return 0;
}

/* ---- the rest of the kernel ---------------------------------------- */

void *kmemset(void *d, int c, size_t n) { return memset(d, c, n); }
void *kmemcpy(void *d, const void *s, size_t n) { return memcpy(d, s, n); }
int   kmemcmp(const void *a, const void *b, size_t n) { return memcmp(a, b, n); }
size_t kstrlen(const char *s) { return strlen(s); }
void *kmalloc(size_t n) { void *p = malloc(n); memset(p, 0xee, n); return p; }
void  kfree(void *p) { free(p); }
void *pmm_alloc(void) { void *p = malloc(4096); memset(p, 0xee, 4096); blocks_held++; return p; }
void  pmm_free(void *p) { free(p); blocks_held--; }
long  copy_to_caller(void *d, const void *s, size_t n) { memcpy(d, s, n); return 0; }
long  copy_from_caller(void *d, const void *s, size_t n) { memcpy(d, s, n); return 0; }
void  kprintf(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	if (!quiet) vprintf(fmt, ap);
	va_end(ap);
}

static struct dentry *node(struct dentry *dir, const char *name, int type)
{
	struct dentry *d = calloc(1, sizeof(*d));
	d->d_name  = name;
	d->d_inode = calloc(1, sizeof(*d->d_inode));
	d->d_inode->i_type = type;
	if (dir) {
		d->d_sibling = dir->d_child;
		dir->d_child = d;
	}
	return d;
}

struct dentry *vfs_mkdir(struct dentry *dir, const char *name) { return node(dir, name, INODE_DIR); }
struct dentry *vfs_mknod_regfile(struct dentry *dir, const char *name, struct file_ops *ops, void *p)
{
	struct dentry *d = node(dir, name, INODE_REG);
	d->d_inode->i_fops    = ops;
	d->d_inode->i_private = p;
	return d;
}

/* ---- using it ------------------------------------------------------ */

static struct dentry *top;

static void forget(struct dentry *d)		/* without telling kfs */
{
	while (d->d_child) {
		struct dentry *c = d->d_child;
		d->d_child = c->d_sibling;
		forget(c);
	}
	free(d->d_inode->i_private);
	if (d != top) free((void *)d->d_name);
	free(d->d_inode);
	free(d);
}

/* kappara stops and starts again. */
static int start(void)
{
	for (int i = 0; i < MAX_KFS_MOUNTS; i++) if (kfs_mnts[i].bd) mnt_free(&kfs_mnts[i]);
	if (top) forget(top);
	top = node(NULL, "home", INODE_DIR);
	bufs = 0;
	return kfs_mount(&bd, top);
}

static struct dentry *child(struct dentry *dir, const char *name)
{
	struct dentry *c = dir->d_child;
	while (c && strcmp(c->d_name, name)) c = c->d_sibling;
	return c;
}

static int removed(struct dentry *dir, const char *name)
{
	struct dentry *c = child(dir, name), **l = &dir->d_child;
	if (!c) return -1;
	struct inode *i = dir->d_inode;
	if ((c->d_inode->i_type == INODE_DIR ? i->i_fops->rmdir : i->i_fops->unlink)(i, name) < 0)
		return -1;
	while (*l != c) l = &(*l)->d_sibling;
	*l = c->d_sibling;
	c->d_inode->i_fops->inactive(c->d_inode);
	free((void *)c->d_name);
	free(c->d_inode);
	free(c);
	return 0;
}

static struct file *opened(struct dentry *d, int flags)
{
	struct file *f = calloc(1, sizeof(*f));
	f->f_inode = d->d_inode;
	f->f_ops   = d->d_inode->i_fops;
	f->f_flags = flags;
	CHECK(f->f_ops->open(f) == 0);
	return f;
}

static void closed(struct file *f)
{
	f->f_ops->close(f);
	free(f);
}

/* ---- what should be there ------------------------------------------ */

#define FILES	40
static struct want {
	int      type;				/* 0: not there */
	int      dir;				/* in which one; -1: at the top */
	char     name[KFS_NAME_MAX];
	size_t   size;
	uint8_t *data;
} want[FILES];
static int unsure = -1;				/* being changed when the disk stopped */

static struct dentry *place(int dir)
{
	return dir < 0 ? top : child(place(want[dir].dir), want[dir].name);
}

static unsigned rnd(unsigned n) { return (unsigned)rand() / 7 % n; }

static int count(struct dentry *d)
{
	int n = 0;
	for (struct dentry *c = d->d_child; c; c = c->d_sibling) n += 1 + count(c);
	return n;
}

static void compare(void)
{
	int there = 0;
	static uint8_t got[4 << 20];
	for (int i = 0; i < FILES; i++) {
		struct want *w = &want[i];
		if (!w->type) continue;
		struct dentry *dir = place(w->dir), *d = dir ? child(dir, w->name) : NULL;
		if (i == unsure) {		/* half of it is all right */
			there += d != NULL;
			continue;
		}
		CHECK(d);
		there++;
		CHECK(d->d_inode->i_type == (w->type == KFS_DIR ? INODE_DIR : INODE_REG));
		if (w->type == KFS_DIR) continue;
		CHECK((size_t)regfile_size(d->d_inode) == w->size);
		struct file *f = opened(d, 0);
		size_t n = 0;
		for (long k; (k = f->f_ops->read(f, got + n, 1 + rnd(20000))) > 0; ) n += (size_t)k;
		closed(f);
		CHECK(n == w->size && (!n || !memcmp(got, w->data, n)));
	}
	CHECK(there == count(top));
	CHECK(!bufs);
}

/* Is each block that is in use somebody's, and is no block lost? */
static void no_space_lost(void)
{
	struct kfs_mnt *m = ((struct kfs_node *)top->d_inode->i_private)->m;
	uint32_t used = 1 + m->sb.bitmap_blocks + m->sb.inode_blocks, set = 0, inodes = 0;
	for (uint32_t i = 0; i < m->sb.inode_blocks * KFS_INODES_PER_BLOCK; i++) {
		struct kfs_inode d;
		inode_read(m, i, &d);
		if (d.type == KFS_FREE) continue;
		inodes++;
		CHECK(blocks_of(&d) == blocks_for(d.size));
		used += blocks_of(&d);
	}
	for (uint32_t b = 0; b < m->sb.nblocks; b++) set += bit(m->bitmap, b);
	CHECK(set == used && m->nfree == m->sb.nblocks - used);
	CHECK((int)inodes == 1 + count(top));
	for (uint32_t i = 0; i < m->sb.bitmap_blocks; i++)
		CHECK(!memcmp(m->bitmap[i], disk[m->sb.bitmap_start + i], BLK_SIZE));
}

static void filled(struct want *w, size_t from, size_t to)
{
	if (to > w->size) {
		w->data = realloc(w->data, to);
		memset(w->data + w->size, 0, to - w->size);
		w->size = to;
	}
	for (size_t i = from; i < to; i++) w->data[i] = (uint8_t)rand();
}

/* One random change, first on the disk and then in the list. */
static void change(void)
{
	int i = (int)rnd(FILES);
	struct want *w = &want[i];
	unsure = i;
	if (!w->type) {
		int dir = (int)rnd(FILES + 20) - 20, up = dir;
		if (dir < -1 || (dir >= 0 && want[dir].type != KFS_DIR)) dir = -1;
		for (int deep = 0; up >= 0 && want[up].type; up = want[up].dir) if (++deep > 6) dir = -1;
		struct want new = { .type = rnd(4) ? KFS_FILE : KFS_DIR, .dir = dir };
		snprintf(new.name, sizeof(new.name), "%d%.*s", i, (int)rnd(25), "_with_a_long_name_to_try_it");
		*w = new;
		struct inode *p = place(dir)->d_inode;
		CHECK((new.type == KFS_DIR ? p->i_fops->mkdir : p->i_fops->creat)(p, new.name) == 0);
	} else if (!rnd(4)) {
		int empty = 1;
		for (int k = 0; k < FILES; k++) empty &= !(want[k].type && want[k].dir == i);
		CHECK((removed(place(w->dir), w->name) == 0) == empty);
		if (empty) {
			free(w->data);
			memset(w, 0, sizeof(*w));
		}
	} else if (w->type == KFS_FILE) {
		int fresh = !rnd(3), second = !rnd(5);
		struct dentry *d = place(i);
		struct file *f = opened(d, fresh ? O_TRUNC : 0), *g = second ? opened(d, 0) : NULL;
		if (fresh) w->size = 0;
		size_t at = rnd(3) ? w->size : rnd(150000);
		CHECK(f->f_ops->seek(f, (long)at, 0) == (long)at);
		for (int k = (int)rnd(12); k; k--) {
			size_t n = 1 + rnd(rnd(2) ? 600 : 30000);
			if (at + n > 1000000) break;
			filled(w, at, at + n);
			CHECK(f->f_ops->write(f, w->data + at, n) == (long)n);
			at += n;
		}
		closed(f);
		if (g) closed(g);
	}
	unsure = -1;
}

static void empty_disk(uint32_t blocks)
{
	for (int i = 0; i < FILES; i++) free(want[i].data);
	memset(want, 0, sizeof(want));
	memset(disk, 0, sizeof(disk));
	bd.bd_nblocks = blocks;
	unsure = -1;
	CHECK(kfs_is_blank(&bd));
	CHECK(kfs_mkimage(&bd, NULL, 0) == 0);
	CHECK(!kfs_is_blank(&bd));
	CHECK(start() == 0);
	no_space_lost();
}

static void random_changes(void)
{
	for (int round = 0; round < 6; round++) {
		srand((unsigned)round);
		empty_disk(DISK_MAX);
		for (int i = 0; i < 1500; i++) {
			change();
			if (i % 50) continue;
			compare();
			no_space_lost();
			CHECK(start() == 0);
			compare();
			no_space_lost();
		}
	}
	printf("test-kfs: random changes                       ok\n");
}

/* A disk that gets full, and files in many pieces. */
static void full(void)
{
	empty_disk(128);
	struct inode *p = top->d_inode;
	static uint8_t data[1 << 20];
	uint64_t total, unused, now;
	CHECK(kfs_space(&bd, &total, &unused) == 0 && total == 512);
	CHECK(p->i_fops->creat(p, "a") == 0 && p->i_fops->creat(p, "b") == 0);
	CHECK(p->i_fops->creat(p, "a") < 0);
	struct file *a = opened(child(top, "a"), 0), *b = opened(child(top, "b"), 0);
	long na = 0, nb = 0, k = 1, j = 1;
	for (int i = 0; i < 200; i++) {
		if ((k = a->f_ops->write(a, data, 3000)) > 0) na += k;
		if ((j = b->f_ops->write(b, data, 3000)) > 0) nb += j;
	}
	CHECK(k < 0 && j < 0);
	CHECK(na + nb > (long)unused * 1024 * 9 / 10 && na == regfile_size(a->f_inode));
	closed(a);
	closed(b);
	no_space_lost();
	CHECK(start() == 0);
	no_space_lost();
	p = top->d_inode;
	CHECK(removed(top, "a") == 0 && removed(top, "b") == 0);
	CHECK(kfs_space(&bd, &total, &now) == 0 && now + 4 == unused);	/* the directory has a block */
	/* far behind the end */
	CHECK(p->i_fops->creat(p, "c") == 0);
	a = opened(child(top, "c"), 0);
	CHECK(a->f_ops->seek(a, 1L << 40, 0) == 1L << 40 && a->f_ops->write(a, data, 5) < 0);
	CHECK(a->f_ops->seek(a, 1L << 20, 0) == 1L << 20 && a->f_ops->write(a, data, 5) < 0);
	CHECK(a->f_ops->seek(a, -5, 0) < 0 && regfile_size(a->f_inode) == 0);
	/* removed while it is open: its space is free after the last close */
	CHECK(a->f_ops->seek(a, 0, 0) == 0 && a->f_ops->write(a, data, 50000) == 50000);
	struct dentry *c = child(top, "c");
	CHECK(p->i_fops->unlink(p, "c") == 0);
	CHECK(a->f_ops->write(a, data, 50000) == 50000 && regfile_size(a->f_inode) == 100000);
	closed(a);
	c->d_inode->i_fops->inactive(c->d_inode);
	top->d_child = c->d_sibling;
	no_space_lost();
	/* more names than fit into a block of a directory, then no inode is left */
	int n = 0;
	for (char name[16]; snprintf(name, 16, "n%d", n), p->i_fops->creat(p, name) == 0; ) n++;
	CHECK(n == 64 - 2);
	no_space_lost();
	CHECK(start() == 0 && count(top) == n);
	no_space_lost();

	empty_disk(DISK_MAX);
	p = top->d_inode;
	CHECK(p->i_fops->creat(p, "1") == 0 && p->i_fops->creat(p, "2") == 0);
	a = opened(child(top, "1"), 0), b = opened(child(top, "2"), 0);
	for (int i = 0; i < 3 << 20; i += 1000)		/* both at the same time */
		CHECK(a->f_ops->write(a, data, 1000) == 1000 && b->f_ops->write(b, data, 1000) == 1000);
	closed(a);
	closed(b);
	no_space_lost();
	printf("test-kfs: a full disk, two files at once       ok\n");
}

static void stops(void)
{
	static long tried;		/* static: longjmp leaves them alone */
	static int round, seed;
	static long n, all;
	for (round = 0; round < 40; round++) {
		srand((unsigned)round);
		empty_disk(DISK_MAX);
		for (int i = 0; i < 60; i++) change();
		/* This change is stopped after each of its writes. */
		static uint8_t *data[FILES];
		struct want before[FILES];
		memcpy(saved, disk, sizeof(disk));
		memcpy(before, want, sizeof(want));
		for (int i = 0; i < FILES; i++) {
			data[i] = malloc(want[i].size + 1);
			if (want[i].size) memcpy(data[i], want[i].data, want[i].size);
		}
		for (seed = 0; seed < 12; seed++)
			for (n = 0, all = 0; !all; n++) {
				for (int i = 0; i < FILES; i++) free(want[i].data);
				memcpy(want, before, sizeof(want));
				for (int i = 0; i < FILES; i++) {
					want[i].data = malloc(want[i].size + 1);
					if (want[i].size) memcpy(want[i].data, data[i], want[i].size);
				}
				memcpy(disk, saved, sizeof(disk));
				CHECK(start() == 0);
				srand((unsigned)(round * 100 + seed));
				stop_at = writes + n;
				all = 1;
				if (setjmp(stopped)) all = 0;
				else change();
				stop_at = -1;
				CHECK(start() == 0);
				compare();
				no_space_lost();
				unsure = -1;
				tried++;
			}
		for (int i = 0; i < FILES; i++) free(data[i]);
	}
	printf("test-kfs: stopped at any write (%ld times)   ok\n", tried);
}

/* ---- v2 ------------------------------------------------------------ */

static uint8_t *v2_block(uint32_t b) { return &disk[0][0] + b * SECTOR_SIZE; }

/* Fill a v2 disk: `n` files, some in directories. */
static void v2_disk(int n)
{
	for (int i = 0; i < FILES; i++) free(want[i].data);
	memset(want, 0, sizeof(want));
	memset(disk, 0, sizeof(disk));
	*(uint32_t *)v2_block(0) = KFS_MAGIC_V2;
	uint32_t next = 3, table[FILES + 1] = { 2 };	/* table[i + 1]: of directory i */
	for (int i = 0; i < n; i++) {
		struct want *w = &want[i];
		w->dir = i ? (int)rnd((unsigned)i) : -1;
		if (w->dir >= 0 && want[w->dir].type != KFS_DIR) w->dir = -1;
		w->type = rnd(3) ? KFS_FILE : KFS_DIR;
		struct v2_dirent *e = (void *)v2_block(table[w->dir + 1]);
		while (e->name[0]) e++;
		if ((uint8_t *)(e + 1) > v2_block(table[w->dir + 1]) + V2_DIRENTS * 19) { w->type = 0; continue; }
		snprintf(w->name, 11, "%dabcdefghijk", i);
		memcpy(e->name, w->name, 11);
		e->start = next;
		if (w->type == KFS_DIR) {
			e->start |= V2_DIR;
			table[i + 1] = next++;
		} else {
			filled(w, 0, rnd(4) ? rnd(V2_FILE_MAX + 1) : 0);
			e->size = (uint32_t)w->size;
			if (w->size) memcpy(v2_block(next), w->data, w->size);
			next += 64;
		}
	}
}

static void convert(void)
{
	static long tried;		/* static: longjmp leaves them alone */
	static int round;
	static long n, all;
	for (round = 0; round < 12; round++) {
		srand((unsigned)round);
		bd.bd_nblocks = DISK_MAX;
		v2_disk(round * 3);
		memcpy(saved, disk, sizeof(disk));
		CHECK(start() == 0);
		compare();
		no_space_lost();
		for (int i = 0; i < 100; i++) change();	/* and it can be used */
		compare();
		no_space_lost();
		CHECK(start() == 0);
		compare();

		srand((unsigned)round);
		v2_disk(round * 3);
		for (n = 0, all = 0; !all; n += 1 + n / 60) {
			memcpy(disk, saved, sizeof(disk));
			stop_at = writes + n;
			all = 1;
			if (setjmp(stopped)) {
				all = 0;
				CHECK(!memcmp(disk, saved, V2_END * BLK_SIZE));	/* the old disk */
			} else {
				CHECK(start() == 0);
			}
			stop_at = -1;
			CHECK(start() == 0);
			compare();
			no_space_lost();
			tried++;
		}
	}
	/* Too small, or nonsense: refused and not changed. */
	v2_disk(20);
	memcpy(saved, disk, sizeof(disk));
	bd.bd_nblocks = 512;
	CHECK(start() < 0 && !memcmp(disk, saved, sizeof(disk)));
	bd.bd_nblocks = DISK_MAX;
	((struct v2_dirent *)v2_block(2))->start = 4095;
	((struct v2_dirent *)v2_block(2))->size = 32768;
	memcpy(saved, disk, sizeof(disk));
	CHECK(start() < 0 && !memcmp(disk, saved, V2_END * BLK_SIZE));
	printf("test-kfs: v2 becomes v3 (stopped %ld times)   ok\n", tried);
}

static void damage(void)
{
	int refused = 0, taken = 0;
	srand(5);
	empty_disk(DISK_MAX);
	for (int i = 0; i < 300; i++) change();
	struct kfs_mnt *m = ((struct kfs_node *)top->d_inode->i_private)->m;
	uint32_t end = m->sb.inode_start + 3;
	memcpy(saved, disk, sizeof(disk));
	for (int i = 0; i < 4000; i++) {
		memcpy(disk, saved, sizeof(disk));
		for (unsigned k = 1 + rnd(3); k; k--) {
			uint32_t b = rnd(4) ? rnd(end) : rnd(400);
			uint32_t *word = (uint32_t *)disk[b] + rnd(b ? 1024 : 6);
			*word = rnd(2) ? rnd(3000) : (uint32_t)rand();
		}
		static uint8_t before[DISK_MAX][BLK_SIZE];
		memcpy(before, disk, sizeof(disk));
		if (start() < 0) {
			refused++;
			CHECK(!memcmp(before, disk, sizeof(disk)));
		} else {
			taken++;
			no_space_lost();
		}
		CHECK(!bufs);
	}
	CHECK(refused > 200 && taken > 200);
	printf("test-kfs: damaged disks (%d refused)         ok\n", refused);
}

/* A disk of an old kappara, for a test in QEMU: /home/d/hello. */
static int old_disk(const char *path)
{
	static const char text[] = "Written by an old kappara.\n";
	*(uint32_t *)v2_block(0) = KFS_MAGIC_V2;
	*(struct v2_dirent *)v2_block(2) = (struct v2_dirent){ "d", 3 | V2_DIR, 0 };
	*(struct v2_dirent *)v2_block(3) = (struct v2_dirent){ "hello", 4, sizeof(text) - 1 };
	memcpy(v2_block(4), text, sizeof(text));
	FILE *f = fopen(path, "wb");
	return !f || fwrite(disk, sizeof(disk), 1, f) != 1 || fclose(f);
}

int main(int argc, char **argv)
{
	if (argc == 3 && !strcmp(argv[1], "old")) return old_disk(argv[2]);
	static const struct { const char *name; void (*run)(void); } part[] = {
		{ "random", random_changes }, { "full", full }, { "stops", stops },
		{ "convert", convert }, { "damage", damage },
	};
	for (unsigned i = 0; i < sizeof(part) / sizeof(part[0]); i++)
		if (argc < 2 || !strcmp(argv[1], part[i].name)) part[i].run();
	return 0;
}
