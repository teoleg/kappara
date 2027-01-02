/*
 * uts/virt/virtio_blk.c -- virtio disk on the virtio-mmio bus: vioblk0
 *
 * For running under QEMU without firmware, as on an iPhone.  The NVMe driver
 * finds its disk through ACPI and PCI, which need UEFI; virtio-mmio devices
 * are at fixed addresses.
 *
 * One request at a time, one block, and the CPU waits for it, like nvme.c.  A
 * request is a chain of three descriptors: what to do, the data, and one byte
 * where the device puts the result.
 *
 * Nothing is lost when iOS ends the app, which it does without asking the
 * guest: iOS has each write then.  But the phone itself can stop, and it takes
 * writes in any order.  So the driver accepts VIRTIO_BLK_F_FLUSH, and kfs asks
 * for a flush where the order matters (ADR-0035).
 */

#include <stddef.h>
#include <stdint.h>

#include "kappara/arch/virtio_blk.h"
#include "kappara/core/pmm.h"
#include "kappara/core/printk.h"
#include "kappara/core/spinlock.h"
#include "kappara/core/string.h"
#include "kappara/fs/bdevsw.h"
#include "kappara/fs/blkdev.h"
#include "kappara/fs/buf.h"
#include "kappara/fs/vfs.h"
#include "platform.h"
#include "virtio_mmio.h"

#define VBLK_READ	0
#define VBLK_WRITE	1
#define VBLK_FLUSH	4
#define VBLK_OK		0

#define F_FLUSH		(1u << 9)
#define F_VERSION_1	(1u << 0)	/* bit 32: in the second feature word */

struct vblk_req {
	uint32_t type;
	uint32_t reserved;
	uint64_t sector;
	uint8_t  status;	/* the device writes this one */
};

static struct {
	uintptr_t           mmio;
	unsigned            num;	/* size of the rings */
	struct vring_desc  *desc;
	struct vring_avail *avail;
	struct vring_used  *used;
	struct vblk_req    *req;
	int                 keeps;	/* the disk may keep writes back for a while */
	int                 kept;	/* and there may be some */
	struct block_device bd;
} vb;

static spinlock_t vb_lock = SPINLOCK_INIT;	/* everything in vb; innermost */

static uint32_t rd(unsigned reg)
{
	return *(volatile uint32_t *)(vb.mmio + reg);
}

static void wr(unsigned reg, uint32_t v)
{
	*(volatile uint32_t *)(vb.mmio + reg) = v;
}

static void wr64(unsigned reg_lo, const void *p)
{
	uint64_t a = (uint64_t)(uintptr_t)p;
	wr(reg_lo, (uint32_t)a);
	wr(reg_lo + 4, (uint32_t)(a >> 32));
}

/* Read or write one block, or flush, which has no data.  Returns 0 or -1. */
static int request(uint32_t type, uint64_t sector, void *data)
{
	unsigned long flags = spin_lock_irq_save(&vb_lock);
	volatile struct vring_used *used = vb.used;
	uint16_t idx = vb.avail->idx;

	vb.req->type     = type;
	vb.req->reserved = 0;
	vb.req->sector   = sector;
	vb.req->status   = 0xff;
	vb.desc[0] = (struct vring_desc){ (uint64_t)(uintptr_t)vb.req,
		offsetof(struct vblk_req, status), VDESC_NEXT, data ? 1 : 2 };
	vb.desc[1] = (struct vring_desc){ (uint64_t)(uintptr_t)data, BLK_SIZE,
		(uint16_t)(VDESC_NEXT | (type == VBLK_READ ? VDESC_WRITE : 0)), 2 };
	vb.desc[2] = (struct vring_desc){ (uint64_t)(uintptr_t)&vb.req->status, 1,
		VDESC_WRITE, 0 };
	vb.avail->ring[idx % vb.num] = 0;
	__asm__ volatile ("dmb sy" ::: "memory");
	vb.avail->idx = (uint16_t)(idx + 1);
	__asm__ volatile ("dsb sy" ::: "memory");
	wr(VMMIO_QNOTIFY, 0);

	/* No time limit: the device still owns the buffer until it is done, and
	 * iOS can stop the whole machine for hours in between. */
	while (used->idx != (uint16_t)(idx + 1))
		__asm__ volatile ("yield");
	__asm__ volatile ("dmb sy" ::: "memory");
	int ok = *(volatile uint8_t *)&vb.req->status == VBLK_OK;
	if (type == VBLK_WRITE)              vb.kept = vb.keeps;
	else if (type == VBLK_FLUSH && ok)   vb.kept = 0;
	spin_unlock_irq_restore(&vb_lock, flags);
	return ok ? 0 : -1;
}

