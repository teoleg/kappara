/*
 * include/kappara/fs/vfs.h -- minimal in-memory VFS + fd table
 * =========================================================
 *
 * What this is
 * ------------
 * The thinnest plausible Unix-style filesystem layer: an in-memory
 * tree of dentries and inodes, a file_ops vtable that file syscalls
 * dispatch through, and a fd table that holds open struct file
 * pointers.  Just enough to make sys_open("/dev/loop", 0) walk a
 * real path and find a character-special inode that wraps a
 * STREAMS driver, instead of looking drivers up by bare name.
 *
 * Today the only filesystem mounted at "/" is the in-memory rootfs
 * built at boot.  Eventually there will be ext-something, devfs,
 * procfs, etc. -- each providing its own dentry/inode/file_ops
 * implementation under this same shape.
 *
 *                +-----------+
 *                |   root /  |     dentry / inode (type=DIR)
 *                +-----+-----+
 *                      |
 *                +-----+-----+
 *                |   /dev    |     dentry / inode (type=DIR)
 *                +--+--+--+--+
 *                   |  |  |
 *                  loop console  ... character special files
 *                   |
 *           inode.i_type    = INODE_CHRDEV
 *           inode.i_fops    = &stream_fops
 *           inode.i_private = &loop_streamtab
 *
 * open("/dev/loop", 0) flow
 * -------------------------
 *   1. vfs_lookup("/dev/loop") walks the tree, returns the dentry
 *   2. allocate a struct file, set f_inode + f_ops from the inode
 *   3. call f_ops->open(file) -- for stream_fops this builds the
 *      stream head + driver stack, stashes stdata* in f_private
 *   4. fd_alloc returns the small int index
 *
 * read/write/ioctl/... just call file->f_ops->{read,write,...}.
 *
 * struct file
 * -----------
 *   f_ops      vtable picked up from the inode at open time
 *   f_inode    the inode opened
 *   f_private  per-open state (stream chrdev: struct stdata *)
 *   f_refs    refcount (dup-style sharing later)
 */

#ifndef KAPPARA_VFS_H
#define KAPPARA_VFS_H

#include <stddef.h>
#include <stdint.h>

#include "kappara/io/poll.h"
#include "kappara/io/stream_head.h"	/* struct strbuf */

enum inode_type {
	INODE_DIR     = 1,
	INODE_CHRDEV  = 2,
	INODE_REG     = 3,	/* regular file backed by a filesystem driver */
	INODE_BLOCKDEV = 4,	/* dev_t in i_rdev -> bdevsw[major]            */
};

struct file;
struct inode;
struct vfs;

/* What getattr says about a file or a directory: two of the members that System V's has. */
struct vattr {
	uint64_t va_nodeid;		/* the number of its inode; 0: it is in no file system */
	uint64_t va_size;		/* bytes */
};

struct file_ops {
	/* What /proc/layers calls the files with these functions when they are in no file system.  A file
	 * system has its name in vfssw[]. */
	const char *name;
	int   (*open)  (struct file *f);
	int   (*close) (struct file *f);
	long  (*read)  (struct file *f, void *buf, size_t len);
	long  (*write) (struct file *f, const void *buf, size_t len);
	long  (*ioctl) (struct file *f, int cmd, long arg);
	long  (*putmsg)(struct file *f, const struct strbuf *c,
			const struct strbuf *d, int flags);
	long  (*getmsg)(struct file *f, struct strbuf *c,
			struct strbuf *d, int *flagsp);
	long  (*seek)  (struct file *f, long offset, int whence);
	/* Which of `events` are true now?  They go to *revents.  When none is and `any`, some other
	 * file has something, is 0, *php gets the list of those who wait for this file.  0, or an
	 * error below zero.  As chpoll(9E): kappara/io/poll.h. */
	int   (*poll)  (struct file *f, short events, int any, short *revents,
			struct pollhead **php);
	/* Directory-side ops: create a regular file or a subdirectory
	 * named `name` under the inode `dir`.  Only meaningful on
	 * directory inodes whose underlying filesystem supports it. */
	int   (*creat) (struct inode *dir, const char *name);
	int   (*mkdir) (struct inode *dir, const char *name);
	int   (*unlink)(struct inode *dir, const char *name);
	int   (*rmdir) (struct inode *dir, const char *name);
	/* Give `name` in the directory `from` the name `as` in the directory
	 * `to`, which has the same operations.  What is there already goes.
	 * 0, -1, or -EXDEV when that is another disk. */
	int   (*rename)(struct inode *from, const char *name,
			struct inode *to, const char *as);
	/* Make a device file named `name` under `dir`: mode says character
	 * or block device (S_IFCHR, S_IFBLK), rdev holds its two numbers.
	 * Only /dev has it (ADR-0018). */
	int   (*mknod) (struct inode *dir, const char *name, unsigned mode,
			uint32_t rdev);
	/* BSD's VOP_BMAP: where on its disk is block `lbn` of this file or directory, and how many more of its
	 * blocks follow there in one piece?  0, or -1: it has no such block.  `bn` and `run` may be NULL.  Nothing
	 * is read from the disk for it. */
	int   (*bmap)  (struct inode *ino, uint64_t lbn, uint64_t *bn, uint64_t *run);
	/* System V's VOP_GETATTR: fill in *vap.  0, or -1.  It is asked about the inode, so nobody has to
	 * open the file for it.  System V also says who asks and what is wanted; kappara has no users, and
	 * both members are always filled in (ADR-0063). */
	int   (*getattr)(struct inode *ino, struct vattr *vap);
	/* SVR4 vop_inactive: called by vfs_iput when the inode's last
	 * reference drops.  The FS releases whatever lived behind
	 * i_private (kfs_file, kfs_dir, ...).  After this returns the
	 * VFS frees the inode itself. */
	void  (*inactive)(struct inode *ino);
};

