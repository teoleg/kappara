/*
 * uts/virt/virtio_model.c -- a machine that computes the language model itself
 *
 * In the iPhone app our own emulator is the machine (ADR-0007).  It has a virtio device
 * that no one else has: its queue takes a struct model_req and gives a struct model_ans.
 * The weights are where the kernel file would put them, at MODEL_BASE, but they are not RAM.
 *
 * The rest of /dev/model is in uts/os/io/modeldev.c.  Up to PENDING requests wait in the
 * device; request i has the descriptors 2 * i and 2 * i + 1.  The device answers them in an
 * order of its own, since it stays with one text while that keeps asking (ADR-0015), so each
 * answer says which request it is for.
 */

#include <stddef.h>
#include <stdint.h>

#include "kappara/arch/gic.h"
#include "kappara/arch/virtio_model.h"
#include "kappara/core/pmm.h"
#include "kappara/core/printk.h"
#include "kappara/core/spinlock.h"
#include "kappara/core/string.h"
#include "kappara/io/model_req.h"
#include "kappara/io/modeldev.h"
#include "platform.h"
#include "virtio_mmio.h"

#define VIRTIO_DEV_MODEL	0x4b41	/* "KA": not a number that virtio gave out */
#define F_VERSION_1		(1u << 0)
#define PENDING			(VQ_NUM / 2)

static struct {
	uintptr_t           mmio;	/* 0: there is none */
	unsigned            intid;
	uint16_t            seen;	/* answers taken so far */
	struct vring_desc  *desc;
	struct vring_avail *avail;
	struct vring_used  *used;
	struct { mblk_t *req, *ans; queue_t *q; } wait[PENDING];
} vm;

static spinlock_t vm_lock = SPINLOCK_INIT;	/* everything in vm */

static uint32_t rd(unsigned reg) { return *(volatile uint32_t *)(vm.mmio + reg); }
static void wr(unsigned reg, uint32_t v) { *(volatile uint32_t *)(vm.mmio + reg) = v; }

static void wr64(unsigned reg_lo, const void *p)
{
	uint64_t a = (uint64_t)(uintptr_t)p;
	wr(reg_lo, (uint32_t)a);
	wr(reg_lo + 4, (uint32_t)(a >> 32));
}

int virtio_model_ask(queue_t *q, mblk_t *req)
{
	mblk_t *ans = allocb(sizeof(struct model_ans), 0);
	unsigned long flags = spin_lock_irq_save(&vm_lock);
	unsigned i = 0;

	while (i < PENDING && vm.wait[i].req) i++;
	if (!ans || i == PENDING) {
		spin_unlock_irq_restore(&vm_lock, flags);
		freemsg(ans);
		return -1;
	}
	vm.wait[i].req = req;
	vm.wait[i].ans = ans;
	vm.wait[i].q   = q;
	vm.desc[2 * i] = (struct vring_desc){ (uint64_t)(uintptr_t)req->b_rptr,
		sizeof(struct model_req), VDESC_NEXT, (uint16_t)(2 * i + 1) };
	vm.desc[2 * i + 1] = (struct vring_desc){ (uint64_t)(uintptr_t)ans->b_wptr,
		sizeof(struct model_ans), VDESC_WRITE, 0 };
	vm.avail->ring[vm.avail->idx % VQ_NUM] = (uint16_t)(2 * i);
	__asm__ volatile ("dmb sy" ::: "memory");
	vm.avail->idx = (uint16_t)(vm.avail->idx + 1);
	__asm__ volatile ("dsb sy" ::: "memory");
	wr(VMMIO_QNOTIFY, 0);
	spin_unlock_irq_restore(&vm_lock, flags);
	return 0;
}

void virtio_model_forget(queue_t *q)
{
	unsigned long flags = spin_lock_irq_save(&vm_lock);
	for (unsigned i = 0; i < PENDING; i++)
		if (vm.wait[i].q == q) vm.wait[i].q = NULL;
	spin_unlock_irq_restore(&vm_lock, flags);
}

void virtio_model_irq(void)
{
	if (!vm.mmio) return;
	wr(VMMIO_INT_ACK, rd(VMMIO_INT_STATUS));
	for (;;) {
		unsigned long flags = spin_lock_irq_save(&vm_lock);
		if (((volatile struct vring_used *)vm.used)->idx == vm.seen) {
			spin_unlock_irq_restore(&vm_lock, flags);
			return;
		}
		__asm__ volatile ("dmb sy" ::: "memory");
		unsigned i = vm.used->ring[vm.seen++ % VQ_NUM].id / 2 % PENDING;
		mblk_t  *req = vm.wait[i].req, *ans = vm.wait[i].ans;
		queue_t *q = vm.wait[i].q;
		vm.wait[i].req = NULL;
		vm.wait[i].q   = NULL;
		spin_unlock_irq_restore(&vm_lock, flags);

		freemsg(req);
		ans->b_wptr += sizeof(struct model_ans);
		if (q) putnext(q, ans);
		else   freemsg(ans);	/* the program has closed the file */
	}
}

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
	if (rd(VMMIO_QNUM_MAX) < VQ_NUM) return -1;
	vm.desc  = pmm_alloc();
	vm.avail = pmm_alloc();
	vm.used  = pmm_alloc();
	if (!vm.desc || !vm.avail || !vm.used) return -1;
	kmemset(vm.desc,  0, PAGE_SIZE);
	kmemset(vm.avail, 0, PAGE_SIZE);
	kmemset(vm.used,  0, PAGE_SIZE);
	wr(VMMIO_QNUM, VQ_NUM);
	wr64(VMMIO_QDESC_LO, vm.desc);
	wr64(VMMIO_QDRV_LO,  vm.avail);
	wr64(VMMIO_QDEV_LO,  vm.used);
	wr(VMMIO_QREADY, 1);
	wr(VMMIO_STATUS, found | VS_FEATURES_OK | VS_DRIVER_OK);
	return 0;
}

void virtio_model_init(void)
{
	for (unsigned slot = 0; slot < PLAT_VIRTIO_MMIO_MAX; slot++) {
		vm.mmio = PLAT_VIRTIO_MMIO_BASE + (uintptr_t)slot * PLAT_VIRTIO_MMIO_STRIDE;
		if (rd(VMMIO_MAGIC) != VIRTIO_MAGIC || rd(VMMIO_VERSION) != 2
		 || rd(VMMIO_DEVICE_ID) != VIRTIO_DEV_MODEL) continue;
		uint64_t size = rd(VMMIO_CONFIG) | (uint64_t)rd(VMMIO_CONFIG + 4) << 32;
		if (model_attach(size) < 0 || setup() < 0) break;
		vm.intid = 48 + slot;
		gic_enable_irq(vm.intid);
		kprintf("model: %lu MB, computed by the machine\n", (unsigned long)(size >> 20));
		return;
	}
	vm.mmio = 0;
}

int virtio_model_present(void) { return vm.mmio != 0; }
