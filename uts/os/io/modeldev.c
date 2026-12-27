/*
 * uts/os/io/modeldev.c -- /dev/model, the weights of a language model
 * ===================================================================
 *
 * The phone bundle has a kernel file with two segments:
 * the kernel, and at MODEL_BASE a model that QEMU has put in memory before our
 * first instruction (ADR-0005).  Nothing has to be read, so there is no disk
 * driver here: a program maps the pages themselves.
 *
 *     fd = open("/dev/model", O_RDONLY);
 *     p  = mmap(0, length, PROT_READ, MAP_SHARED, fd, 0);
 *
 * model_mmap() is SVR4's d_mmap: which physical memory is at this offset of the
 * device?  sys_mmap_impl asks for each 2 MB and maps them read-only.  All
 * processes share them, fork passes them on, and nobody can write them.  read()
 * says end of file at once: a gigabyte of numbers is of no use as a stream.
 *
 * In the iPhone app the machine computes the model itself (ADR-0007).  Then write() takes a
 * struct model_req and read() gives the answer.  /dev/model is a clone node, as /dev/tcp is
 * one: every open has a stream of its own, so each program has its own text in the machine and
 * gets its own answers (ADR-0015).  As a plain node all programs shared one stream and one text.
 * The pages can be mapped all the same: programs need the list of tokens from there.
 *
 * Without a model there is no /dev/model, and all memory is for everyone.
 */

#include <stddef.h>
#include <stdint.h>

#include "kappara/arch/virtio_model.h"
#include "kappara/core/printk.h"
#include "kappara/fs/vfs.h"
#include "kappara/io/cdevsw.h"
#include "kappara/io/model_req.h"
#include "kappara/io/modeldev.h"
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

static int64_t model_mmap(dev_t dev, uint64_t off)
{
	(void)dev;
	return off < model_size ? (int64_t)(MODEL_BASE + off) : -1;
}

static void model_hangup(queue_t *rq)
{
	mblk_t *hup = allocb(1, 0);
	if (!hup) return;
	hup->b_datap->db_type = M_HANGUP;
	putnext(rq, hup);
}

static int model_open(queue_t *q)
{
	static uint32_t texts;		/* only the first CPU runs this */
	if (virtio_model_present())
		q->q_ptr = (void *)(uintptr_t)++texts;
	else
		model_hangup(q);
	return 0;
}

static int model_close(queue_t *q)
{
	if (!virtio_model_present()) return 0;
	virtio_model_forget(q);
	mblk_t *mp = allocb(sizeof(struct model_req), 0);
	if (!mp) return 0;
	kmemset(mp->b_wptr, 0, sizeof(struct model_req));
	((struct model_req *)mp->b_wptr)->op   = MODEL_CLOSE;
	((struct model_req *)mp->b_wptr)->text = (uint32_t)(uintptr_t)q->q_ptr;
	mp->b_wptr += sizeof(struct model_req);
	if (virtio_model_ask(NULL, mp) < 0) freemsg(mp);
	return 0;
}

static int model_rput(queue_t *q, mblk_t *mp) { return putnext(q, mp); }

static int model_wput(queue_t *q, mblk_t *mp)
{
	if (mp->b_datap->db_type == M_IOCTL) {
		mp->b_datap->db_type = M_IOCNAK;
		return putnext(RD(q), mp);
	}
	struct model_req *r = (struct model_req *)mp->b_rptr;
	if (!virtio_model_present() || mp->b_datap->db_type != M_DATA
	 || mp->b_wptr - mp->b_rptr != (long)sizeof(struct model_req)
	 || r->op >= MODEL_CLOSE) {
		freemsg(mp);
		if (virtio_model_present()) model_hangup(RD(q));	/* or it waits forever */
		return 0;
	}
	r->text = (uint32_t)(uintptr_t)RD(q)->q_ptr;
	if (virtio_model_ask(RD(q), mp) < 0) {
		freemsg(mp);
		model_hangup(RD(q));
	}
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
static struct qinit model_winit = { .qi_putp = model_wput, .qi_minfo = &model_minfo };
static struct streamtab model_streamtab = {
	.st_rdinit = &model_rinit, .st_wrinit = &model_winit,
};

void model_init(void)
{
	if (!model_size) return;
	if (cdev_register(CDEV_MAJ_MODEL, "model", &model_streamtab, CDEV_CLONE) < 0) return;
	cdev_set_mmap(CDEV_MAJ_MODEL, model_mmap);
	vfs_mknod_chrdev(vfs_lookup("/dev"), "model", MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_MODEL));
}
