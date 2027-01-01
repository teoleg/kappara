/*
 * include/kappara/io/cdevsw.h -- SVR4-style character-device switch
 *
 * In System V Unix, character drivers don't hang their entry points
 * off the inode the way Linux does.  Instead the kernel keeps a
 * cdevsw[] table indexed by major number; each entry holds the
 * driver's entry points (or, for a STREAMS driver, a streamtab *).
 * Opening a chrdev does:
 *
 *     dev_t  rdev = inode->i_rdev;
 *     entry = &cdevsw[MAJOR(rdev)];
 *     entry->open(MINOR(rdev), ...);
 *
 * The minor number lets a single driver back several /dev nodes
 * (think tty0..tty3).  Major number is the index; nothing else.
 *
 * What kappara stores
 * -------------------
 * Each cdev entry holds a name (for diagnostics + /dev mknod) and
 * the streamtab the driver registered with.  When the VFS opens a
 * chrdev inode it pulls the streamtab from cdevsw[major] and asks
 * stream_build to construct the queue stack.  Minor is currently
 * ignored by every driver -- there's only one /dev/console -- but
 * it's plumbed through so adding /dev/tty1 is a one-liner.
 *
 * SVR4 vs Linux
 * -------------
 *   Linux:  struct file_operations *f_op; lives on the inode, every
 *           chrdev is "a file with funny ops."
 *   SVR4:   cdevsw[major] is the registry; the inode just carries
 *           dev_t and the kernel does the lookup.  Drivers don't
 *           know they live on a VFS.
 *
 * We follow SVR4.
 */

#ifndef KAPPARA_CDEVSW_H
#define KAPPARA_CDEVSW_H

#include <stdint.h>

struct streamtab;

/* dev_t encoding: high 8 bits = major, low 24 = minor.  Plenty of
 * room for both at this scale; the split is just for clarity. */
typedef uint32_t dev_t;

#define MAJOR(d)	((unsigned)((d) >> 24))
#define MINOR(d)	((unsigned)((d) & 0x00ffffffu))
#define MKDEV(m, n)	(((dev_t)(m) << 24) | ((dev_t)(n) & 0x00ffffffu))

/* Reserved majors -- bumped as new drivers come up. */
#define CDEV_MAJ_LOOP		1
#define CDEV_MAJ_NULL		2
#define CDEV_MAJ_CONSOLE	3
#define CDEV_MAJ_KLOG		4
#define CDEV_MAJ_UPPER		5
#define CDEV_MAJ_DELAY		6
#define CDEV_MAJ_FBCON		7
#define CDEV_MAJ_PROC_PS	8	/* /proc/ps        */
#define CDEV_MAJ_PROC_MEM	9	/* /proc/meminfo   */
#define CDEV_MAJ_PROC_SLAB	10	/* /proc/slabinfo  */
#define CDEV_MAJ_PROC_STREAM	11	/* /proc/streams   */
#define CDEV_MAJ_PROC_FTRACE	12	/* /proc/ftrace    */
#define CDEV_MAJ_PROC_CPU	13	/* /proc/cpuload   */
#define CDEV_MAJ_TTY		14	/* /dev/tty0..tty7 -- multi-minor */
#define CDEV_MAJ_LO		15	/* /dev/lo0 -- loopback iface     */
#define CDEV_MAJ_ICMP		16	/* /dev/icmp -- ICMP echo device  */
#define CDEV_MAJ_PROC_NETIF	17	/* /proc/netif -- interface list  */
#define CDEV_MAJ_UDP		18	/* /dev/udp -- UDP TPI device     */
#define CDEV_MAJ_TCP		19	/* /dev/tcp -- TCP TPI device     */
#define CDEV_MAJ_PROC_SLIP	20	/* /proc/slip -- slip0 byte/frame counters */
#define CDEV_MAJ_PROC_TCP	21	/* /proc/tcp  -- TCP connection table */
#define CDEV_MAJ_PROC_ACPI	22	/* /proc/acpi -- ACPI table summary  */
#define CDEV_MAJ_PROC_PCI	23	/* /proc/pci  -- PCIe device list    */
#define CDEV_MAJ_PROC_EFI	24	/* /proc/efi  -- EFI memory map      */
#define CDEV_MAJ_PROC_NVME	25	/* /proc/nvme -- NVMe controller info */
#define CDEV_MAJ_PROC_MOUNTS	26	/* /proc/mounts -- what is mounted     */
#define CDEV_MAJ_KSYMS		27	/* /dev/ksyms -- kernel symbol table   */
#define CDEV_MAJ_PROC_ARP	28	/* /proc/arp  -- ARP cache             */
#define CDEV_MAJ_DL		29	/* /dev/eth0 -- raw datalink (mini-DLPI) */
#define CDEV_MAJ_CLONE		30	/* SVR4 clone driver: a node with this
					 * major names its TARGET driver in the
					 * minor; every open allocates a fresh
					 * minor on the target.  /dev/tcp etc.
					 * are clone nodes. */

