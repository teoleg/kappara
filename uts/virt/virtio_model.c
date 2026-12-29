/*
 * uts/virt/virtio_model.c -- the driver for a machine that computes the language model
 *
 * In the iPhone app our own emulator is the machine (ADR-0007).  It has a virtio device
 * that no one else has: its queue takes a struct model_req and gives a struct model_ans.
 * The weights are where the kernel file would put them, at MODEL_BASE, but they are not RAM.
 *
 * This is the bottom piece of /dev/model (ADR-0019):
 *
 *     strhead -> model -> virtio_model
 *
 * The module above (uts/os/io/modeldev.c) knows what a program may say.  This driver knows
 * the machine.  Every open file has a text of its own there (ADR-0015); the driver gives
 * the text its number, writes it into each request, and tells the machine when the file is
 * closed.
 *
 * The machine holds PLACES requests at a time; request i has the descriptors 2 * i and
 * 2 * i + 1, which point at place i of one page.  A request that finds no place waits on
 * the write queue of its file, and nobody is refused.  When an answer frees a place, the
 * file that has waited longest gets it: the write put routine and the interrupt both call
 * vm_start, as the drivers of System V do for a device that is busy.  The machine answers
 * in an order of its own, since it stays with one text while that keeps asking, so each
 * answer says which request it is for.  The message of the request goes back up as its
 * answer, from the interrupt.
 */

#include <stddef.h>
#include <stdint.h>

#include "kappara/arch/gic.h"
#include "kappara/arch/virtio_model.h"
#include "kappara/core/kmem.h"
#include "kappara/core/pmm.h"
#include "kappara/core/printk.h"
#include "kappara/core/spinlock.h"
#include "kappara/core/string.h"
#include "kappara/fs/vfs.h"
#include "kappara/io/cdevsw.h"
#include "kappara/io/model_req.h"
#include "kappara/io/modeldev.h"
#include "kappara/io/streams.h"
#include "platform.h"
#include "virtio_mmio.h"

#define VIRTIO_DEV_MODEL	0x4b41	/* "KA": not a number that virtio gave out */
#define F_VERSION_1		(1u << 0)
#define PLACES			(VQ_NUM / 2)

/* An open file of /dev/model. */
struct vm_file {
	uint32_t        text;	/* its number at the machine */
	int             known;	/* the machine has heard of this text */
	int             waits;	/* it is in vm.waits */
	queue_t        *wq;	/* its write queue, where its requests wait for a place */
	struct vm_file *next;	/* in vm.waits or vm.gone */
};

struct vm_list { struct vm_file *first, *last; };

/* What the machine reads and writes for one request. */
struct vm_place {
	struct model_req req;
	struct model_ans ans;
};

static struct {
	uintptr_t           mmio;	/* 0: there is none */
	unsigned            intid;
	uint16_t            seen;	/* answers taken so far */
	struct vring_desc  *desc;
	struct vring_avail *avail;
	struct vring_used  *used;
	struct vm_place    *place;	/* PLACES of them, in a page of their own */
	struct {
		int             busy;	/* the machine has it */
		mblk_t         *mp;	/* the request, later the answer; NULL for a close */
		struct vm_file *file;	/* whose; NULL when nobody waits for the answer */
	} at[PLACES];
	struct vm_list waits;		/* files with a request on their queue, oldest first */
	struct vm_list gone;		/* closed files that the machine has not heard of yet */
} vm;

/* Everything in vm, the write queues of the files, and q_ptr.  The interrupt takes it, so
 * always with interrupts off.  Never held across putnext. */
static spinlock_t vm_lock = SPINLOCK_INIT;

static uint32_t rd(unsigned reg) { return *(volatile uint32_t *)(vm.mmio + reg); }
static void wr(unsigned reg, uint32_t v) { *(volatile uint32_t *)(vm.mmio + reg) = v; }

static void wr64(unsigned reg_lo, const void *p)
{
	uint64_t a = (uint64_t)(uintptr_t)p;
	wr(reg_lo, (uint32_t)a);
	wr(reg_lo + 4, (uint32_t)(a >> 32));
}

static void vm_put(struct vm_list *l, struct vm_file *f)
{
	f->next = NULL;
	if (l->last) l->last->next = f;
	else         l->first = f;
	l->last = f;
}

static struct vm_file *vm_get(struct vm_list *l)
{
	struct vm_file *f = l->first;
	if (f && !(l->first = f->next)) l->last = NULL;
	return f;
}

static void vm_drop(struct vm_list *l, struct vm_file *f)
{
	struct vm_file *before = NULL, *p = l->first;
	while (p && p != f) {
		before = p;
		p = p->next;
	}
	if (!p) return;
	if (before) before->next = f->next;
	else        l->first = f->next;
	if (l->last == f) l->last = before;
}

