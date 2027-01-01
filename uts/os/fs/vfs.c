/*
 * uts/os/fs/vfs.c -- in-memory VFS + fd table + file-syscall dispatch
 * ================================================================
 *
 * Three jobs in one file:
 *
 *   1. Manage the in-memory dentry/inode tree (vfs_init, vfs_lookup,
 *      vfs_mkdir, vfs_mknod_chrdev).  Real filesystems will plug in
 *      next to this.
 *
 *   2. Drive the per-thread fd table.  fd_alloc / fd_free / fd_get
 *      operate on cur->fdt[], so each thread sees its own fds; spawn
 *      copies the parent's table over and bumps f_refs on every
 *      inherited file so a close in one thread doesn't free the
 *      file out from under the other.
 *
 *   3. Provide the sys_*_impl entry points that the syscall layer
 *      calls into.  These do the path lookup, find the file_ops via
 *      the inode, and dispatch.  Nothing in here knows anything
 *      about STREAMS -- that's all in stream_head.c behind a
 *      file_ops vtable.
 *
 * Path lookup
 * -----------
 *
 *     vfs_lookup("/dev/loop")
 *
 *     root  /         (INODE_DIR)
 *       |
 *      dev            (INODE_DIR)
 *       |  +-> "loop" component matches a child dentry
 *       v
 *      loop           (INODE_CHRDEV, i_rdev = its major and minor)
 *
 *   No symlinks, no fancy hashing yet -- linear sibling
 *   scan at each level.  The tree is tiny.
 *
 * open flow (in sys_open_impl)
 * ----------------------------
 *
 *   1. vfs_lookup(path)              -- dentry + inode
 *   2. allocate struct file          -- f_ops/f_inode from the inode
 *   3. call f_ops->open(file)        -- per-driver setup; e.g. the
 *                                       stream chrdev's open builds
 *                                       a head + driver stack and
 *                                       stashes stdata* in f_private
 *   4. fd_alloc(file)                -- pick a free fd, install
 *   5. return fd
 *
 * close, read, write, ioctl, putmsg, getmsg all just dispatch
 * through the file's f_ops.  If a method is NULL we return -1 --
 * later we will distinguish errno values (ENOSYS, etc.).
 */

#include <stddef.h>
#include <stdint.h>

#include "kappara/abi/syscall.h"
#include "kappara/core/atomic.h"
#include "kappara/fs/bdevsw.h"
#include "kappara/fs/blkdev.h"
#include "kappara/fs/buf.h"
#include "kappara/fs/kfs.h"
#include "kappara/io/cdevsw.h"
#include "kappara/core/kmem.h"
#include "kappara/core/printk.h"
#include "kappara/proc/sched.h"
#include "kappara/core/string.h"
#include "kappara/core/uaccess.h"
#include "kappara/fs/vfs.h"

/* The single chrdev file_ops table -- defined in uts/os/io/stream_head.c.
 * All STREAMS chrdev inodes hang their VFS dispatch off this one
 * vtable; the per-driver behavior is reached through cdevsw[MAJOR(rdev)]
 * inside the stream_*  methods.  See include/kappara/io/cdevsw.h. */
extern struct file_ops stream_fops;

/* ---- Root of the in-memory tree --------------------------------------- */

static struct dentry root_dentry;
static struct inode  root_inode;

/* ---- Types of file systems (ADR-0055) ---------------------------------- */

/* Every type that is in this kernel.  A new one gets a line here. */
struct vfssw vfssw[] = {
	{ "kfs", kfs_init, NULL },		/* kfs_init puts its functions here */
};
const int nfstype = sizeof(vfssw) / sizeof(vfssw[0]);

struct vfs *rootvfs;

int vfs_mount(const char *type, struct block_device *bd, struct dentry *dir)
{
	int i = 0;
	while (i < nfstype && kstrcmp(vfssw[i].vsw_name, type)) i++;
	struct vfs *v = i < nfstype ? kmalloc(sizeof(*v)) : NULL;
	if (!v) return -1;
	kmemset(v, 0, sizeof(*v));
	v->vfs_op           = vfssw[i].vsw_vfsops;
	v->vfs_vnodecovered = dir;
	v->vfs_fstype       = i;
	v->vfs_bdev         = bd;
	dir->d_inode->i_vfsp = v;	/* now, because the files of the disk take it from here */
	if (v->vfs_op->vfs_mount(v, dir, bd) < 0) {
		dir->d_inode->i_vfsp = NULL;
		kfree(v);
		return -1;
	}
	struct vfs **last = &rootvfs;
	while (*last) last = &(*last)->vfs_next;
	*last = v;
	return 0;
}

/* ---- Helpers ---------------------------------------------------------- */

static struct dentry *new_dentry(const char *name, struct inode *inode,
				 struct dentry *parent)
{
	struct dentry *d = kmalloc(sizeof(*d));
	if (!d)
		return NULL;
	d->d_name    = name;
	d->d_inode   = inode;
	d->d_parent  = parent;
	d->d_child   = NULL;
	d->d_sibling = parent ? parent->d_child : NULL;
	if (parent)
		parent->d_child = d;
	if (inode)
		inode->i_vfsp = parent ? parent->d_inode->i_vfsp : NULL;
	return d;
}

static struct inode *new_inode(enum inode_type t, struct file_ops *fops,
			       void *priv)
{
	struct inode *i = kmalloc(sizeof(*i));
	if (!i)
		return NULL;
	i->i_type    = t;
	i->i_fops    = fops;
	i->i_private = priv;
	i->i_rdev    = 0;
	i->i_vfsp    = NULL;	/* until new_dentry knows its directory */
	i->i_count   = 1;	/* the dentry that's about to be created
				 * holds this initial reference */
	return i;
}

static struct dentry *find_child(struct dentry *parent,
				 const char *name, size_t len)
{
	for (struct dentry *d = parent->d_child; d; d = d->d_sibling) {
		size_t dn = kstrlen(d->d_name);
		if (dn != len)
			continue;
		size_t i;
		for (i = 0; i < len; i++)
			if (d->d_name[i] != name[i])
				break;
		if (i == len)
			return d;
	}
	return NULL;
}

/* ---- Tree API --------------------------------------------------------- */

void vfs_init(void)
{
	root_inode.i_type    = INODE_DIR;
	root_inode.i_fops    = NULL;
	root_inode.i_private = NULL;

	root_dentry.d_name    = "/";
	root_dentry.d_inode   = &root_inode;
	root_dentry.d_parent  = &root_dentry;
	root_dentry.d_sibling = NULL;
	root_dentry.d_child   = NULL;

	for (int i = 0; i < nfstype; i++) vfssw[i].vsw_init(&vfssw[i], i);

	kprintf("vfs: rootfs ready\n");
}

