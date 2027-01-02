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
 *   rename      another name for a file or a directory, stopped after any write: it has the old
 *               name or the new one, and nothing else is different
 *   phone       the phone stops: what kappara wrote since the last bflush() arrives in any order,
 *               or not at all.  No disk may be refused, no file that was finished before may be
 *               lost, and no file may have bytes that were never written into it
 *   incomplete  no memory for all the names, or a block that cannot be read: the disk is not
 *               mounted, or all names are there
 *   settings    the directory etc is /etc, beside files that the disk does not have.  A file that is
 *               saved there while the phone stops has all of its old text or all of the new one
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
static int  bflush(dev_t dev);

#include "../uts/os/fs/kfs.c"

#define CHECK(x) do { if (!(x)) { printf("test-kfs: line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

/* ---- the disk ------------------------------------------------------ */

#define DISK_MAX	2048			/* blocks: 8 MB */
static uint8_t disk[DISK_MAX][BLK_SIZE], saved[DISK_MAX][BLK_SIZE];
static struct block_device bd = { .bd_name = "disk", .bd_nblocks = DISK_MAX };
static long writes, stop_at = -1;		/* the disk is gone after so many writes */
static jmp_buf stopped;
static int bufs, blocks_held, quiet = 1;
static long bad_block = -1;			/* cannot be read */

/* A phone takes the writes in any order.  At most so many are on their way at one time; 0: each is
 * on the disk at once. */
#define ON_THE_WAY	128
static int window, on_the_way;
static struct { uint64_t block; uint8_t data[BLK_SIZE]; } way[ON_THE_WAY];
static uint8_t medium[DISK_MAX][BLK_SIZE];	/* what is on the disk for certain */

static void arrived(int n)			/* the first n writes */
{
	for (int i = 0; i < n; i++) memcpy(medium[way[i].block], way[i].data, BLK_SIZE);
	on_the_way -= n;
	memmove(way, way + n, (size_t)on_the_way * sizeof(way[0]));
}

static struct buf *getblk(dev_t dev, uint64_t blkno)
{
	(void)dev;
	if (blkno >= bd.bd_nblocks || (long)blkno == bad_block) return NULL;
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
	if (window) {
		if (on_the_way == window) arrived(1);
		way[on_the_way].block = bp->b_blkno;
		memcpy(way[on_the_way++].data, bp->b_data, BLK_SIZE);
	}
	brelse(bp);
	return 0;
}

static int change_no, settled;			/* all changes up to this one are on the disk */

static int bflush(dev_t dev)
{
	(void)dev;
	arrived(on_the_way);
	settled = change_no - 1;		/* the present one is not finished */
	return 0;
}

/* ---- the rest of the kernel ---------------------------------------- */

void *kmemset(void *d, int c, size_t n) { return memset(d, c, n); }
void *kmemcpy(void *d, const void *s, size_t n) { return memcpy(d, s, n); }
int   kmemcmp(const void *a, const void *b, size_t n) { return memcmp(a, b, n); }
size_t kstrlen(const char *s) { return strlen(s); }
static long held, asked, fail_at = -1;		/* the one that gets no memory */
static int no_memory(void) { return asked++ == fail_at; }
void *kmalloc(size_t n)
{
	if (no_memory()) return NULL;
	held++;
	return memset(malloc(n), 0xee, n);
}
void  kfree(void *p) { free(p); held--; }
void *pmm_alloc(void)
{
	if (no_memory()) return NULL;
	blocks_held++;
	return memset(malloc(4096), 0xee, 4096);
}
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
	if (no_memory()) return NULL;
	struct dentry *d = calloc(1, sizeof(*d));
	d->d_parent = dir;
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
	if (!d) return NULL;
	d->d_inode->i_fops    = ops;
	d->d_inode->i_private = p;
	return d;
}

/* ---- using it ------------------------------------------------------ */

static struct dentry *top;
static struct vfs mounted;			/* what VFS has of the disk */
static struct dentry *etc;			/* the part `settings` has it, with a file of the kernel's */

static void gone(struct dentry *d)
{
	if (d != top) kfree((void *)d->d_name);
	free(d->d_inode);
	free(d);
}