/* sys_open / file open flags. */
#define O_TRUNC		0x01	/* size -> 0 on open */
#define O_NONBLOCK	0x80	/* a call that would have to wait answers -EAGAIN
				 * (ADR-0037).  System V's number. */

struct inode {
	enum inode_type   i_type;
	struct file_ops  *i_fops;
	void             *i_private;	/* dir/reg: FS-specific meta  */
	/* For CHRDEV inodes: the SVR4 device id.  MAJOR(i_rdev) indexes
	 * the cdevsw[]; MINOR distinguishes instances of the same
	 * driver (think /dev/tty0 vs /dev/tty1).  Unused for dirs and
	 * regular files. */
	uint32_t          i_rdev;
	/* System V's v_vfsp: the file system that it is in, or NULL.  A new file takes it from its
	 * directory (new_dentry), and vfs_mount gives it to the directory where a disk is mounted. */
	struct vfs       *i_vfsp;
	/* Reference count -- vnode.v_count in SVR4 terms.  Starts at 1
	 * (the dentry holds the inode).  Every open bumps it; every
	 * close drops it.  When it falls to 0, vfs_iput calls
	 * i_fops->inactive (vop_inactive) to release the FS-private
	 * data and then frees the inode itself.  This is the lifecycle
	 * model SVR4 used; Linux's separate dcache/inode refcounting
	 * is a different shape -- we don't need it here.
	 *
	 * Touched ONLY via vfs_iget / vfs_iput, which route through
	 * atomic_inc / atomic_dec_and_test in include/kappara/core/atomic.h
	 * so concurrent close() on multiple CPUs can't race the drop.
	 * Plain `++` / `--` is a bug.  See the matching contract on
	 * struct file::f_refs below. */
	int               i_count;
};

struct dentry {
	const char    *d_name;
	struct dentry *d_parent;
	struct dentry *d_sibling;	/* next child of d_parent */
	struct dentry *d_child;		/* first child (if dir)   */
	struct inode  *d_inode;
};

struct file {
	struct file_ops *f_ops;
	struct inode    *f_inode;
	void            *f_private;
	/* SVR4 f_count.  Number of fdt slots (across every thread)
	 * that still name this file.  Touched ONLY via file_get /
	 * file_put inside vfs.c -- those route through atomic_inc /
	 * atomic_dec_and_test (include/kappara/core/atomic.h) so
	 * concurrent dup() + close() on different CPUs can't lose an
	 * increment or both think they did the last drop.  Initial
	 * value is assigned plain at struct-creation time (no other
	 * CPU has the pointer yet). */
	int              f_refs;
	int              f_flags;	/* O_TRUNC, O_NONBLOCK: set by sys_open,
					 * and O_NONBLOCK by fcntl too */
};

/* ---- Tree management ------------------------------------------------- */

void           vfs_init(void);
struct dentry *vfs_root(void);
struct dentry *vfs_lookup(const char *path);
struct dentry *vfs_mkdir(struct dentry *parent, const char *name);

/* The directory with the first `len` letters of `name` in `parent`.  It is made when it is
 * not there yet. */