struct dentry *vfs_next(struct dentry *d)
{
	if (d->d_child) return d->d_child;
	while (d != &root_dentry && !d->d_sibling) d = d->d_parent;
	return d->d_sibling;		/* the root has nothing beside it */
}

struct dentry *vfs_root(void)
{
	return &root_dentry;
}

struct dentry *vfs_lookup(const char *path)
{
	if (!path || path[0] != '/')
		return NULL;
	struct dentry *cur = &root_dentry;
	const char *p = path + 1;
	while (*p) {
		while (*p == '/')
			p++;
		if (!*p)
			break;
		const char *end = p;
		while (*end && *end != '/')
			end++;
		size_t len = (size_t)(end - p);
		if (cur->d_inode->i_type != INODE_DIR)
			return NULL;
		struct dentry *child = find_child(cur, p, len);
		if (!child)
			return NULL;
		cur = child;
		p = end;
	}
	return cur;
}

struct dentry *vfs_mkdir(struct dentry *parent, const char *name)
{
	struct inode *i = new_inode(INODE_DIR, NULL, NULL);
	return new_dentry(name, i, parent);
}

struct dentry *vfs_subdir(struct dentry *parent, const char *name, size_t len)
{
	struct dentry *d = find_child(parent, name, len);
	if (d) return d;
	char *copy = kmalloc(len + 1);
	if (!copy) return NULL;
	kmemcpy(copy, name, len);
	copy[len] = 0;
	return vfs_mkdir(parent, copy);
}

/* ---- Device files ------------------------------------------------------
 *
 * /dev is the one directory where device files are made and removed
 * (ADR-0018).  The kernel makes its own when it starts and notes each of
 * them; after that the system call mknod adds names there and unlink
 * takes them away.  The notes are what /etc/strsetup.conf shows, and what
 * `strsetup -i` makes again when a name is gone.
 */
#define DEVNOTE_MAX	40	/* device files that the kernel itself makes */
#define DEVNOTE_NAME	16
#define DEV_FILES_MAX	128	/* names in /dev: they take kernel memory */
#define DEV_NAME_MAX	27	/* as long as a name on kfs */

struct devnote {
	char            name[DEVNOTE_NAME];
	enum inode_type type;		/* INODE_CHRDEV or INODE_BLOCKDEV */
	uint32_t        rdev;
};

static struct devnote devnotes[DEVNOTE_MAX];
static unsigned       ndevnotes;
static struct dentry *devdir;

static struct file_ops blkdev_fops;
static struct file_ops devdir_fops;

struct dentry *vfs_mkdevdir(void)
{
	devdir = vfs_mkdir(vfs_root(), "dev");
	if (devdir && devdir->d_inode)
		devdir->d_inode->i_fops = &devdir_fops;
	return devdir;
}

/* A device file.  Its name goes to the heap, because unlink frees the
 * name of what it removes (vfs_remove_child). */
static struct dentry *new_devfile(struct dentry *parent, const char *name,
				  enum inode_type type, struct file_ops *fops,
				  uint32_t rdev)
{
	size_t len  = kstrlen(name);
	char  *copy = kmalloc(len + 1);
	struct inode *i = copy ? new_inode(type, fops, NULL) : NULL;
	if (!i) {
		kfree(copy);
		return NULL;
	}
	kmemcpy(copy, name, len + 1);
	i->i_rdev = rdev;
	struct dentry *d = new_dentry(copy, i, parent);
	if (!d) {
		kfree(i);
		kfree(copy);
	}
	return d;
}

/* What the kernel makes in /dev when it starts is noted for strsetup. */
static void devnote_add(const char *name, enum inode_type type, uint32_t rdev)
{
	if (ndevnotes == DEVNOTE_MAX || kstrlen(name) >= DEVNOTE_NAME) {
		kprintf("vfs: /dev/%s is not in /etc/strsetup.conf\n", name);
		return;
	}
	struct devnote *n = &devnotes[ndevnotes++];
	kmemcpy(n->name, name, kstrlen(name) + 1);
	n->type = type;
	n->rdev = rdev;
}

struct dentry *vfs_mknod_chrdev(struct dentry *parent, const char *name,
				uint32_t rdev)
{
	if (!parent) return NULL;
	if (!cdev_lookup(MAJOR(rdev))) {
		kprintf("vfs_mknod_chrdev: '%s': no driver at major %u\n",
			name, MAJOR(rdev));
		return NULL;
	}
	struct dentry *d = new_devfile(parent, name, INODE_CHRDEV,
				       &stream_fops, rdev);
	if (d && parent == devdir)
		devnote_add(name, INODE_CHRDEV, rdev);
	return d;
}

/* ---- block-device file_ops -- read/write through the buffer cache --- */

/* Per-open cursor: a single byte offset that read/write/seek share. */
struct blkdev_cursor {
	uint64_t pos;
};

static int blkdev_open(struct file *f)
{
	/* The file can have any numbers (ADR-0018).  The driver must be
	 * there, and it must know the disk. */
	dev_t dev = f->f_inode->i_rdev;
	struct bdev_entry *e = bdev_lookup(MAJOR(dev));
	if (!e || (e->d_open && e->d_open(MINOR(dev)) < 0)) {
		kprintf("blkdev_open: no disk with the numbers %u, %u\n",
			MAJOR(dev), MINOR(dev));
		return -1;
	}
	struct blkdev_cursor *c = kmalloc(sizeof(*c));
	if (!c) return -1;
	c->pos = 0;
	f->f_private = c;
	return 0;
}

static int blkdev_close(struct file *f)
{
	if (f->f_private) kfree(f->f_private);
	f->f_private = NULL;
	return bflush(f->f_inode->i_rdev);
}

/* Walk arbitrary byte ranges by going block-at-a-time through
 * bread.  No alignment assumptions on the user buffer: we copy
 * partial leading/trailing blocks through bp->b_data.  Tail-EOF
 * is signalled by returning 0; partial-success returns the bytes
 * actually transferred. */