static void forget(struct dentry *d)		/* without telling kfs */
{
	while (d->d_child) {
		struct dentry *c = d->d_child;
		d->d_child = c->d_sibling;
		forget(c);
	}
	if (d->d_inode->i_private) kfree(d->d_inode->i_private);
	gone(d);
}

void vfs_empty(struct dentry *d)
{
	while (d->d_child) {
		struct dentry *c = d->d_child;
		d->d_child = c->d_sibling;
		vfs_empty(c);
		c->d_inode->i_fops->inactive(c->d_inode);
		gone(c);
	}
}

/* kappara stops and starts again. */
static int start(void)
{
	for (int i = 0; i < MAX_KFS_MOUNTS; i++) if (kfs_mnts[i].bd) mnt_free(&kfs_mnts[i]);
	const long fails = fail_at;
	fail_at = -1;
	if (top) forget(top);
	if (etc) forget(etc);
	etc = NULL;
	top = node(NULL, "home", INODE_DIR);
	bufs    = 0;
	asked   = 0;
	fail_at = fails;
	return kfs_mount(&mounted, top, &bd);
}

/* The phone stops.  Of the writes on their way to one block any one may be the last that arrived. */
static unsigned rnd(unsigned n);
static void phone_stops(void)
{
	memcpy(disk, medium, bd.bd_nblocks * BLK_SIZE);
	for (int i = 0; i < on_the_way; i++) {
		int before = 0, all = 0;
		for (int j = 0; j < i; j++) before += way[j].block == way[i].block;
		if (before) continue;
		for (int j = i; j < on_the_way; j++) all += way[j].block == way[i].block;
		int last = (int)rnd((unsigned)all + 1);		/* 0: none of them */
		for (int j = i; last; j++)
			if (way[j].block == way[i].block && !--last)
				memcpy(disk[way[i].block], way[j].data, BLK_SIZE);
	}
	on_the_way = window = 0;
}

static struct dentry *child(struct dentry *dir, const char *name)
{
	struct dentry *c = dir ? dir->d_child : NULL;
	while (c && strcmp(c->d_name, name)) c = c->d_sibling;
	return c;
}

static void out(struct dentry *dir, struct dentry *c)
{
	struct dentry **l = &dir->d_child;
	while (*l != c) l = &(*l)->d_sibling;
	*l = c->d_sibling;
}

int vfs_remove_child(struct dentry *dir, const char *name)
{
	struct dentry *c = child(dir, name);
	if (!c) return -1;
	out(dir, c);
	c->d_inode->i_fops->inactive(c->d_inode);
	gone(c);
	return 0;
}

static int removed(struct dentry *dir, const char *name)
{
	struct dentry *c = child(dir, name);
	if (!c) return -1;
	struct inode *i = dir->d_inode;
	if ((c->d_inode->i_type == INODE_DIR ? i->i_fops->rmdir : i->i_fops->unlink)(i, name) < 0)
		return -1;
	return vfs_remove_child(dir, name);
}

/* As sys_rename_impl() does it. */
static int moved(struct dentry *from, const char *name, struct dentry *to, const char *as)
{
	struct dentry *d = child(from, name), *old = child(to, as);
	if (from->d_inode->i_fops->rename(from->d_inode, name, to->d_inode, as) < 0) return -1;
	if (old) vfs_remove_child(to, as);
	out(from, d);
	kfree((void *)d->d_name);
	d->d_name    = strcpy(kmalloc(KFS_NAME_MAX), as);
	d->d_parent  = to;
	d->d_sibling = to->d_child;
	to->d_child  = d;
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
	int      changed;			/* in the change with this number */
} want[FILES];
static int unsure = -1;				/* being changed when the disk stopped */
static int replaced = -1;			/* another one was getting its name then */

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

/* As ls -l asks for it. */
static long size_of(struct inode *ino)
{
	struct vattr va;
	return ino->i_fops->getattr(ino, &va) ? -1 : (long)va.va_size;
}

static int is_right(int i)
{
	static uint8_t got[4 << 20];
	struct want *w = &want[i];
	struct dentry *d = place(i);
	if (!d || d->d_inode->i_type != (w->type == KFS_DIR ? INODE_DIR : INODE_REG)) return 0;
	if (w->type == KFS_DIR) return 1;
	if ((size_t)size_of(d->d_inode) != w->size) return 0;
	struct file *f = opened(d, 0);
	size_t n = 0;
	for (long k; (k = f->f_ops->read(f, got + n, 1 + rnd(20000))) > 0; ) n += (size_t)k;
	closed(f);
	return n == w->size && (!n || !memcmp(got, w->data, n));
}