#define CDEV_MAJ_MODEL		31	/* /dev/model -- a machine that computes the
					 * language model, asked with messages */
#define CDEV_MAJ_PROC_TELLME	32	/* /proc/tellme -- what became of the questions */
#define CDEV_MAJ_WEIGHTS	33	/* /dev/weights -- the model's weights, to be mapped */
#define CDEV_MAJ_PROC_DISPQ	34	/* /proc/dispq -- run queues, scheduler steps */
#define CDEV_MAJ_PROC_RUNQ	35	/* /proc/runq  -- who runs and who waits now  */
#define CDEV_MAJ_PROC_INTR	36	/* /proc/intr  -- the interrupts with a handler */
#define CDEV_MAJ_PROC_VFSSW	37	/* /proc/vfssw -- the types of file systems   */
#define CDEV_MAJ_PROC_LAYERS	38	/* /proc/layers -- what a read goes through   */
#define CDEV_MAJ_PROC_BUF	39	/* /proc/buf -- what is in the buffers        */
#define CDEV_MAJ_PROC_EXTENTS	40	/* /proc/extents -- whose the blocks of a disk are */
#define CDEV_MAJ_PROC_BIO	41	/* /proc/bio -- the blocks that were read and written */

#define CDEV_MAX		48

/* What a driver says about itself when it registers. */
#define CDEV_OPEN_EXCL	0x1	/* every open builds a fresh stream even
				 * on a non-clone node (dl: the node names
				 * the device, DL_ATTACH-less divergence) */
#define CDEV_CLONE	0x2	/* takes clone opens: a file (30, this driver)
				 * gets a new device at every open.  Without
				 * it such an open is refused (ADR-0018): the
				 * terminal driver would hand the console's
				 * terminal to the new stream.  SVR4 passes
				 * CLONEOPEN to the driver's open routine, which
				 * may refuse; here the driver says it once. */

struct cdev_entry {
	const char         *name;	/* for /dev mknod + diagnostics */
	struct streamtab   *streamtab;	/* STREAMS driver entry points  */
	unsigned            flags;	/* CDEV_OPEN_EXCL, CDEV_CLONE */
	uint64_t            minors;	/* clone-minor bitmap (64 per major) */
	/* SVR4's d_mmap: the physical address of the 2 MB of the device that
	 * start at `off`, or -1 past its end.  NULL: cannot be mapped.  SVR4
	 * asks for one page at a time, at each fault; ours are mapped at
	 * once, so larger pieces do. */
	int64_t           (*d_mmap)(dev_t dev, uint64_t off);
};

/* Install `st` at cdevsw[major].  Returns 0 on success, -1 if the
 * slot is taken or out of range.  Modules (push-able mid-stream
 * pieces like "upper" and "delay") don't strictly need a major --
 * they live in the by-name registry for I_PUSH lookup -- but it
 * costs nothing to mknod them under /dev too, so we do. */
int                cdev_register(unsigned major, const char *name,
				  struct streamtab *st, unsigned flags);

/* Return the cdev_entry for `major`, or NULL.  Used by the VFS open
 * path to find the streamtab for a chrdev inode. */
struct cdev_entry *cdev_lookup(unsigned major);
void cdev_set_mmap(unsigned major, int64_t (*d_mmap)(dev_t dev, uint64_t off));
/* Clone-minor allocation: framework-side (SVR4 lets the driver pick
 * in its qopen; centralizing it here is the documented divergence
 * that keeps qi_qopen a one-arg function). */
int  cdev_minor_alloc(unsigned major);	/* -1 when exhausted */
void cdev_minor_free(unsigned major, unsigned minor);

#endif