static long blkdev_read(struct file *f, void *buf, size_t len)
{
	struct blkdev_cursor *c = f->f_private;
	dev_t dev = f->f_inode->i_rdev;

	size_t done = 0;
	uint8_t *out = buf;
	while (done < len) {
		uint64_t blkno  = c->pos / BLK_SIZE;
		uint32_t inblk  = (uint32_t)(c->pos % BLK_SIZE);
		struct buf *bp = bread(dev, blkno);
		if (!bp) {
			/* Driver bounce -- treat as EOF rather than -1 so
			 * `cat` walks off the end cleanly. */
			break;
		}
		size_t n = BLK_SIZE - inblk;
		if (n > len - done) n = len - done;
		long bad = copy_to_caller(out + done, (uint8_t *)bp->b_data + inblk, n);
		brelse(bp);
		if (bad) return done ? (long)done : -1;
		done   += n;
		c->pos += n;
	}
	return (long)done;
}

static long blkdev_write(struct file *f, const void *buf, size_t len)
{
	struct blkdev_cursor *c = f->f_private;
	dev_t dev = f->f_inode->i_rdev;

	size_t done = 0;
	const uint8_t *in = buf;
	while (done < len) {
		uint64_t blkno  = c->pos / BLK_SIZE;
		uint32_t inblk  = (uint32_t)(c->pos % BLK_SIZE);
		size_t n = BLK_SIZE - inblk;
		if (n > len - done) n = len - done;

		struct buf *bp;
		if (inblk == 0 && n == BLK_SIZE) {
			/* Full-block overwrite: skip the read; just stamp
			 * the cache slot and bwrite it. */
			bp = getblk(dev, blkno);
			if (!bp) break;
		} else {
			/* Read-modify-write for partial blocks. */
			bp = bread(dev, blkno);
			if (!bp) break;
		}
		if (copy_from_caller((uint8_t *)bp->b_data + inblk, in + done, n) < 0) {
			/* Part of it may be in the buffer already: forget it. */
			bp->b_flags &= ~B_VALID;
			brelse(bp);
			return done ? (long)done : -1;
		}
		bp->b_flags |= B_VALID;
		if (bwrite(bp) < 0) break;
		done   += n;
		c->pos += n;
	}
	return (long)done;
}

static long blkdev_seek(struct file *f, long offset, int whence)
{
	struct blkdev_cursor *c = f->f_private;
	long newpos;
	switch (whence) {
	case 0: newpos = offset; break;			/* SEEK_SET */
	case 1: newpos = (long)c->pos + offset; break;	/* SEEK_CUR */
	default: return -1;	/* SEEK_END needs a size; later */
	}
	if (newpos < 0) return -1;
	c->pos = (uint64_t)newpos;
	return newpos;
}

static struct file_ops blkdev_fops = {
	.name  = "blkdev",
	.open  = blkdev_open,
	.close = blkdev_close,
	.read  = blkdev_read,
	.write = blkdev_write,
	.seek  = blkdev_seek,
};

struct dentry *vfs_mknod_blkdev(struct dentry *parent, const char *name,
				uint32_t rdev)
{
	if (!parent) return NULL;
	if (!bdev_lookup(MAJOR(rdev))) {
		kprintf("vfs_mknod_blkdev: '%s': no driver at major %u\n",
			name, MAJOR(rdev));
		return NULL;
	}
	struct dentry *d = new_devfile(parent, name, INODE_BLOCKDEV,
				       &blkdev_fops, rdev);
	if (d && parent == devdir)
		devnote_add(name, INODE_BLOCKDEV, rdev);
	return d;
}

/* ---- /dev as a directory: mknod and unlink ------------------------------ */

static unsigned dev_files(void)
{
	unsigned n = 0;
	for (struct dentry *c = devdir->d_child; c; c = c->d_sibling) n++;
	return n;
}

/* mknod makes the file whatever the numbers are, as Unix does: a wrong
 * number shows at the open (stream_open, blkdev_open). */
static int dev_mknod(struct inode *dir, const char *name, unsigned mode,
		     uint32_t rdev)
{
	(void)dir;
	size_t len = kstrlen(name);
	if (len > DEV_NAME_MAX || !kstrcmp(name, ".") || !kstrcmp(name, ".."))
		return -1;
	if (find_child(devdir, name, len))
		return -1;			/* the name is taken */
	if (dev_files() >= DEV_FILES_MAX) {
		kprintf("sys_mknod: /dev is full (%u names)\n",
			(unsigned)DEV_FILES_MAX);
		return -1;
	}
	if ((mode & S_IFMT) == S_IFCHR)
		return new_devfile(devdir, name, INODE_CHRDEV, &stream_fops,
				   rdev) ? 0 : -1;
	if ((mode & S_IFMT) == S_IFBLK)
		return new_devfile(devdir, name, INODE_BLOCKDEV, &blkdev_fops,
				   rdev) ? 0 : -1;
	return -1;				/* no other kind of file */
}

/* Only the name goes.  Who has the device open keeps it: the open file
 * holds the inode (vfs_iput in vfs_remove_child). */
static int dev_unlink(struct inode *dir, const char *name)
{
	(void)dir;
	struct dentry *d = find_child(devdir, name, kstrlen(name));
	if (!d || !d->d_inode)
		return -1;
	enum inode_type t = d->d_inode->i_type;
	return (t == INODE_CHRDEV || t == INODE_BLOCKDEV) ? 0 : -1;
}

static struct file_ops devdir_fops = {
	.mknod  = dev_mknod,
	.unlink = dev_unlink,
};

/* ---- The text of /etc/strsetup.conf --------------------------------------- */

struct text {
	char  *out;
	size_t cap, len;
};

static void text_str(struct text *t, const char *s)
{
	while (*s && t->len < t->cap)
		t->out[t->len++] = *s++;
}

/* s, and spaces up to the column. */
static void text_col(struct text *t, const char *s, size_t width)
{
	size_t start = t->len;
	text_str(t, s);
	do text_str(t, " "); while (t->len - start < width && t->len < t->cap);
}

static void text_dec(struct text *t, unsigned v)
{
	char tmp[12];
	int  i = 0;
	if (v == 0) tmp[i++] = '0';
	while (v) { tmp[i++] = (char)('0' + v % 10); v /= 10; }
	while (i && t->len < t->cap) t->out[t->len++] = tmp[--i];
}

/* One line for each device file that the kernel made in /dev: the driver,
 * the file, c or b, and the device's number or the word clone.  A program
 * finds the driver's number by its name in /proc/streams.  Returns the
 * length of the text. */