static int all_right(void)
{
	int there = 0;
	for (int i = 0; i < FILES; i++) {
		if (!want[i].type) continue;
		if (i == unsure) {		/* half of it is all right */
			there += place(i) != NULL;
			continue;
		}
		if (!is_right(i)) return 0;
		there++;
	}
	return there == count(top) && !bufs;
}
#define compare() CHECK(all_right())

static void copy_want(struct want *to, const struct want *from)
{
	free(to->data);
	*to = *from;
	to->data = from->size ? memcpy(malloc(from->size), from->data, from->size) : NULL;
}

static void copy_list(struct want *to, const struct want *from)
{
	for (int i = 0; i < FILES; i++) copy_want(&to[i], &from[i]);
}

/* This one is about to change.  When the phone stops, it may be again as it was at the last bflush(). */
static struct want old[FILES];
static int times[FILES];			/* it was changed so often since then */
static void touch(int i)
{
	if (window && want[i].changed <= settled) {
		copy_want(&old[i], &want[i]);
		times[i] = 0;
	}
	times[i]++;
	want[i].changed = change_no;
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
	CHECK((int)inodes == 1 + count(top) + (etc ? count(etc) : 0));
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

static int names;				/* so many were given; each has its number */

/* A name for a file or a directory, which may be the name of another one. */
struct plan { int i, dir, over; char name[KFS_NAME_MAX]; };

static int below(int dir, int i)
{
	for (; dir >= 0; dir = want[dir].dir) if (dir == i) return 1;
	return 0;
}

static int empty(int i)
{
	for (int k = 0; k < FILES; k++) if (want[k].type && want[k].dir == i) return 0;
	return 1;
}

static int make_plan(struct plan *p)
{
	*p = (struct plan){ .i = (int)rnd(FILES), .dir = (int)rnd(FILES + 20) - 20, .over = -1 };
	if (!want[p->i].type) return 0;
	if (p->dir < 0 || want[p->dir].type != KFS_DIR) p->dir = -1;
	snprintf(p->name, sizeof(p->name), "%d%.*s", ++names, (int)rnd(25), "_moved_to_another_place____");
	if (rnd(2)) {
		p->over = (int)rnd(FILES);
		if (want[p->over].type != want[p->i].type || p->over == p->i || !empty(p->over)) return 0;
		p->dir = want[p->over].dir;
		strcpy(p->name, want[p->over].name);
	}
	return !below(p->dir, p->i) && (p->dir != want[p->i].dir || strcmp(p->name, want[p->i].name));
}

static int carry_out(const struct plan *p)
{
	return moved(place(want[p->i].dir), want[p->i].name, place(p->dir), p->name);
}

static void planned(const struct plan *p)	/* the list, when that has worked */
{
	if (p->over >= 0) {
		free(want[p->over].data);
		want[p->over] = (struct want){ .changed = change_no };
	}
	want[p->i].dir = p->dir;
	strcpy(want[p->i].name, p->name);
}

/* One random change, first on the disk and then in the list. */
static int renaming, small;			/* also other names; many and small files */
static void change(void)
{
	struct plan p;
	change_no++;
	if (renaming && !rnd(5) && make_plan(&p)) {
		touch(p.i);
		if (p.over >= 0) touch(p.over);
		replaced = p.over;
		CHECK(carry_out(&p) == 0);
		replaced = -1;
		planned(&p);
		return;
	}
	int i = (int)rnd(FILES);
	struct want *w = &want[i];
	unsure = i;
	touch(i);
	if (!w->type) {
		int dir = (int)rnd(FILES + 20) - 20, up = dir;
		if (dir < -1 || (dir >= 0 && want[dir].type != KFS_DIR)) dir = -1;
		for (int deep = 0; up >= 0 && want[up].type; up = want[up].dir) if (++deep > 6) dir = -1;
		struct want new = { .type = rnd(4) ? KFS_FILE : KFS_DIR, .dir = dir, .changed = change_no };
		snprintf(new.name, sizeof(new.name), "%d%.*s", ++names, (int)rnd(25),
			 "_with_a_long_name_to_try_it");
		*w = new;
		struct inode *p = place(dir)->d_inode;
		CHECK((new.type == KFS_DIR ? p->i_fops->mkdir : p->i_fops->creat)(p, new.name) == 0);
	} else if (!rnd(small ? 2 : 4)) {
		int goes = empty(i);
		CHECK((removed(place(w->dir), w->name) == 0) == goes);
		if (goes) {
			free(w->data);
			*w = (struct want){ .changed = change_no };
		}
	} else if (w->type == KFS_FILE) {
		int fresh = !rnd(3), second = !rnd(5);
		struct dentry *d = place(i);
		struct file *f = opened(d, fresh ? O_TRUNC : 0), *g = second ? opened(d, 0) : NULL;
		if (fresh) w->size = 0;
		size_t at = rnd(3) ? w->size : rnd(small ? 9000 : 150000);
		CHECK(f->f_ops->seek(f, (long)at, 0) == (long)at);
		for (int k = (int)rnd(small ? 3 : 12); k; k--) {
			size_t n = 1 + rnd(rnd(2) ? 600 : 30000);
			if (at + n > (small ? 70000 : 1000000)) break;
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
	memset(disk, 0, (size_t)blocks * BLK_SIZE);
	bd.bd_nblocks = blocks;
	unsure = replaced = -1;
	CHECK(kfs_is_blank(&bd));
	CHECK(kfs_mkimage(&bd, NULL, 0) == 0);
	CHECK(!kfs_is_blank(&bd));
	CHECK(start() == 0);
	no_space_lost();
}

static void random_changes(void)
{
	renaming = 1;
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
	renaming = 0;
	printf("test-kfs: random changes                       ok\n");
}

static long contents(struct dentry *d, uint8_t *to, size_t room)
{
	struct file *f = opened(d, 0);
	long n = f->f_ops->read(f, to, room);
	closed(f);
	return n;
}

/* Another name costs no room, so it also works on a full disk.  A name that needs a new block of the
 * directory is refused then, and the old one stays. */
static void rename_full(void)
{
	static uint8_t data[120000], got[200000];
	int n = 2;
	struct statvfs st;
	empty_disk(512);
	struct inode *p = top->d_inode;
	for (size_t i = 0; i < sizeof(data); i++) data[i] = (uint8_t)(i * 7);
	CHECK(p->i_fops->creat(p, "keep") == 0 && p->i_fops->creat(p, "big") == 0);
	struct file *f = opened(child(top, "keep"), 0);
	CHECK(f->f_ops->write(f, "my old text", 11) == 11);
	closed(f);
	f = opened(child(top, "big"), 0);
	CHECK(f->f_ops->write(f, data, sizeof(data)) == sizeof(data));
	closed(f);
	for (char name[16]; n < 127; n++) {		/* one place is left in the first block */
		snprintf(name, 16, "n%d", n);
		CHECK(p->i_fops->creat(p, name) == 0);
	}
	f = opened(child(top, "n2"), 0);
	while (f->f_ops->write(f, data, BLK_SIZE) > 0) ;
	closed(f);
	CHECK(kfs_statvfs(&mounted, &st) == 0 && st.f_bfree == 0);
	CHECK(moved(top, "big", top, "other") == 0);
	CHECK(contents(child(top, "other"), got, sizeof(got)) == sizeof(data) && !memcmp(got, data, sizeof(data)));
	CHECK(p->i_fops->creat(p, "last") == 0);	/* now there is no place */
	CHECK(moved(top, "other", top, "big") < 0 && !child(top, "big"));
	CHECK(contents(child(top, "keep"), got, sizeof(got)) == 11 && !memcmp(got, "my old text", 11));
	CHECK(moved(top, "other", top, "keep") == 0 && !child(top, "other"));
	no_space_lost();
	CHECK(start() == 0);
	CHECK(contents(child(top, "keep"), got, sizeof(got)) == sizeof(data) && !memcmp(got, data, sizeof(data)));
	CHECK(!child(top, "other") && !child(top, "big") && count(top) == 127);
	no_space_lost();
}

/* A disk that gets full, and files in many pieces. */
static void full(void)
{
	empty_disk(128);
	struct inode *p = top->d_inode;
	static uint8_t data[1 << 20];
	struct statvfs st;
	CHECK(kfs_statvfs(&mounted, &st) == 0 && st.f_frsize == BLK_SIZE && st.f_blocks == 128);
	const uint64_t unused = st.f_bfree;
	CHECK(p->i_fops->creat(p, "a") == 0 && p->i_fops->creat(p, "b") == 0);
	CHECK(p->i_fops->creat(p, "a") < 0);
	struct file *a = opened(child(top, "a"), 0), *b = opened(child(top, "b"), 0);
	long na = 0, nb = 0, k = 1, j = 1;
	for (int i = 0; i < 200; i++) {
		if ((k = a->f_ops->write(a, data, 3000)) > 0) na += k;
		if ((j = b->f_ops->write(b, data, 3000)) > 0) nb += j;
	}
	CHECK(k < 0 && j < 0);
	CHECK(na + nb > (long)unused * BLK_SIZE * 9 / 10 && na == size_of(a->f_inode));
	closed(a);
	closed(b);
	no_space_lost();
	CHECK(start() == 0);
	no_space_lost();
	p = top->d_inode;
	CHECK(removed(top, "a") == 0 && removed(top, "b") == 0);
	CHECK(kfs_statvfs(&mounted, &st) == 0 && st.f_bfree + 1 == unused);	/* the directory has a block */
	/* far behind the end */
	CHECK(p->i_fops->creat(p, "c") == 0);
	a = opened(child(top, "c"), 0);
	CHECK(a->f_ops->seek(a, 1L << 40, 0) == 1L << 40 && a->f_ops->write(a, data, 5) < 0);
	CHECK(a->f_ops->seek(a, 1L << 20, 0) == 1L << 20 && a->f_ops->write(a, data, 5) < 0);
	CHECK(a->f_ops->seek(a, -5, 0) < 0 && size_of(a->f_inode) == 0);
	/* removed while it is open: its space is free after the last close */
	CHECK(a->f_ops->seek(a, 0, 0) == 0 && a->f_ops->write(a, data, 50000) == 50000);
	struct dentry *c = child(top, "c");
	CHECK(p->i_fops->unlink(p, "c") == 0);
	CHECK(a->f_ops->write(a, data, 50000) == 50000 && size_of(a->f_inode) == 100000);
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
	rename_full();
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
		static struct want before[FILES];
		memcpy(saved, disk, sizeof(disk));
		copy_list(before, want);
		for (seed = 0; seed < 12; seed++)
			for (n = 0, all = 0; !all; n++) {
				copy_list(want, before);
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
	}
	printf("test-kfs: stopped at any write (%ld times)   ok\n", tried);
}

static void renames(void)
{
	static long tried, new_name;	/* static: longjmp leaves them alone */
	static int round, k, any_order;
	static long n, all;
	static struct plan p;
	static struct want before[FILES];
	for (round = 0; round < 30; round++) {
		srand((unsigned)round + 7000);
		empty_disk(DISK_MAX);
		for (int i = 0; i < 80; i++) change();
		memcpy(saved, disk, sizeof(disk));
		copy_list(before, want);
		for (k = 0; k < 20; k++) {
			any_order = k % 2;
			srand((unsigned)(round * 1000 + k));
			copy_list(want, before);
			while (!make_plan(&p)) ;
			for (n = 0, all = 0; !all; n++) {
				copy_list(want, before);
				memcpy(disk, saved, sizeof(disk));
				CHECK(start() == 0);
				memcpy(medium, disk, sizeof(disk));
				window  = any_order ? ON_THE_WAY : 0;
				stop_at = writes + n;
				all = 1;
				if (setjmp(stopped)) all = 0;
				else CHECK(carry_out(&p) == 0);
				stop_at = -1;
				if (all) {
					planned(&p);
					compare();
					no_space_lost();
				}
				if (any_order) {
					phone_stops();
					copy_list(want, before);
				}
				CHECK(start() == 0);
				if (!all_right()) {		/* not the old name */
					if (any_order || !all) planned(&p);
					compare();
					new_name++;
				}
				no_space_lost();
				CHECK(start() == 0);
				compare();
				tried++;
			}
		}
	}
	CHECK(new_name > tried / 4 && new_name < tried * 3 / 4);
	printf("test-kfs: another name (stopped %ld times)   ok\n", tried);
}

/* It was changed once since the last bflush(): what is in it now was in it before or is new. */
static int own_bytes(int i)
{
	static uint8_t got[1 << 20];
	const struct want *a = &old[i], *b = &want[i], *w = a->type ? a : b;
	if (i == replaced) return 1;
	for (int k = 0; k < FILES; k++)		/* another one has its name now */
		if (k != i && want[k].type && !strcmp(want[k].name, w->name)) return 1;
	struct dentry *d = w->dir < 0 || want[w->dir].type ? child(place(w->dir), w->name) : NULL;
	if (!d || w->type != KFS_FILE) return 1;
	if (d->d_inode->i_type != INODE_REG) return 0;
	long n = contents(d, got, sizeof(got));
	for (long k = 0; k < n; k++)
		if (!(k < (long)a->size && got[k] == a->data[k]) && !(k < (long)b->size && got[k] == b->data[k]))
			return 0;
	return 1;
}

static void phone(void)
{
	static int round;		/* static: longjmp leaves it alone */
	static long finished, last_moment;
	static uint8_t rubbish[BLK_SIZE];
	for (int i = 0; i < BLK_SIZE; i++) rubbish[i] = (uint8_t)rand();
	renaming = small = 1;
	for (round = 0; round < 3000; round++) {
		srand((unsigned)round);
		empty_disk(768);
		for (int i = 0; i < 80; i++) change();
		struct kfs_mnt *m = ((struct kfs_node *)top->d_inode->i_private)->m;
		for (uint32_t b = 0; b < bd.bd_nblocks; b++)	/* of files that are gone */
			if (!bit(m->bitmap, b)) memcpy(disk[b], rubbish, BLK_SIZE);
		memcpy(medium, disk, bd.bd_nblocks * BLK_SIZE);
		settled = change_no;
		window  = ON_THE_WAY;
		stop_at = writes + 5 + (long)rnd(60);
		if (!setjmp(stopped)) for (;;) change();
		stop_at = -1;
		phone_stops();
		const int last = settled;
		CHECK(start() == 0);
		no_space_lost();
		for (int i = 0; i < FILES; i++) {
			int known = want[i].type != 0;
			for (int up = i; up >= 0 && known; up = want[up].dir) known = want[up].changed <= last;
			if (known) {
				CHECK(is_right(i));
				finished++;
			} else if (want[i].changed > last && times[i] == 1) {
				CHECK(own_bytes(i));
				last_moment++;
			}
		}
		CHECK(!bufs);
	}
	renaming = small = 0;
	CHECK(finished > round * 5 && last_moment > round);
	printf("test-kfs: the phone stops (%d times)         ok\n", round);
}

static void incomplete(void)
{
	int refused = 0;
	srand(3);
	empty_disk(DISK_MAX);
	for (int i = 0; i < 120; i++) change();
	CHECK(start() == 0);
	const int all = count(top);
	const long needs = asked;
	memcpy(saved, disk, sizeof(disk));
	for (long n = 0; n < needs + 400; n++) {
		if (n < needs) fail_at = n;
		else bad_block = n - needs;
		if (start() == 0) {
			CHECK(count(top) == all);
		} else {
			CHECK(!count(top) && !top->d_inode->i_private && !held && !blocks_held);
			refused++;
		}
		fail_at = bad_block = -1;
		CHECK(!bufs && !memcmp(disk, saved, sizeof(disk)));
	}
	CHECK(refused >= needs);
	CHECK(start() == 0);
	compare();
	printf("test-kfs: all names or none (%d refused)      ok\n", refused);
}

/* ---- /etc ---------------------------------------------------------- */

/* kappara starts, and /etc is there before the disk is. */
static int start_etc(void)
{
	static struct file_ops kernels;
	CHECK(start() == 0);
	struct dentry *d = node(NULL, strcpy(kmalloc(8), "etc"), INODE_DIR);
	CHECK(vfs_mknod_regfile(d, strcpy(kmalloc(8), "motd"), &kernels, NULL));
	if (kfs_show_as(top, "etc", d) == 0) etc = d;
	else forget(d);
	return etc ? 0 : -1;
}

/* As dispadmin does it: all of the new text is there before it gets the name. */
static int save_text(struct dentry *dir, const char *text)
{
	(void)removed(dir, "c.new");
	if (dir->d_inode->i_fops->creat(dir->d_inode, "c.new") < 0) return -1;
	struct file *f = opened(child(dir, "c.new"), 0);
	long n = f->f_ops->write(f, text, strlen(text));
	closed(f);
	return n == (long)strlen(text) ? moved(dir, "c.new", dir, "c") : -1;
}

static void settings(void)
{
	static const char *const text[] = { "=TS", "=EEVDF", "=TS and more", "=EEVDF, again" };
	enum { TEXTS = sizeof(text) / sizeof(text[0]) };
	uint8_t got[64];
	struct inode *t, *e;

	/* An older kappara made the directory, with a file in it. */
	empty_disk(256);
	t = top->d_inode;
	CHECK(t->i_fops->mkdir(t, "etc") == 0 && save_text(child(top, "etc"), "old") == 0);
	CHECK(start_etc() == 0);
	CHECK(!count(top) && count(etc) == 2 && contents(child(etc, "c"), got, sizeof(got)) == 3);
	no_space_lost();
	/* Nobody gets the name of the kernel's file, or the name etc. */
	t = top->d_inode, e = etc->d_inode;
	CHECK(e->i_fops->creat(e, "motd") < 0 && e->i_fops->mkdir(e, "motd") < 0);
	CHECK(e->i_fops->unlink(e, "motd") < 0 && e->i_fops->rename(e, "motd", e, "m") < 0);
	CHECK(e->i_fops->rename(e, "c", e, "motd") < 0 && e->i_fops->rename(e, "c", t, "etc") < 0);
	CHECK(t->i_fops->creat(t, "etc") < 0 && t->i_fops->mkdir(t, "etc") < 0 && t->i_fops->rmdir(t, "etc") < 0);
	/* Everything else works as at any other place of the disk. */
	CHECK(e->i_fops->mkdir(e, "d") == 0 && moved(etc, "c", child(etc, "d"), "c") == 0);
	CHECK(moved(etc, "d", top, "d") == 0 && save_text(etc, "new") == 0);
	no_space_lost();
	CHECK(start_etc() == 0 && count(top) == 2 && count(etc) == 2 && child(child(top, "d"), "c"));
	CHECK(removed(etc, "c") == 0 && start_etc() == 0 && count(etc) == 1);
	no_space_lost();
	/* A file with the name etc stays, and there is no /etc on this disk. */
	empty_disk(256);
	CHECK(top->d_inode->i_fops->creat(top->d_inode, "etc") == 0);
	CHECK(start_etc() < 0 && count(top) == 1);
	no_space_lost();

	/* The phone stops at any write, from the first start on. */
	static long tried, n, all;	/* static: longjmp leaves them alone */
	static int any_order, done;
	for (any_order = 0; any_order < 8; any_order++)
		for (n = 0, all = 0; !all; n++) {
			srand((unsigned)(any_order * 1000 + n));
			empty_disk(256);
			memcpy(medium, disk, bd.bd_nblocks * BLK_SIZE);
			window  = any_order ? ON_THE_WAY : 0;
			stop_at = writes + n;
			done = -1;
			all = 1;
			if (setjmp(stopped)) all = 0;
			else {
				CHECK(start_etc() == 0);
				while (done + 1 < TEXTS) {
					CHECK(save_text(etc, text[done + 1]) == 0);
					done++;
				}
			}
			stop_at = -1;
			if (any_order) phone_stops();
			CHECK(start_etc() == 0);
			no_space_lost();
			struct dentry *c = child(etc, "c");
			long len = c ? contents(c, got, sizeof(got)) : 0;
			int is = -1;
			for (int i = 0; i < TEXTS; i++)
				if (c && len == (long)strlen(text[i]) && !memcmp(got, text[i], (size_t)len)) is = i;
			CHECK(c ? is >= 0 : any_order || done < 0);
			CHECK(any_order || is == done || is == done + 1);
			tried++;
		}
	printf("test-kfs: settings (stopped %ld times)        ok\n", tried);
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
		{ "convert", convert }, { "damage", damage }, { "rename", renames }, { "phone", phone },
		{ "incomplete", incomplete }, { "settings", settings },
	};
	for (unsigned i = 0; i < sizeof(part) / sizeof(part[0]); i++)
		if (argc < 2 || !strcmp(argv[1], part[i].name)) part[i].run();
	return 0;
}