/* Put a request into place i and on the list for the machine. */
static void vm_give(unsigned i, const struct model_req *r, uint32_t text, mblk_t *mp,
		    struct vm_file *f)
{
	vm.place[i].req      = *r;
	vm.place[i].req.text = text;
	vm.at[i].busy = 1;
	vm.at[i].mp   = mp;
	vm.at[i].file = f;
	vm.avail->ring[vm.avail->idx % VQ_NUM] = (uint16_t)(2 * i);
	__asm__ volatile ("dmb sy" ::: "memory");
	vm.avail->idx = (uint16_t)(vm.avail->idx + 1);
}

/* Give the machine what waits, as far as it has places.  First the word that a file was
 * closed, which frees a text there.  Then the requests, one of each file that waits, the
 * file that has waited longest first.  vm_lock is held. */
static void vm_start(void)
{
	int given = 0;
	for (unsigned i = 0; i < PLACES && (vm.gone.first || vm.waits.first); i++) {
		if (vm.at[i].busy) continue;
		struct vm_file *f = vm_get(&vm.gone);
		if (f) {
			const struct model_req bye = { .op = MODEL_CLOSE };
			vm_give(i, &bye, f->text, NULL, NULL);
			kfree(f);
		} else {
			f = vm_get(&vm.waits);
			mblk_t *mp = getq(f->wq);
			if (f->wq->q_first) vm_put(&vm.waits, f);	/* behind the others */
			else                f->waits = 0;
			if (!mp) continue;
			f->known = 1;
			vm_give(i, (const struct model_req *)mp->b_rptr, f->text, mp, f);
		}
		given = 1;
	}
	if (given) {
		__asm__ volatile ("dsb sy" ::: "memory");
		wr(VMMIO_QNOTIFY, 0);
	}
}

/* Make the answer of the request's own message, so that no memory has to be found in the
 * interrupt.  Only when somebody else still reads the request does it get a new one. */
static mblk_t *vm_answer(mblk_t *mp, const struct model_ans *a)
{
	if (mp->b_datap->db_ref != 1) {
		mblk_t *own = allocb(sizeof(*a), 0);
		freemsg(mp);
		if (!(mp = own)) return NULL;
		mp->b_datap->db_type = M_PROTO;
	}
	freemsg(mp->b_cont);
	mp->b_cont = NULL;
	mp->b_rptr = mp->b_wptr = mp->b_datap->db_base;
	kmemcpy(mp->b_wptr, a, sizeof(*a));
	mp->b_wptr += sizeof(*a);
	return mp;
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
		const struct vring_used_elem done = vm.used->ring[vm.seen++ % VQ_NUM];
		const unsigned i = done.id / 2 % PLACES;
		/* A machine that did not write a whole answer has given none. */
		const struct model_ans ans = done.len == sizeof(struct model_ans)
			? vm.place[i].ans : (struct model_ans){ .error = MODEL_EIO };
		mblk_t  *mp = vm.at[i].mp;
		queue_t *up = vm.at[i].file ? RD(vm.at[i].file->wq) : NULL;
		vm.at[i].busy = 0;
		vm.at[i].mp   = NULL;
		vm.at[i].file = NULL;
		vm_start();		/* the place is free for what waits */
		spin_unlock_irq_restore(&vm_lock, flags);

		if (mp && up && (mp = vm_answer(mp, &ans)) != NULL) putnext(up, mp);
		else freemsg(mp);	/* a close, or the program has closed the file */
	}
}

/* ---- The stream ------------------------------------------------------ */

static int vm_open(queue_t *q)
{
	static uint32_t texts;		/* only the first CPU runs this */
	struct vm_file *f = kmalloc(sizeof(*f));
	if (!f) return -1;
	kmemset(f, 0, sizeof(*f));
	if (!++texts) ++texts;		/* 0 is no text for the machine */
	f->text = texts;
	f->wq   = WR(q);
	unsigned long flags = spin_lock_irq_save(&vm_lock);
	q->q_ptr = WR(q)->q_ptr = f;
	spin_unlock_irq_restore(&vm_lock, flags);
	return 0;
}

/* The requests that still wait on the queue are freed by qdetach.  Those that the machine
 * has get their answers, which go nowhere.  The machine hears of the close when it has
 * heard of the text at all. */
static int vm_close(queue_t *q)
{
	unsigned long flags = spin_lock_irq_save(&vm_lock);
	struct vm_file *f = q->q_ptr;
	q->q_ptr = WR(q)->q_ptr = NULL;
	if (f) {
		if (f->waits) vm_drop(&vm.waits, f);
		for (unsigned i = 0; i < PLACES; i++)
			if (vm.at[i].file == f) vm.at[i].file = NULL;
		if (f->known) {
			vm_put(&vm.gone, f);
			vm_start();
			f = NULL;	/* vm_start frees it when the machine has the word */
		}
	}
	spin_unlock_irq_restore(&vm_lock, flags);
	if (f) kfree(f);
	return 0;
}