size_t vfs_devtab_text(char *out, size_t cap)
{
	struct text t = { .out = out, .cap = cap };
	text_str(&t,
	    "# The device files that the kernel makes in /dev when it starts.\n"
	    "# strsetup -i makes those that are missing.  The kernel writes\n"
	    "# this list at every open, so it cannot be edited.\n"
	    "#\n"
	    "# driver   file              kind  device\n");
	for (unsigned i = 0; i < ndevnotes; i++) {
		const struct devnote *n = &devnotes[i];
		unsigned major = MAJOR(n->rdev), minor = MINOR(n->rdev);
		int clone = n->type == INODE_CHRDEV && major == CDEV_MAJ_CLONE;
		const char *driver = "?";
		if (n->type == INODE_BLOCKDEV) {
			struct bdev_entry *e = bdev_lookup(major);
			if (e) driver = e->name;
		} else {
			struct cdev_entry *e = cdev_lookup(clone ? minor : major);
			if (e) driver = e->name;
		}
		text_col(&t, driver, 11);
		text_str(&t, "/dev/");
		text_col(&t, n->name, 13);
		text_col(&t, n->type == INODE_BLOCKDEV ? "b" : "c", 6);
		if (clone) text_str(&t, "clone");
		else       text_dec(&t, minor);
		text_str(&t, "\n");
	}
	return t.len;
}

struct dentry *vfs_mknod_regfile(struct dentry *parent, const char *name,
				 struct file_ops *fops, void *priv)
{
	struct inode *i = new_inode(INODE_REG, fops, priv);
	return new_dentry(name, i, parent);
}

/* ---- Visualisation --------------------------------------------------- */

static const char *type_tag(enum inode_type t)
{
	switch (t) {
	case INODE_DIR:    return "dir";
	case INODE_CHRDEV: return "chr";
	case INODE_REG:     return "reg";
	case INODE_BLOCKDEV: return "blk";
	default:           return "?";
	}
}

static void dump_one(struct dentry *d, int depth)
{
	for (int i = 0; i < depth; i++)
		kprintf("  ");

	int is_dir   = d->d_inode && d->d_inode->i_type == INODE_DIR;
	int name_is_root = (d->d_name[0] == '/' && d->d_name[1] == '\0');

	kprintf("%s%s  [%s]\n",
		d->d_name,
		(is_dir && !name_is_root) ? "/" : "",
		d->d_inode ? type_tag(d->d_inode->i_type) : "?");

	if (is_dir) {
		for (struct dentry *c = d->d_child; c; c = c->d_sibling)
			dump_one(c, depth + 1);
	}
}

void vfs_dump_tree(struct dentry *d)
{
	if (!d) d = vfs_root();
	kprintf("filesystem:\n");
	dump_one(d, 0);
}

/* A list on its way to the caller of ls or ll, a piece at a time. */
struct listing {
	char   *out;
	size_t  cap, sent, held;
	int     bad;
	char    buf[128];
};

static size_t list_room(const struct listing *l)
{
	return l->cap - l->sent - l->held;
}

static void list_flush(struct listing *l)
{
	if (copy_to_caller(l->out + l->sent, l->buf, l->held) < 0) l->bad = 1;
	l->sent += l->held;
	l->held  = 0;
}

static void list_char(struct listing *l, char c)
{
	if (!list_room(l)) return;
	l->buf[l->held++] = c;
	if (l->held == sizeof(l->buf)) list_flush(l);
}

static void list_str(struct listing *l, const char *s)
{
	while (*s) list_char(l, *s++);
}

/* v in decimal, with spaces in front up to width. */
static void list_dec(struct listing *l, unsigned long v, int width)
{
	char tmp[24];
	int  i = 0;
	if (v == 0) tmp[i++] = '0';
	while (v) { tmp[i++] = (char)('0' + v % 10); v /= 10; }
	for (; width > i; width--) list_char(l, ' ');
	while (i) list_char(l, tmp[--i]);
}

static long list_end(struct listing *l)
{
	list_flush(l);
	return l->bad ? -1 : (long)l->sent;
}

long vfs_listdir(struct dentry *dir, char *out, size_t cap)
{
	if (!dir || !dir->d_inode || dir->d_inode->i_type != INODE_DIR)
		return -1;
	struct listing l = { .out = out, .cap = cap };
	for (struct dentry *c = dir->d_child; c; c = c->d_sibling) {
		if (kstrlen(c->d_name) + 1 > list_room(&l))
			break;	/* only whole names */
		list_str(&l, c->d_name);
		list_char(&l, '\n');
	}
	return list_end(&l);
}

static const char *type_tag_short(enum inode_type t)
{
	switch (t) {
	case INODE_DIR:    return "dir";
	case INODE_CHRDEV: return "chr";
	case INODE_REG:     return "reg";
	case INODE_BLOCKDEV: return "blk";
	}
	return "?";
}

long vfs_listdir_long(struct dentry *dir, char *out, size_t cap)
{
	if (!dir || !dir->d_inode || dir->d_inode->i_type != INODE_DIR)
		return -1;
	/* One byte stays free, for the caller's NUL. */
	struct listing l = { .out = out, .cap = cap ? cap - 1 : 0 };
	for (struct dentry *c = dir->d_child; c && list_room(&l); c = c->d_sibling) {
		struct inode *ino = c->d_inode;
		list_str(&l, ino ? type_tag_short(ino->i_type) : "?");
		list_char(&l, ' ');
		/* Real Unix ls -l replaces the size column with "M, N"
		 * for character special files -- the major+minor dev_t
		 * tuple that selects the driver in cdevsw[].  Same here. */
		if (ino && (ino->i_type == INODE_CHRDEV ||
			    ino->i_type == INODE_BLOCKDEV)) {
			list_dec(&l, MAJOR(ino->i_rdev), 4);
			list_char(&l, ',');
			list_dec(&l, MINOR(ino->i_rdev), 3);
		} else {
			struct vattr va = { 0 };
			if (ino && ino->i_type == INODE_REG && ino->i_fops && ino->i_fops->getattr)
				(void)ino->i_fops->getattr(ino, &va);	/* an error leaves the 0 */
			list_dec(&l, va.va_size, 8);
		}
		list_char(&l, ' ');
		list_str(&l, c->d_name);
		list_char(&l, '\n');
	}
	return list_end(&l);
}

/* ---- fd table --------------------------------------------------------- */

/* Per-thread fdt lives in struct kthread (KT_FD_MAX slots).  The
 * symbols below operate on whichever thread is currently scheduled,
 * which is the right thing for the syscall path. */

int fd_alloc(struct file *f)
{
	struct kthread *me = curthread;
	if (!me) return -1;
	for (int i = 0; i < KT_FD_MAX; i++) {
		if (!me->fdt[i]) {
			me->fdt[i] = f;
			return i;
		}
	}
	return -1;
}