static void vioblk_strategy(unsigned minor, struct buf *bp)
{
	bp->b_resid = 0;
	if (minor != 0 || bp->b_blkno >= vb.bd.bd_nblocks || bp->b_bcount != BLK_SIZE
	 || request(bp->b_flags & B_READ ? VBLK_READ : VBLK_WRITE,
		    bp->b_blkno * SECTORS_PER_BLK, bp->b_addr) < 0) {
		bp->b_flags |= B_ERROR;
		bp->b_error  = -1;
		bp->b_resid  = bp->b_bcount;
	}
	biodone(bp);
}

static int vioblk_flush(unsigned minor)
{
	return minor == 0 && vb.kept ? request(VBLK_FLUSH, 0, NULL) : 0;
}

/* d_open: there is one disk. */
static int vioblk_open(unsigned minor)
{
	return minor == 0 ? 0 : -1;
}

static struct bdev_entry vioblk_entry = {
	.name       = "vioblk",
	.d_open     = vioblk_open,
	.d_strategy = vioblk_strategy,
	.d_flush    = vioblk_flush,
	.block_size = BLK_SIZE,
};

/* Set up the device at vb.mmio.  Returns 0 or -1. */
static int setup(void)
{
	const uint32_t found = VS_ACKNOWLEDGE | VS_DRIVER;
	wr(VMMIO_STATUS, 0);
	wr(VMMIO_STATUS, VS_ACKNOWLEDGE);
	wr(VMMIO_STATUS, found);
	wr(VMMIO_DEV_FEAT_SEL, 0);
	vb.keeps = (rd(VMMIO_DEV_FEAT) & F_FLUSH) != 0;
	vb.kept  = vb.keeps;		/* from before this start */
	wr(VMMIO_DRV_FEAT_SEL, 0);
	wr(VMMIO_DRV_FEAT, vb.keeps ? F_FLUSH : 0);
	wr(VMMIO_DRV_FEAT_SEL, 1);
	wr(VMMIO_DRV_FEAT, F_VERSION_1);
	wr(VMMIO_STATUS, found | VS_FEATURES_OK);
	if (!(rd(VMMIO_STATUS) & VS_FEATURES_OK)) return -1;

	wr(VMMIO_QSEL, 0);
	vb.num = rd(VMMIO_QNUM_MAX);
	if (vb.num > VQ_NUM) vb.num = VQ_NUM;
	if (vb.num < 3) return -1;
	vb.desc  = pmm_alloc();
	vb.avail = pmm_alloc();
	vb.used  = pmm_alloc();
	vb.req   = pmm_alloc();
	if (!vb.desc || !vb.avail || !vb.used || !vb.req) return -1;
	kmemset(vb.desc,  0, PAGE_SIZE);
	kmemset(vb.avail, 0, PAGE_SIZE);
	kmemset(vb.used,  0, PAGE_SIZE);
	vb.avail->flags = 1;		/* no interrupts */
	wr(VMMIO_QNUM, vb.num);
	wr64(VMMIO_QDESC_LO, vb.desc);
	wr64(VMMIO_QDRV_LO,  vb.avail);
	wr64(VMMIO_QDEV_LO,  vb.used);
	wr(VMMIO_QREADY, 1);
	wr(VMMIO_STATUS, found | VS_FEATURES_OK | VS_DRIVER_OK);
	return 0;
}

void virtio_blk_init(void)
{
	unsigned slot = 0;
	for (; slot < PLAT_VIRTIO_MMIO_MAX; slot++) {
		vb.mmio = PLAT_VIRTIO_MMIO_BASE
		        + (uintptr_t)slot * PLAT_VIRTIO_MMIO_STRIDE;
		if (rd(VMMIO_MAGIC) == VIRTIO_MAGIC && rd(VMMIO_VERSION) == 2
		 && rd(VMMIO_DEVICE_ID) == VIRTIO_DEV_BLK) break;
	}
	if (slot == PLAT_VIRTIO_MMIO_MAX) return;
	if (setup() < 0) {
		wr(VMMIO_STATUS, VS_FAILED);
		kprintf("vioblk0: the disk does not accept this driver\n");
		return;
	}

	uint64_t sectors = rd(VMMIO_CONFIG) | (uint64_t)rd(VMMIO_CONFIG + 4) << 32;
	uint64_t blocks  = sectors / SECTORS_PER_BLK;
	vb.bd.bd_name    = "vioblk0";
	vb.bd.bd_dev     = MKDEV(BDEV_MAJ_VIOBLK, 0);
	vb.bd.bd_nblocks = blocks > 0xffffffffu ? 0xffffffffu : (uint32_t)blocks;
	if (bdev_register(BDEV_MAJ_VIOBLK, &vioblk_entry) < 0) {
		vb.bd.bd_nblocks = 0;
		return;
	}
	struct dentry *dev = vfs_lookup("/dev");
	if (dev) vfs_mknod_blkdev(dev, "vioblk0", vb.bd.bd_dev);
	kprintf("vioblk0: slot %u, %lu MB\n", slot, (unsigned long)(sectors >> 11));
}

struct block_device *virtio_blk_get(void)
{
	return vb.bd.bd_nblocks ? &vb.bd : NULL;
}