static int vm_rput(queue_t *q, mblk_t *mp) { return putnext(q, mp); }

static int vm_wput(queue_t *q, mblk_t *mp)
{
	if (mp->b_datap->db_type == M_IOCTL) {
		mp->b_datap->db_type = M_IOCNAK;
		return putnext(RD(q), mp);
	}
	/* The module above lets only requests through.  The size is looked at here as well:
	 * the module can be popped, and the machine is given this many bytes. */
	if (mp->b_datap->db_type != M_PROTO
	 || mp->b_wptr - mp->b_rptr != (long)sizeof(struct model_req)) {
		freemsg(mp);
		return 0;
	}
	unsigned long flags = spin_lock_irq_save(&vm_lock);
	struct vm_file *f = q->q_ptr;
	if (f) {
		putq(q, mp);
		if (!f->waits) {
			f->waits = 1;
			vm_put(&vm.waits, f);
		}
		vm_start();
	}
	spin_unlock_irq_restore(&vm_lock, flags);
	if (!f) freemsg(mp);
	return 0;
}

static struct module_info vm_minfo = {
	.mi_idnum = 205, .mi_idname = "virtio_model",
	.mi_maxpsz = 4096, .mi_hiwat = 4096, .mi_lowat = 1024,
};
static struct qinit vm_rinit = {
	.qi_putp = vm_rput, .qi_qopen = vm_open, .qi_qclose = vm_close, .qi_minfo = &vm_minfo,
};
static struct qinit vm_winit = { .qi_putp = vm_wput, .qi_minfo = &vm_minfo };
static struct streamtab vm_streamtab = { .st_rdinit = &vm_rinit, .st_wrinit = &vm_winit };

/* ---- The device ------------------------------------------------------ */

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
	vm.place = pmm_alloc();
	if (!vm.desc || !vm.avail || !vm.used || !vm.place) return -1;
	kmemset(vm.desc,  0, PAGE_SIZE);
	kmemset(vm.avail, 0, PAGE_SIZE);
	kmemset(vm.used,  0, PAGE_SIZE);
	kmemset(vm.place, 0, PAGE_SIZE);
	_Static_assert(PLACES * sizeof(struct vm_place) <= PAGE_SIZE, "the places are one page");
	for (unsigned i = 0; i < PLACES; i++) {
		vm.desc[2 * i] = (struct vring_desc){ (uint64_t)(uintptr_t)&vm.place[i].req,
			sizeof(struct model_req), VDESC_NEXT, (uint16_t)(2 * i + 1) };
		vm.desc[2 * i + 1] = (struct vring_desc){ (uint64_t)(uintptr_t)&vm.place[i].ans,
			sizeof(struct model_ans), VDESC_WRITE, 0 };
	}
	wr(VMMIO_QNUM, VQ_NUM);
	wr64(VMMIO_QDESC_LO, vm.desc);
	wr64(VMMIO_QDRV_LO,  vm.avail);
	wr64(VMMIO_QDEV_LO,  vm.used);
	wr(VMMIO_QREADY, 1);
	wr(VMMIO_STATUS, found | VS_FEATURES_OK | VS_DRIVER_OK);
	return 0;
}

/* Look for the machine's device.  With it there is /dev/weights (model_attach) and, for
 * asking, /dev/model: a clone node, so that every open is a file of its own here. */
void virtio_model_init(void)
{
	for (unsigned slot = 0; slot < PLAT_VIRTIO_MMIO_MAX; slot++) {
		vm.mmio = PLAT_VIRTIO_MMIO_BASE + (uintptr_t)slot * PLAT_VIRTIO_MMIO_STRIDE;
		if (rd(VMMIO_MAGIC) != VIRTIO_MAGIC || rd(VMMIO_VERSION) != 2
		 || rd(VMMIO_DEVICE_ID) != VIRTIO_DEV_MODEL) continue;
		uint64_t size = rd(VMMIO_CONFIG) | (uint64_t)rd(VMMIO_CONFIG + 4) << 32;
		if (model_attach(size) < 0 || setup() < 0
		 || cdev_register(CDEV_MAJ_MODEL, "model", &vm_streamtab, CDEV_CLONE) < 0) break;
		vfs_mknod_chrdev(vfs_lookup("/dev"), "model",
				 MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_MODEL));
		vm.intid = 48 + slot;
		gic_enable_irq(vm.intid);
		kprintf("model: %lu MB, computed by the machine\n", (unsigned long)(size >> 20));
		return;
	}
	vm.mmio = 0;
}