void fd_free(int fd)
{
	struct kthread *me = curthread;
	if (!me || fd < 0 || fd >= KT_FD_MAX)
		return;
	me->fdt[fd] = NULL;
	me->fd_cloexec &= (uint16_t)~(1u << fd);
}

struct file *fd_get(int fd)
{
	struct kthread *me = curthread;
	if (!me || fd < 0 || fd >= KT_FD_MAX)
		return NULL;
	return me->fdt[fd];
}

/* ---- struct file reference counting -----------------------------------
 *
 * f_refs counts every fdt slot (across every thread) that still names
 * this struct file.  Threads share files via fork-style fd inheritance
 * (kthread_inherit_fds), so the same struct file is reachable from
 * multiple CPUs at once and concurrent close() / dup() races on the
 * counter.
 *
 * Discipline:
 *   * Initialisation: plain store of 1 at struct creation time,
 *     BEFORE the pointer is published to a fdt slot.  Safe because
 *     no other CPU can see f yet.
 *   * Incrementing an existing reference (dup, fd inherit): file_get(f).
 *   * Decrementing a reference: file_put(f).  When file_put drives
 *     the count to zero it is the unique cleanup observer and runs
 *     close + vfs_iput + kfree.
 *
 * Both helpers route through atomic_inc / atomic_dec_and_test in
 * include/kappara/core/atomic.h -- never write raw `f->f_refs++` or
 * `--f->f_refs`, those lose updates under SMP and have driven at
 * least one panic into this tree already. */
static void file_get(struct file *f)
{
	if (!f) return;
	atomic_inc(&f->f_refs);
}

static void file_put(struct file *f)
{
	if (!f) return;
	if (!atomic_dec_and_test(&f->f_refs))
		return;
	/* We drove f_refs from 1 to 0; nobody else can reach *f. */
	if (f->f_ops && f->f_ops->close)
		f->f_ops->close(f);
	/* Drop the inode reference acquired by sys_open_impl.  If this
	 * was the last reference -- and the name has already been
	 * unlinked -- vop_inactive runs now and the inode is freed. */
	vfs_iput(f->f_inode);
	kfree(f);
}

void kthread_inherit_fds(struct kthread *child, const struct kthread *parent)
{
	if (!child || !parent) return;
	/* Parent's fdt is only touched by the parent thread (== curthread,
	 * the caller).  Child isn't dispatched yet so its fdt has no
	 * other observers.  The only piece that needs atomicity is the
	 * shared f_refs counter -- different exec'd / spawned children
	 * across CPUs race here. */
	for (int i = 0; i < KT_FD_MAX; i++) {
		struct file *f = parent->fdt[i];
		child->fdt[i] = f;
		file_get(f);		/* no-op on NULL */
	}
	child->fd_cloexec = parent->fd_cloexec;
}

/* The files that a new program does not get.  Its starter has them all still,
 * so none of them is closed for good here. */
void vfs_close_on_exec(struct kthread *t)
{
	for (int i = 0; i < KT_FD_MAX; i++) {
		if (!(t->fd_cloexec & (1u << i))) continue;
		struct file *f = t->fdt[i];
		t->fdt[i] = NULL;
		if (f) file_put(f);
	}
	t->fd_cloexec = 0;
}

/* Called from kthread_exit on the dying thread.  Releases every fd
 * the thread still holds, so exiting cleanly is enough to close any
 * pipe ends or open files the thread inherited or opened. */
void vfs_drain_fds(struct kthread *t)
{
	if (!t) return;
	for (int i = 0; i < KT_FD_MAX; i++) {
		struct file *f = t->fdt[i];
		if (!f) continue;
		t->fdt[i] = NULL;
		file_put(f);
	}
}

/* ---- Syscall entry points -------------------------------------------- */

int sys_open_impl(const char *path, int flags)
{
	char kpath[128];
	const char *p;
	if (syscall_from_user) {
		if (strncpy_from_user(kpath, path, sizeof(kpath)) < 0) {
			kprintf("sys_open: rejected user path pointer\n");
			return -1;
		}
		p = kpath;
	} else {
		if (!path)
			return -1;
		p = path;
	}
	/* Resolve "." / "nvme" / "./foo" against the calling process's
	 * cwd before vfs_lookup, which only understands absolute
	 * paths.  Kernel-internal callers passing "/dev/tty0" et al
	 * are absolute and pass through unchanged. */
	char resolved[128];
	const char *rp = resolve_path_kva(p, resolved, sizeof(resolved));
	if (!rp) {
		kprintf("sys_open: path too long after cwd join: '%s'\n", p);
		return -1;
	}
	p = rp;
	struct dentry *d = vfs_lookup(p);
	if (!d) {
		kprintf("sys_open: ENOENT '%s'\n", p);
		return -1;
	}
	struct inode *ino = d->d_inode;
	if (!ino->i_fops || !ino->i_fops->open) {
		kprintf("sys_open: '%s' has no open op\n", p);
		return -1;
	}

	struct file *f = kmalloc(sizeof(*f));
	if (!f)
		return -1;
	/* Pin the inode for as long as the open file holds it.  The
	 * matching vfs_iput is in file_put when the last close drops
	 * f_refs to 0 -- unlink between now and then sees i_count > 1
	 * and only removes the name. */
	vfs_iget(ino);
	f->f_ops     = ino->i_fops;
	f->f_inode   = ino;
	f->f_private = NULL;
	f->f_refs    = 1;
	f->f_flags   = flags;

	if (f->f_ops->open(f) < 0) {
		vfs_iput(ino);
		kfree(f);
		return -1;
	}

	int fd = fd_alloc(f);
	if (fd < 0) {
		if (f->f_ops->close)
			f->f_ops->close(f);
		vfs_iput(ino);
		kfree(f);
		return -1;
	}
	return fd;
}

/*
 * Resolve a path into (parent dentry, basename).  Used by every
 * "operate on a name in a directory" syscall (creat, mkdir, unlink,
 * rmdir).  Copies the user pointer if syscall_from_user is set, and
 * joins a relative path to the caller's cwd, as sys_open does.  The
 * full path goes into pathbuf, with *base pointing into it, and the
 * parent's name into dirbuf.
 */