struct dentry *vfs_subdir(struct dentry *parent, const char *name, size_t len);
/* Create a character-device dentry.  `rdev` is the SVR4 dev_t --
 * MAJOR(rdev) must already be registered in cdevsw[] (see
 * cdevsw.h).  The VFS open path uses MAJOR(rdev) to find the
 * driver's streamtab; MINOR is passed to whatever driver-specific
 * open hook cares.  The inode's i_fops is set to a stock chrdev
 * vtable that funnels through STREAMS. */
struct dentry *vfs_mknod_chrdev(struct dentry *parent, const char *name,
				uint32_t rdev);

/* Make /dev, the one directory where the system call mknod makes device
 * files and unlink removes them (ADR-0018).  What vfs_mknod_chrdev and
 * vfs_mknod_blkdev put there is noted, and vfs_devtab_text writes those
 * notes as the text of /etc/strsetup.conf.  It returns the text's length. */
struct dentry *vfs_mkdevdir(void);
size_t         vfs_devtab_text(char *out, size_t cap);

/* Drop a block-device node into the VFS tree.  `rdev` is the
 * bdevsw (major, minor) the inode resolves to; reads/writes flow
 * through bread/bwrite + bdevsw[major].d_strategy.  Errors out if
 * the major isn't registered. */
struct dentry *vfs_mknod_blkdev(struct dentry *parent, const char *name,
				uint32_t rdev);

/* Same shape as mknod_chrdev but creates an INODE_REG -- used by
 * filesystem drivers (kfs today) to publish files they discovered
 * on disk.  priv typically points at the FS-specific metadata
 * (struct kfs_file *, etc.) the file_ops will dereference. */
struct dentry *vfs_mknod_regfile(struct dentry *parent, const char *name,
				 struct file_ops *fops, void *priv);

/* The one after `d` in a walk over the whole tree that begins with vfs_root(): first what is in a
 * directory, then what is beside it.  NULL: that was the last one. */
struct dentry *vfs_next(struct dentry *d);

/* Pretty-print the tree rooted at d (use vfs_root() for the whole fs).
 * Walks the dentry tree recursively; chrdev nodes get tagged with
 * their inode type so you can tell directories from device files. */
void           vfs_dump_tree(struct dentry *d);

/* Read into the kernel's memory, also during a system call of a program.
 * f_ops->read itself takes the address for one of the program then. */
long           kread(struct file *f, void *kbuf, size_t len);

/* Fill `out` with NUL-terminated names of children of dir, separated
 * by '\n'.  Returns bytes written (without trailing NUL) or -1.
 * Truncates if `out` is too small.  Used by SYS_ls. */
long           vfs_listdir(struct dentry *dir, char *out, size_t cap);

/* Like vfs_listdir but emits "TYPE SIZE NAME\n" rows (ls -l style)
 * where TYPE is one of dir/reg/chr.  SIZE is the file size for reg,
 * or 0 for dir/chr.  Used by SYS_lsl. */
long           vfs_listdir_long(struct dentry *dir, char *out, size_t cap);

/* ---- Types of file systems, and what is mounted (ADR-0055) ---------- */

/*
 * The tables of System V, with its names.  vfssw[] in uts/os/fs/vfs.c has a row for each type of file
 * system that is in this kernel.  vfs_init() calls the vsw_init of each row when kappara starts, and
 * that gives the row its functions.  rootvfs is the head of the list of what is mounted.
 *
 * System V has more members and more functions.  Here are those that somebody uses.
 */
struct block_device;

struct statvfs {				/* POSIX's names, <sys/statvfs.h> */
	unsigned long        f_frsize;		/* bytes in a block */
	uint64_t             f_blocks;		/* how many there are */
	uint64_t             f_bfree;		/* how many of them are free */
};

struct vfsops {					/* what a type can do */
	/* Show the files of `bd` under the directory `dir`, and set vfs_data.  0, or -1. */
	int (*vfs_mount)  (struct vfs *vfsp, struct dentry *dir, struct block_device *bd);
	int (*vfs_statvfs)(struct vfs *vfsp, struct statvfs *sp);
	/* What is this block for?  One of the words in vfs_areas; "file", when a file or a directory has it; or
	 * NULL, when it is not one of this file system.  `run` may be NULL; else it says how many more blocks of the
	 * same kind follow, as in bmap.  /proc/buf and /proc/extents ask (ADR-0057, ADR-0059), and no Unix is
	 * known that had this. */
	const char *(*vfs_area)(struct vfs *vfsp, uint64_t bn, uint64_t *run);
	const char *const *vfs_areas;		/* always in the same order, and NULL at the end */
	/* Which block has the inode with this number?  V7 has it as a macro, itod, inside the file system.
	 * Here it is a function of the type, for /proc/extents (ADR-0063). */
	uint64_t (*vfs_itod)(struct vfs *vfsp, uint64_t ino);
};

