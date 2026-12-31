/*
 * uts/os/io/modeldev.c -- the language model: /dev/weights, and the module `model`
 * ================================================================================
 *
 * /dev/weights: the weights as memory
 * -----------------------------------
 * The kernel file for QEMU can have two segments: the kernel, and at MODEL_BASE a
 * model that QEMU has put in memory before our first instruction (ADR-0005).  In the
 * iPhone app the machine has the model at the same place (ADR-0007).  Nothing has to
 * be read, so there is no disk driver here: a program maps the pages themselves.
 *
 *     fd = open("/dev/weights", O_RDONLY);
 *     p  = mmap(0, length, PROT_READ, MAP_SHARED, fd, 0);
 *
 * model_mmap() is SVR4's d_mmap: which physical memory is at this offset of the
 * device?  sys_mmap_impl asks for each 2 MB and maps them read-only.  All
 * processes share them, fork passes them on, and nobody can write them.
 *
 * It is a memory device, as /dev/mem is one in System V, and nothing else
 * (ADR-0019): read() says end of file at once, and what is written goes nowhere.
 * Without a model there is no /dev/weights, and all memory is for everyone.
 *
 * The module `model`: what a program may say to whoever computes
 * ---------------------------------------------------------------
 * Where the machine computes the model, programs ask it through /dev/model.  That
 * is a stream of two pieces, as /dev/tcp is one:
 *
 *     strhead -> model -> virtio_model
 *
 * The driver at the bottom knows the machine (uts/virt/virtio_model.c).  This
 * module knows the programs, and the kernel pushes it at every open of /dev/model
 * (stream_open).  A request is the control part of a message, a struct model_req
 * sent with putmsg(); the answer comes up the same way, a struct model_ans for
 * getmsg().
 *
 *   - Only a known request goes down: of that size, without a data part, and one
 *     of hello, read, next, top.  Anything else gets an answer here that says so
 *     (MODEL_EINVAL), and the file goes on working.  A plain write() is such a
 *     wrong request: data is what a module on top would work on.
 *   - One request of an open file is below at a time.  The others wait on the
 *     module's write queue, a wrong one too, so that the answers come in the
 *     order of the requests.  The answer from below lets the next one go.
 *
 * The module does not know what is below it.  Pushed on another stream it does
 * the same: on a pipe, the program at the other end can be the one that computes.
 */

#include <stddef.h>
#include <stdint.h>

#include "kappara/core/kmem.h"
#include "kappara/core/printk.h"
#include "kappara/core/spinlock.h"
#include "kappara/fs/vfs.h"
#include "kappara/io/cdevsw.h"
#include "kappara/io/model_req.h"
#include "kappara/io/modeldev.h"
#include "kappara/io/stream_head.h"
#include "kappara/io/streams.h"
#include "kappara/core/string.h"

/* The start of the file that tools/convert-model.py writes. */
struct model_header {
	char     magic[8];
	uint64_t size;
	uint32_t shape_sum;
	uint32_t zero;
	uint32_t sum;		/* CRC-32 of all before it */
};

static uint64_t model_size;	/* 0: there is none */

static uint32_t crc32(const uint8_t *p, size_t n)
{
	uint32_t c = ~0u;
	while (n--) {
		c ^= *p++;
		for (int i = 0; i < 8; i++)
			c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0);
	}
	return ~c;
}

/* Runs before pmm_init, which must not get the pages of the model.  Memory
 * that is not there must not be read either, so ram_end comes first. */
uintptr_t model_find(uintptr_t ram_end)
{
	const struct model_header *h = (const void *)MODEL_BASE;
	static const char magic[] = "KAPMODEL";
	if (ram_end < MODEL_BASE + sizeof(*h)) return ram_end;
	for (int i = 0; i < 8; i++)
		if (h->magic[i] != magic[i]) return ram_end;
	if (h->sum != crc32((const uint8_t *)h, offsetof(struct model_header, sum))
	 || !h->size || h->size > MODEL_MAX || h->size > ram_end - MODEL_BASE) {
		kprintf("model: damaged, or this machine has too little memory\n");
		return MODEL_BASE;
	}
	model_size = h->size;
	kprintf("model: %lu MB at 0x%lx\n", (unsigned long)(model_size >> 20), MODEL_BASE);
	return MODEL_BASE;
}

int model_attach(uint64_t size)
{
	if (model_size || !size || size > MODEL_MAX) return -1;
	model_size = size;
	model_init();
	return 0;
}

uint64_t model_bytes(void) { return model_size; }

/* ---- /dev/weights ---------------------------------------------------- */

static int64_t model_mmap(dev_t dev, uint64_t off)
{
	(void)dev;
	return off < model_size ? (int64_t)(MODEL_BASE + off) : -1;
}

/* There is nothing to read: the hang-up makes every read() the end of the file. */
static int weights_open(queue_t *q)
{
	mblk_t *hup = allocb(1, 0);
	if (!hup) return -1;
	hup->b_datap->db_type = M_HANGUP;
	putnext(q, hup);
	return 0;
}

static int weights_rput(queue_t *q, mblk_t *mp) { return putnext(q, mp); }

static int weights_wput(queue_t *q, mblk_t *mp)
{
	if (mp->b_datap->db_type == M_IOCTL) {
		mp->b_datap->db_type = M_IOCNAK;
		return putnext(RD(q), mp);
	}
	freemsg(mp);
	return 0;
}