static int resolve_parent(const char *path, char *dirbuf, size_t dirsz,
			  const char **base_out, char *pathbuf,
			  size_t pathsz)
{
	char given[128];
	const char *p = path;
	if (syscall_from_user) {
		if (strncpy_from_user(given, path, sizeof(given)) < 0)
			return -1;
		p = given;
	}
	p = resolve_path_kva(p, pathbuf, pathsz);
	if (!p || p[0] != '/') return -1;

	const char *last = p;
	for (const char *q = p; *q; q++)
		if (*q == '/') last = q;
	size_t dirlen = (size_t)(last - p);
	if (dirlen == 0) dirlen = 1;
	if (dirlen >= dirsz) return -1;
	for (size_t i = 0; i < dirlen; i++) dirbuf[i] = p[i];
	dirbuf[dirlen] = '\0';
	*base_out = last + 1;
	return 0;
}

int sys_mkdir_impl(const char *path)
{
	char dirbuf[128], pathbuf[128];
	const char *base;
	if (resolve_parent(path, dirbuf, sizeof(dirbuf), &base,
			   pathbuf, sizeof(pathbuf)) < 0) {
		kprintf("sys_mkdir: bad path\n");
		return -1;
	}
	if (!*base) return -1;
	struct dentry *d = vfs_lookup(dirbuf);
	if (!d || !d->d_inode) return -1;
	struct inode *parent = d->d_inode;
	if (parent->i_type != INODE_DIR || !parent->i_fops ||
	    !parent->i_fops->mkdir)
		return -1;
	return parent->i_fops->mkdir(parent, base);
}

/* System V Release 4's mknod(path, mode, dev).  The directory decides: only
 * /dev has the operation (ADR-0018). */
int sys_mknod_impl(const char *path, unsigned mode, uint32_t dev)
{
	char dirbuf[128], pathbuf[128];
	const char *base;
	if (resolve_parent(path, dirbuf, sizeof(dirbuf), &base,
			   pathbuf, sizeof(pathbuf)) < 0)
		return -1;
	if (!*base) return -1;
	struct dentry *d = vfs_lookup(dirbuf);
	if (!d || !d->d_inode) return -1;
	struct inode *parent = d->d_inode;
	if (parent->i_type != INODE_DIR || !parent->i_fops ||
	    !parent->i_fops->mknod)
		return -1;		/* device files are made in /dev */
	return parent->i_fops->mknod(parent, base, mode, dev);
}

int sys_unlink_impl(const char *path)
{
	char dirbuf[128], pathbuf[128];
	const char *base;
	if (resolve_parent(path, dirbuf, sizeof(dirbuf), &base,
			   pathbuf, sizeof(pathbuf)) < 0)
		return -1;
	if (!*base) return -1;
	struct dentry *d = vfs_lookup(dirbuf);
	if (!d || !d->d_inode) return -1;
	struct inode *parent = d->d_inode;
	if (!parent->i_fops || !parent->i_fops->unlink) {
		kprintf("sys_unlink: '%s' has no unlink op\n", dirbuf);
		return -1;
	}
	int rc = parent->i_fops->unlink(parent, base);
	if (rc == 0)
		vfs_remove_child(d, base);
	return rc;
}

int sys_rmdir_impl(const char *path)
{
	char dirbuf[128], pathbuf[128];
	const char *base;
	if (resolve_parent(path, dirbuf, sizeof(dirbuf), &base,
			   pathbuf, sizeof(pathbuf)) < 0)
		return -1;
	if (!*base) return -1;
	struct dentry *d = vfs_lookup(dirbuf);
	if (!d || !d->d_inode) return -1;
	struct inode *parent = d->d_inode;
	if (!parent->i_fops || !parent->i_fops->rmdir) {
		kprintf("sys_rmdir: '%s' has no rmdir op\n", dirbuf);
		return -1;
	}
	int rc = parent->i_fops->rmdir(parent, base);
	if (rc == 0)
		vfs_remove_child(d, base);
	return rc;
}

/*
 * rename(2), which 4.2BSD had first (ADR-0035).  The file system changes the names on its disk, and
 * then they change here.  Whoever has one of the two files open keeps it, as with unlink.
 */
int sys_rename_impl(const char *from, const char *to)
{
	char dir1[128], path1[128], dir2[128], path2[128];
	const char *name, *as;
	if (resolve_parent(from, dir1, sizeof(dir1), &name, path1, sizeof(path1)) < 0
	 || resolve_parent(to, dir2, sizeof(dir2), &as, path2, sizeof(path2)) < 0
	 || !*name || !*as)
		return -1;
	struct dentry *a = vfs_lookup(dir1), *b = vfs_lookup(dir2);
	struct dentry *d = a ? find_child(a, name, kstrlen(name)) : NULL;
	if (!d || !b || b->d_inode->i_type != INODE_DIR) return -1;
	struct dentry *old = find_child(b, as, kstrlen(as));
	if (d == old) return 0;
	for (struct dentry *up = b; up != &root_dentry; up = up->d_parent)
		if (up == d) return -1;		/* a directory cannot go into itself */
	struct file_ops *ops = a->d_inode->i_fops;
	if (b->d_inode->i_fops != ops) return -EXDEV;
	if (!ops || !ops->rename) return -1;

	size_t len  = kstrlen(as) + 1;
	char  *copy = kmalloc(len);		/* before the disk changes */
	if (!copy) return -1;
	kmemcpy(copy, as, len);
	int rc = ops->rename(a->d_inode, name, b->d_inode, as);
	if (rc < 0) {
		kfree(copy);
		return rc;
	}
	if (old) vfs_remove_child(b, as);
	struct dentry **link = &a->d_child;
	while (*link != d) link = &(*link)->d_sibling;
	*link = d->d_sibling;
	kfree((void *)(uintptr_t)d->d_name);
	d->d_name    = copy;
	d->d_parent  = b;
	d->d_sibling = b->d_child;
	b->d_child   = d;
	return 0;
}

/* The deepest go first, without recursion: a disk can have more directories in each other than
 * a kernel stack has room for. */
void vfs_empty(struct dentry *top)
{
	struct dentry *d = top;
	for (;;) {
		while (d->d_child) d = d->d_child;
		if (d == top) return;
		struct dentry *up = d->d_parent;
		up->d_child = d->d_sibling;
		vfs_iput(d->d_inode);
		kfree((void *)(uintptr_t)d->d_name);
		kfree(d);
		d = up;
	}
}

