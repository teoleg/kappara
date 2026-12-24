/*
 * uts/virt/virtio_blk.c -- virtio disk on the virtio-mmio bus: vioblk0
 *
 * For running under QEMU without firmware, as on an iPhone.  The NVMe driver
 * finds its disk through ACPI and PCI, which need UEFI; virtio-mmio devices
 * are at fixed addresses.
 *
 * One request at a time, 512 bytes, and the CPU waits for it, like nvme.c.  A
 * request is a chain of three descriptors: what to do, the data, and one byte
 * where the device puts the result.
 *
 * The driver does not accept VIRTIO_BLK_F_FLUSH.  QEMU then completes a write
 * only once it is on the disk.  So nothing is lost when iOS ends the app,
 * which it does without asking the guest.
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
#define VBLK_OK		0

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

/* Read or write one block.  Returns 0 or -1. */
static int transfer(int write, uint64_t sector, void *data)
{
	unsigned long flags = spin_lock_irq_save(&vb_lock);
	volatile struct vring_used *used = vb.used;
	uint16_t idx = vb.avail->idx;

	vb.req->type     = write ? VBLK_WRITE : VBLK_READ;
	vb.req->reserved = 0;
	vb.req->sector   = sector;
	vb.req->status   = 0xff;
	vb.desc[0] = (struct vring_desc){ (uint64_t)(uintptr_t)vb.req,
		offsetof(struct vblk_req, status), VDESC_NEXT, 1 };
	vb.desc[1] = (struct vring_desc){ (uint64_t)(uintptr_t)data, BLK_SIZE,
		(uint16_t)(VDESC_NEXT | (write ? 0 : VDESC_WRITE)), 2 };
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
	spin_unlock_irq_restore(&vb_lock, flags);
	return ok ? 0 : -1;
}

static void vioblk_strategy(unsigned minor, struct buf *bp)
{
	bp->b_resid = 0;
	if (minor != 0 || bp->b_blkno >= vb.bd.bd_nblocks || bp->b_bcount != BLK_SIZE
	 || transfer(!(bp->b_flags & B_READ), bp->b_blkno, bp->b_addr) < 0) {
		bp->b_flags |= B_ERROR;
		bp->b_error  = -1;
		bp->b_resid  = bp->b_bcount;
	}
	biodone(bp);
}

static struct bdev_entry vioblk_entry = {
	.name       = "vioblk",
	.d_strategy = vioblk_strategy,
	.block_size = BLK_SIZE,
};

/* Set up the device at vb.mmio.  Returns 0 or -1. */
static int setup(void)
{
	const uint32_t found = VS_ACKNOWLEDGE | VS_DRIVER;
	wr(VMMIO_STATUS, 0);
	wr(VMMIO_STATUS, VS_ACKNOWLEDGE);
	wr(VMMIO_STATUS, found);
	wr(VMMIO_DRV_FEAT_SEL, 0);
	wr(VMMIO_DRV_FEAT, 0);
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

	uint64_t blocks = rd(VMMIO_CONFIG) | (uint64_t)rd(VMMIO_CONFIG + 4) << 32;
	vb.bd.bd_name    = "vioblk0";
	vb.bd.bd_dev     = MKDEV(BDEV_MAJ_VIOBLK, 0);
	vb.bd.bd_nblocks = blocks > 0xffffffffu ? 0xffffffffu : (uint32_t)blocks;
	if (bdev_register(BDEV_MAJ_VIOBLK, &vioblk_entry) < 0) {
		vb.bd.bd_nblocks = 0;
		return;
	}
	struct dentry *dev = vfs_lookup("/dev");
	if (dev) vfs_mknod_blkdev(dev, "vioblk0", vb.bd.bd_dev);
	kprintf("vioblk0: slot %u, %lu MB\n", slot, (unsigned long)(blocks >> 11));
}

struct block_device *virtio_blk_get(void)
{
	return vb.bd.bd_nblocks ? &vb.bd : NULL;
}

int virtio_blk_is_blank(void)
{
	for (uint32_t i = 0; i < 128 && i < vb.bd.bd_nblocks; i++) {
		struct buf *bp = bread(vb.bd.bd_dev, i);
		if (!bp) return 0;	/* cannot tell */
		const uint8_t *p = bp->b_addr;
		int zero = 1;
		for (int k = 0; k < BLK_SIZE; k++) zero &= p[k] == 0;
		brelse(bp);
		if (!zero) return 0;
	}
	return 1;
}