static struct module_info weights_minfo = {
	.mi_idnum = 204, .mi_idname = "weights",
	.mi_maxpsz = 4096, .mi_hiwat = 4096, .mi_lowat = 1024,
};
static struct qinit weights_rinit = {
	.qi_putp = weights_rput, .qi_qopen = weights_open, .qi_minfo = &weights_minfo,
};
static struct qinit weights_winit = { .qi_putp = weights_wput, .qi_minfo = &weights_minfo };
static struct streamtab weights_streamtab = {
	.st_rdinit = &weights_rinit, .st_wrinit = &weights_winit,
};

void model_init(void)
{
	if (!model_size) return;
	if (cdev_register(CDEV_MAJ_WEIGHTS, "weights", &weights_streamtab, 0) < 0) return;
	cdev_set_mmap(CDEV_MAJ_WEIGHTS, model_mmap);
	vfs_mknod_chrdev(vfs_lookup("/dev"), "weights", MKDEV(CDEV_MAJ_WEIGHTS, 0));
}

/* ---- The module `model` ---------------------------------------------- */

/* What the module keeps for an open file. */
struct model_file {
	int asked;		/* a request is below, and its answer has not come */
};

/* The write queues of the module and what q_ptr points at.  An answer comes up from
 * an interrupt, so everything here is done with interrupts off.  Never held across
 * putnext: the driver's own lock is taken below, and the answer comes up under it. */
static spinlock_t model_lock = SPINLOCK_INIT;

static int model_open(queue_t *q)
{
	struct model_file *f = kmalloc(sizeof(*f));
	if (!f) return -1;
	f->asked = 0;
	unsigned long flags = spin_lock_irq_save(&model_lock);
	q->q_ptr = WR(q)->q_ptr = f;
	spin_unlock_irq_restore(&model_lock, flags);
	return 0;
}

/* What still waits on the queues is freed by qdetach.  An answer can come up until
 * the pair is unlinked: model_rput and model_next live with a q_ptr that is gone. */
static int model_close(queue_t *q)
{
	unsigned long flags = spin_lock_irq_save(&model_lock);
	struct model_file *f = q->q_ptr;
	q->q_ptr = WR(q)->q_ptr = NULL;
	spin_unlock_irq_restore(&model_lock, flags);
	kfree(f);
	return 0;
}

/* Is this a request for whoever computes? */
static int model_known(const mblk_t *mp)
{
	const struct model_req *r = (const struct model_req *)mp->b_rptr;
	return mp->b_datap->db_type == M_PROTO && !mp->b_cont
	    && mp->b_wptr - mp->b_rptr == (long)sizeof(*r)
	    && (r->op < MODEL_CLOSE || r->op == MODEL_TOP);
}

/* The answer to what is no request.  Without memory for it the message itself goes
 * back with no length, which no program takes for an answer either. */
static void model_refuse(queue_t *wq, mblk_t *mp)
{
	mblk_t *no = allocb(sizeof(struct model_ans), 0);
	if (no) {
		struct model_ans *a = (struct model_ans *)no->b_wptr;
		kmemset(a, 0, sizeof(*a));
		a->error = MODEL_EINVAL;
		no->b_wptr += sizeof(*a);
		freemsg(mp);
	} else {
		no = mp;
		freemsg(no->b_cont);
		no->b_cont = NULL;
		no->b_wptr = no->b_rptr;
	}
	no->b_datap->db_type = M_PROTO;
	putnext(RD(wq), no);
}

/* Let the next request of this file go down, when the one before it has its answer.
 * A wrong one is answered here in its turn. */
static void model_next(queue_t *wq)
{
	for (;;) {
		unsigned long flags = spin_lock_irq_save(&model_lock);
		struct model_file *f = wq->q_ptr;
		mblk_t *mp = f && !f->asked ? getq(wq) : NULL;
		const int known = mp && model_known(mp);
		if (known) f->asked = 1;
		spin_unlock_irq_restore(&model_lock, flags);

		if (!mp) return;
		if (known) putnext(wq, mp);
		else       model_refuse(wq, mp);
	}
}

static int model_wput(queue_t *q, mblk_t *mp)
{
	const unsigned char type = mp->b_datap->db_type;
	if (type != M_PROTO && type != M_DATA)
		return putnext(q, mp);		/* an ioctl: for whoever is below */

	unsigned long flags = spin_lock_irq_save(&model_lock);
	putq(q, mp);
	spin_unlock_irq_restore(&model_lock, flags);
	model_next(q);
	return 0;
}

/* From below.  An answer ends the turn of its request.  It goes up first, and then
 * the next request goes down. */
static int model_rput(queue_t *q, mblk_t *mp)
{
	if (mp->b_datap->db_type != M_PROTO)
		return putnext(q, mp);		/* a hang-up: the machine is gone */

	unsigned long flags = spin_lock_irq_save(&model_lock);
	struct model_file *f = q->q_ptr;
	if (f) f->asked = 0;
	spin_unlock_irq_restore(&model_lock, flags);
	putnext(q, mp);
	model_next(WR(q));
	return 0;
}

/* The driver has room again.  It also says that requests wait here (canputnext(9F)). */
static int model_wsrv(queue_t *q)
{
	model_next(q);
	return 0;
}

static struct module_info model_minfo = {
	.mi_idnum = 203, .mi_idname = "model",
	.mi_maxpsz = 4096, .mi_hiwat = 4096, .mi_lowat = 1024,
};
static struct qinit model_rinit = {
	.qi_putp = model_rput, .qi_qopen = model_open, .qi_qclose = model_close,
	.qi_minfo = &model_minfo,
};
static struct qinit model_winit = {
	.qi_putp = model_wput, .qi_srvp = model_wsrv, .qi_minfo = &model_minfo,
};
static struct streamtab model_streamtab = {
	.st_rdinit = &model_rinit, .st_wrinit = &model_winit,
};

void model_module_init(void)
{
	streams_register("model", &model_streamtab);
}