int vfs_remove_child(struct dentry *parent, const char *name)
{
	if (!parent || !parent->d_child) return -1;
	struct dentry **link = &parent->d_child;
	while (*link) {
		struct dentry *cur = *link;
		size_t i;
		for (i = 0; cur->d_name[i] && cur->d_name[i] == name[i]; i++)
			;
		if (cur->d_name[i] == '\0' && name[i] == '\0') {
			/* Splice out of the parent's child list. */
			*link = cur->d_sibling;
			/* Drop the dentry's reference to its inode --
			 * if no open file is holding it the inode goes
			 * away inside vfs_iput (vop_inactive frees
			 * i_private, then we kfree the inode).  Anyone
			 * who still has an fd on this inode keeps it
			 * alive until they close, matching the SVR4
			 * "removed-but-open" lifetime rule. */
			vfs_iput(cur->d_inode);
			/* d_name was kmalloc'd: via kfs_dup_name when the
			 * dirent was added, and in new_devfile for a
			 * device file.  Dentries with a literal name, like
			 * the root or /dev itself, are never passed to
			 * vfs_remove_child, so this is always slab
			 * memory. */
			kfree((void *)(uintptr_t)cur->d_name);
			kfree(cur);
			return 0;
		}
		link = &cur->d_sibling;
	}
	return -1;
}

/* ---- struct inode reference counting ---------------------------------
 *
 * i_count is the SVR4 v_count: one reference per dentry that names
 * the inode plus one per open struct file that has it.  Multi-CPU
 * concurrency arises in the same way as f_refs -- two threads each
 * closing the last file that holds the inode will race the
 * decrement.  Without atomicity one of the drops is lost (leak) or
 * both observers think they did the last drop and vop_inactive +
 * kfree runs twice (double free).  Route through atomic_inc /
 * atomic_dec_and_test; never write raw `++` / `--`. */
void vfs_iget(struct inode *ino)
{
	if (!ino) return;
	atomic_inc(&ino->i_count);
}

void vfs_iput(struct inode *ino)
{
	if (!ino) return;
	if (!atomic_dec_and_test(&ino->i_count))
		return;
	/* Last reference -- ask the FS to release whatever lived behind
	 * i_private (kfs_file, kfs_dir), then free the inode body. */
	if (ino->i_fops && ino->i_fops->inactive)
		ino->i_fops->inactive(ino);
	kfree(ino);
}

int sys_close_impl(int fd)
{
	struct file *f = fd_get(fd);
	if (!f)
		return -1;
	fd_free(fd);
	file_put(f);
	return 0;
}

/*
 * SVR4 dup: install a fresh reference to oldfd's file at the
 * lowest free fd slot.  file_get bumps the shared refcount; the
 * eventual close on either fd drops one ref.  Returns the new fd
 * or -1 on bad input / no free slot.
 */
int sys_dup_impl(int oldfd)
{
	struct file *f = fd_get(oldfd);
	if (!f) return -1;
	int newfd = fd_alloc(f);
	if (newfd < 0) return -1;
	file_get(f);
	return newfd;
}

/*
 * SVR4 dup2: replace newfd with a fresh ref to oldfd's file.
 *   - oldfd must reference a valid file
 *   - newfd must be in range [0, KT_FD_MAX)
 *   - newfd == oldfd is a no-op (return newfd)
 *   - if newfd was open, it is silently closed first
 *
 * Backs shell pipe redirection: shell builds a pipe(), then
 * dup2(pipe_end, 0 or 1) before sys_execve so the child
 * inherits the right stdin/stdout.
 */
int sys_dup2_impl(int oldfd, int newfd)
{
	if (newfd < 0 || newfd >= KT_FD_MAX) return -1;
	struct file *f = fd_get(oldfd);
	if (!f) return -1;
	if (oldfd == newfd) return newfd;

	struct file *old = fd_get(newfd);
	if (old) {
		fd_free(newfd);
		file_put(old);
	}
	struct kthread *me = curthread;
	if (!me) return -1;
	me->fdt[newfd] = f;
	file_get(f);
	return newfd;
}

/*
 * System V's fcntl.  Whether the calls wait belongs to the open file, so every
 * descriptor that dup made of it, and a child, sees the same.  FD_CLOEXEC
 * belongs to one descriptor.
 */
long sys_fcntl_impl(int fd, int cmd, long arg)
{
	struct file *f = fd_get(fd);
	struct kthread *me = curthread;
	if (!f) return -EBADF;
	const uint16_t bit = (uint16_t)(1u << fd);
	switch (cmd) {
	case F_GETFD:
		return me->fd_cloexec & bit ? FD_CLOEXEC : 0;
	case F_SETFD:
		if (arg & FD_CLOEXEC) me->fd_cloexec |= bit;
		else                  me->fd_cloexec &= (uint16_t)~bit;
		return 0;
	case F_GETFL:
		return f->f_flags & O_NONBLOCK;
	case F_SETFL:
		f->f_flags = (f->f_flags & ~O_NONBLOCK) | ((int)arg & O_NONBLOCK);
		return 0;
	}
	return -EINVAL;
}

/* ---- The record of read() and write(), for /proc/bio (ADR-0062) ------- */

/* The name of a file.  When it is longer than there is room, its end, after "...".  A file that was removed has none
 * any more. */
static void path_of(const struct inode *ino, char *to, size_t size)
{
	struct dentry *d = vfs_root();
	size_t at = size - 1, n;
	while (d && d->d_inode != ino) d = vfs_next(d);
	to[at] = 0;
	if (!d) to[--at] = '-';
	for (; d && d != vfs_root(); d = d->d_parent) {
		n = kstrlen(d->d_name);
		if (at < n + 4) {
			at -= 3;
			kmemcpy(to + at, "...", 3);
			break;
		}
		at -= n;
		kmemcpy(to + at, d->d_name, n);
		to[--at] = '/';
	}
	for (n = 0; at < size; ) to[n++] = to[at++];
}

/* A read() or a write() begins: who calls, which file, from which byte.  A stream has no blocks, so it is not noted.  A
 * pipe is one that has not even an inode. */
static __attribute__((noinline)) void bio_call(struct file *f, int fd, size_t len, int writes)
{
	struct inode *ino = f->f_inode;
	if (!ino || ino->i_type == INODE_CHRDEV || bio.calls == BIO_CALLS || bio.blocks == BIO_BLOCKS) return;
	const struct kthread *t = curthread;
	struct bio_call *c = &bio.call[bio.calls++];
	kmemcpy(c->who, t->comm, sizeof(c->who));
	path_of(ino, c->path, sizeof(c->path));
	c->ops    = f->f_ops;
	c->vfsp   = ino->i_vfsp;
	c->ino    = ino;
	c->pos    = f->f_ops->seek ? (uint64_t)f->f_ops->seek(f, 0, 1) : 0;
	c->len    = len;
	c->result = 0;
	c->tid    = (int)t->tid;
	c->fd     = fd;
	c->more   = 0;
	c->writes = (uint8_t)writes;
	c->open   = 1;
	bio.open++;
}