struct vfssw {					/* a type of file system */
	const char          *vsw_name;
	int                (*vsw_init)(struct vfssw *vswp, int fstype);
	struct vfsops       *vsw_vfsops;
};
extern struct vfssw vfssw[];
extern const int    nfstype;			/* how many rows vfssw[] has */

struct vfs {					/* one that is mounted */
	struct vfs          *vfs_next;		/* mounted after this one */
	struct vfsops       *vfs_op;
	struct dentry       *vfs_vnodecovered;	/* the directory it is mounted on */
	int                  vfs_fstype;	/* its row in vfssw[] */
	struct block_device *vfs_bdev;
	void                *vfs_data;		/* what its type knows about it */
};
/* System V's list begins with the file system of "/".  Here "/" is only in memory, so the first
 * one is the disk that was mounted first. */
extern struct vfs *rootvfs;

/* Mount the disk `bd` on the directory `dir`, as the type with this name.  -1: there is no such type,
 * or it cannot mount that disk. */
int           vfs_mount(const char *type, struct block_device *bd, struct dentry *dir);

/* ---- Inode lifecycle (SVR4 vnode v_count style) -------------------- */

/* Bump i_count to register a new reference (e.g. an open file).
 * Safe on NULL. */
void          vfs_iget(struct inode *ino);

/* Drop a reference.  When i_count falls to 0 the FS's inactive hook
 * is called to release i_private and the inode is freed.  Safe on
 * NULL. */
void          vfs_iput(struct inode *ino);

/* ---- fd table ------------------------------------------------------- */

int           fd_alloc(struct file *f);
void          fd_free(int fd);
struct file  *fd_get(int fd);

/* Close every fd still open in the dying thread.  Called from
 * kthread_exit; declared here so sched.c can call it without pulling
 * the per-thread fdt details into its headers. */
struct kthread;
void          vfs_drain_fds(struct kthread *t);
void          vfs_close_on_exec(struct kthread *t);

/* ---- Syscall implementations (dispatch through f_ops) --------------- */

int   sys_open_impl(const char *path, int flags);
int   sys_mkdir_impl(const char *path);
int   sys_mknod_impl(const char *path, unsigned mode, uint32_t dev);
int   sys_unlink_impl(const char *path);
int   sys_rename_impl(const char *from, const char *to);
long  sys_fcntl_impl(int fd, int cmd, long arg);

/* Resolve a path (absolute or relative) against the current
 * thread's vm_map->cwd into the supplied buffer.  Returns `out`
 * on success, or NULL if the result wouldn't fit.  Defined in
 * uts/os/proc/syscall.c.  Kernel-internal callers passing
 * absolute paths ("/dev/tty0") get them back unchanged. */
const char *resolve_path_kva(const char *path, char *out, size_t cap);
int   sys_rmdir_impl(const char *path);

/* VFS-level helper: remove the dentry named `name` from `parent`'s
 * child list.  Does not free the inode/dentry (memory leak for now);
 * just unlinks from the tree so lookups fail. */
int   vfs_remove_child(struct dentry *parent, const char *name);

/* Take everything below `top` out of the tree.  Nothing on a disk changes. */
void  vfs_empty(struct dentry *top);
int   sys_close_impl(int fd);
int   sys_dup_impl  (int oldfd);
int   sys_dup2_impl (int oldfd, int newfd);
long  sys_read_impl(int fd, void *buf, size_t len);
long  sys_write_impl(int fd, const void *buf, size_t len);
long  sys_ioctl_impl(int fd, int cmd, long arg);
long  sys_putmsg_impl(int fd, const struct strbuf *c,
		      const struct strbuf *d, int flags);
long  sys_getmsg_impl(int fd, struct strbuf *c,
		      struct strbuf *d, int *flagsp);

/* Anonymous STREAMS pipe.  Returns 0 and writes two fresh fds into
 * fds[2] (read end + write end -- both ends are actually bidirectional;
 * the names follow Unix convention).  Each end is a separate stdata
 * whose head_wq.q_next points at the peer's head_rq, so a write on
 * one side enqueues an mblk on the peer's read deferred list. */
long  sys_pipe_impl(int fds[2]);

int   sys_creat_impl(const char *path);
long  sys_seek_impl (int fd, long offset, int whence);

/* Whence constants matching POSIX. */
#define SEEK_SET	0
#define SEEK_CUR	1
#define SEEK_END	2

#endif