/* What is this block for?  NULL: the file itself has it.  Else one of the file system's words. */
static const char *bio_kind(struct inode *ino, uint64_t blkno)
{
	uint64_t bn, run;
	if (!ino->i_vfsp) return NULL;		/* the file is a disk */
	for (uint64_t lbn = 0; ino->i_fops->bmap && !ino->i_fops->bmap(ino, lbn, &bn, &run); lbn += run + 1)
		if (blkno >= bn && blkno <= bn + run) return NULL;
	return ino->i_vfsp->vfs_op->vfs_area(ino->i_vfsp, blkno, NULL);
}

/* It returns n.  A full record ends with the last call that is in it. */
static __attribute__((noinline)) long bio_return(long n)
{
	struct bio_call *c = bio_call_of(curthread);
	if (!c) return n;			/* it is in no record */
	for (struct bio_block *b = bio.block; b < bio.block + bio.blocks; b++)
		if (b->call == c - bio.call && b->fn != BIO_BFLUSH) b->kind = bio_kind(c->ino, b->blkno);
	c->result = n;
	c->open   = 0;
	if (!--bio.open && (bio.calls == BIO_CALLS || bio.blocks == BIO_BLOCKS)) bio.on = 0;
	return n;
}

long sys_read_impl(int fd, void *buf, size_t len)
{
	if (syscall_from_user && !user_ptr_ok(buf, len)) {
		kprintf("sys_read: rejected user buf %p len %lu\n",
			buf, (unsigned long)len);
		return -1;
	}
	struct file *f = fd_get(fd);
	if (!f || !f->f_ops->read)
		return -1;
	if (!bio.on) return f->f_ops->read(f, buf, len);
	bio_call(f, fd, len, 0);
	return bio_return(f->f_ops->read(f, buf, len));
}

long kread(struct file *f, void *kbuf, size_t len)
{
	int was = syscall_from_user;
	syscall_from_user = 0;
	long n = f->f_ops->read(f, kbuf, len);
	syscall_from_user = was;
	return n;
}

long sys_write_impl(int fd, const void *buf, size_t len)
{
	if (syscall_from_user && !user_ptr_ok(buf, len)) {
		kprintf("sys_write: rejected user buf %p len %lu\n",
			buf, (unsigned long)len);
		return -1;
	}
	struct file *f = fd_get(fd);
	if (!f || !f->f_ops->write)
		return -1;
	if (!bio.on) return f->f_ops->write(f, buf, len);
	bio_call(f, fd, len, 1);
	return bio_return(f->f_ops->write(f, buf, len));
}

long sys_ioctl_impl(int fd, int cmd, long arg)
{
	struct file *f = fd_get(fd);
	if (!f || !f->f_ops->ioctl)
		return -1;

	/* I_PUSH takes a (user) string pointer.  Copy the name into a
	 * local buffer so the ioctl handler can dereference safely
	 * without trusting the user pointer beyond a bounds check.
	 * I_POP / future integer ioctls pass through unchanged. */
	char kname[64];
	if (syscall_from_user && cmd == 1 /* I_PUSH */) {
		if (strncpy_from_user(kname,
				      (const char *)(uintptr_t)arg,
				      sizeof(kname)) < 0) {
			kprintf("sys_ioctl(I_PUSH): rejected user name ptr\n");
			return -1;
		}
		arg = (long)(uintptr_t)kname;
	}
	return f->f_ops->ioctl(f, cmd, arg);
}

long sys_putmsg_impl(int fd, const struct strbuf *c,
		     const struct strbuf *d, int flags)
{
	struct file *f = fd_get(fd);
	if (!f || !f->f_ops->putmsg)
		return -1;
	struct strbuf kc, kd;
	if ((c && copy_from_caller(&kc, c, sizeof(kc)) < 0) ||
	    (d && copy_from_caller(&kd, d, sizeof(kd)) < 0))
		return -1;
	return f->f_ops->putmsg(f, c ? &kc : NULL, d ? &kd : NULL, flags);
}

long sys_getmsg_impl(int fd, struct strbuf *c,
		     struct strbuf *d, int *flagsp)
{
	struct file *f = fd_get(fd);
	if (!f || !f->f_ops->getmsg)
		return -1;
	struct strbuf kc, kd;
	int kflags = 0;
	if ((c && copy_from_caller(&kc, c, sizeof(kc)) < 0) ||
	    (d && copy_from_caller(&kd, d, sizeof(kd)) < 0) ||
	    (flagsp && copy_from_caller(&kflags, flagsp, sizeof(kflags)) < 0))
		return -1;
	long r = f->f_ops->getmsg(f, c ? &kc : NULL, d ? &kd : NULL,
				  flagsp ? &kflags : NULL);
	if (r < 0)
		return r;
	if ((c && copy_to_caller(&c->len, &kc.len, sizeof(kc.len)) < 0) ||
	    (d && copy_to_caller(&d->len, &kd.len, sizeof(kd.len)) < 0) ||
	    (flagsp && copy_to_caller(flagsp, &kflags, sizeof(kflags)) < 0))
		return -1;
	return r;
}

long sys_seek_impl(int fd, long offset, int whence)
{
	struct file *f = fd_get(fd);
	if (!f || !f->f_ops->seek)
		return -1;
	return f->f_ops->seek(f, offset, whence);
}

int sys_creat_impl(const char *path)
{
	char dirbuf[128], pathbuf[128];
	const char *basename;
	if (resolve_parent(path, dirbuf, sizeof(dirbuf), &basename,
			   pathbuf, sizeof(pathbuf)) < 0) {
		kprintf("sys_creat: bad path\n");
		return -1;
	}
	if (!*basename) {
		kprintf("sys_creat: empty basename\n");
		return -1;
	}

	struct dentry *d = vfs_lookup(dirbuf);
	if (!d || !d->d_inode) {
		kprintf("sys_creat: parent '%s' not found\n", dirbuf);
		return -1;
	}
	struct inode *parent = d->d_inode;
	if (parent->i_type != INODE_DIR || !parent->i_fops ||
	    !parent->i_fops->creat) {
		kprintf("sys_creat: '%s' does not support create\n", dirbuf);
		return -1;
	}
	return parent->i_fops->creat(parent, basename);
}
