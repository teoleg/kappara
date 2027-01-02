/*
 * uts/virt/virtio_console.c -- a line on which the machine around us asks how we are
 *
 * The dashboard of the iPhone app shows what /proc says (docs/APP.md).  It asks over a virtio
 * console, which QEMU has too.  One line is one question:
 *
 *     ps          the name of a file in /proc.  The answer is the file and a 0 byte;
 *                 only the 0 byte if there is no such file
 *     halt        switch off, as the command halt does
 *     ts, eevdf   the command dispadmin changes the scheduler and saves that (ADR-0036), and the
 *                 answer is /proc/runq as it is then
 *     ftrace ...  the command ftrace, with what stands behind it.  The answer is what was wrong
 *                 with it, and a 0 byte (ADR-0074)
 *     trace_pipe_raw   what ftrace has written down, as it stands in its buffer: struct ftrace_raw
 *                 and the steps, and then a 0 byte in a piece of its own.  The name is Linux's
 *
 * The kernel thread `monitor` answers, one question after the other.  It sleeps until one
 * comes, so a dashboard that nobody looks at costs nothing.
 *
 * The device also says how big the window is that shows tty0 to tty3, and tells when that
 * changes: a phone is turned, its keyboard appears, or the letters get another size.
 */

#include <stddef.h>
#include <stdint.h>

#include "kappara/arch/intr.h"
#include "kappara/arch/psci.h"
#include "kappara/arch/virtio_console.h"
#include "kappara/core/ftrace.h"
#include "kappara/core/pmm.h"
#include "kappara/core/printk.h"
#include "kappara/core/spinlock.h"
#include "kappara/core/string.h"
#include "kappara/fs/vfs.h"
#include "kappara/io/tty.h"
#include "kappara/proc/sched.h"
#include "kappara/proc/signal.h"
#include "kappara/proc/user.h"
#include "platform.h"
#include "virtio_mmio.h"

#define VIRTIO_DEV_CONSOLE	3
#define F_SIZE			(1u << 0)	/* bit 0: the window's size is in the config */
#define F_VERSION_1		(1u << 0)	/* bit 32 */
#define INT_CONFIG		(1u << 1)
#define NAME_MAX		31

enum { ASK, ANSWER };			/* the queues of a virtio console */

struct line {
	struct vring_desc  *desc;	/* one page, and only the first descriptor is used */
	struct vring_avail *avail;
	struct vring_used  *used;
	char               *page;	/* what goes over it */
	uint16_t            seen;
};

static struct {
	uintptr_t         mmio;		/* 0: there is none */
	uint32_t          sized;	/* F_SIZE, if it has that */
	struct line       q[2];
	struct wait_queue wait;		/* the thread, for a queue to move on */
} vc;

static uint32_t rd(unsigned reg) { return *(volatile uint32_t *)(vc.mmio + reg); }
static void wr(unsigned reg, uint32_t v) { *(volatile uint32_t *)(vc.mmio + reg) = v; }

static void wr64(unsigned reg_lo, const void *p)
{
	uint64_t a = (uint64_t)(uintptr_t)p;
	wr(reg_lo, (uint32_t)a);
	wr(reg_lo + 4, (uint32_t)(a >> 32));
}

/* Give len bytes of memory to the device: to fill them, or to take them. */
static void give(int n, const void *at, uint32_t len)
{
	struct line *l = &vc.q[n];
	l->desc[0] = (struct vring_desc){ (uint64_t)(uintptr_t)at, len,
	                                  n == ASK ? VDESC_WRITE : 0, 0 };
	l->avail->ring[l->avail->idx % VQ_NUM] = 0;
	__asm__ volatile ("dmb sy" ::: "memory");
	l->avail->idx = (uint16_t)(l->avail->idx + 1);
	__asm__ volatile ("dsb sy" ::: "memory");
	wr(VMMIO_QNOTIFY, (uint32_t)n);
}

/* Sleep until the device gives it back.  Returns how many bytes it has put in. */
static uint32_t take(int n)
{
	struct line *l = &vc.q[n];
	for (;;) {
		unsigned long flags = spin_lock_irq_save(&vc.wait.sq_lock);
		if (((volatile struct vring_used *)l->used)->idx != l->seen) {
			spin_unlock_irq_restore(&vc.wait.sq_lock, flags);
			__asm__ volatile ("dmb sy" ::: "memory");
			return l->used->ring[l->seen++ % VQ_NUM].len;
		}
		kthread_sleep_on_locked(&vc.wait, flags);
	}
}

static void send(const void *at, uint32_t len)
{
	give(ANSWER, at, len);
	take(ANSWER);
}

static void send_file(const char *name)
{
	char path[NAME_MAX + 8] = "/proc/";
	size_t at = 6;
	long n = 0;
	while (*name) path[at++] = *name++;
	path[at] = 0;
	int fd = vfs_lookup(path) ? sys_open_impl(path, 0) : -1;
	if (fd >= 0) {
		while ((n = sys_read_impl(fd, vc.q[ANSWER].page, PAGE_SIZE)) > 0)
			send(vc.q[ANSWER].page, (uint32_t)n);
		sys_close_impl(fd);
	}
}

/* One way to change the scheduler, for the app as for everybody: the command. */
static void dispadmin(const char *cls)
{
	const char *const argv[] = { "/bin/dispadmin", "-d", cls };
	if (sys_wait_impl((int)sys_execve_impl(argv[0], 3, argv)))
		kprintf("monitor: dispadmin -d %s failed\n", cls);
}

static void answer(const char *line, uint32_t len)
{
	char name[NAME_MAX + 1];
	uint32_t n = 0;
	while (n < len && n < NAME_MAX && ((line[n] >= 'a' && line[n] <= 'z') || line[n] == '_')) {
		name[n] = line[n];
		n++;
	}
	name[n] = 0;
	if (!kstrcmp(name, "halt")) machine_off();
	if (!kstrcmp(name, "ftrace")) {
		const char *wrong = ftrace_command(line + n, len - n);
		if (*wrong) send(wrong, (uint32_t)kstrlen(wrong));
	} else if (!kstrcmp(name, "trace_pipe_raw")) {
		ftrace_raw(send);
	} else {
		const char *cls = !kstrcmp(name, "ts") ? "TS" : !kstrcmp(name, "eevdf") ? "EEVDF" : NULL;
		if (cls) dispadmin(cls);
		send_file(cls ? "runq" : name);
	}
}

static void monitor(void *unused)
{
	(void)unused;
	for (;;) {
		give(ASK, vc.q[ASK].page, PAGE_SIZE);
		uint32_t len = take(ASK);
		answer(vc.q[ASK].page, len);
		vc.q[ANSWER].page[0] = 0;
		send(vc.q[ANSWER].page, 1);
	}
}

static void window(void)
{
	uint32_t size = vc.sized ? rd(VMMIO_CONFIG) : 0;	/* columns, and rows above them */
	struct winsize w = { .ws_col = (uint16_t)size, .ws_row = (uint16_t)(size >> 16) };
	if (!w.ws_col || !w.ws_row) return;
	for (int i = 0; i < NTTY_VISIBLE; i++) tty_set_winsize(i, &w);
}

static void virtio_console_irq(void)
{
	if (!vc.mmio) return;
	uint32_t why = rd(VMMIO_INT_STATUS);
	if (!why) return;
	wr(VMMIO_INT_ACK, why);
	if (why & INT_CONFIG) window();
	/* With the lock, or it could come between a look at the queue and going to sleep. */
	unsigned long flags = spin_lock_irq_save(&vc.wait.sq_lock);
	spin_unlock_irq_restore(&vc.wait.sq_lock, flags);
	kthread_wake_all(&vc.wait);
}

static int setup_line(int n)
{
	struct line *l = &vc.q[n];
	wr(VMMIO_QSEL, (uint32_t)n);
	if (rd(VMMIO_QNUM_MAX) < VQ_NUM) return -1;
	l->desc  = pmm_alloc();
	l->avail = pmm_alloc();
	l->used  = pmm_alloc();
	l->page  = pmm_alloc();
	if (!l->desc || !l->avail || !l->used || !l->page) return -1;
	kmemset(l->desc,  0, PAGE_SIZE);
	kmemset(l->avail, 0, PAGE_SIZE);
	kmemset(l->used,  0, PAGE_SIZE);
	wr(VMMIO_QNUM, VQ_NUM);
	wr64(VMMIO_QDESC_LO, l->desc);
	wr64(VMMIO_QDRV_LO,  l->avail);
	wr64(VMMIO_QDEV_LO,  l->used);
	wr(VMMIO_QREADY, 1);
	return 0;
}

static int setup(void)
{
	const uint32_t found = VS_ACKNOWLEDGE | VS_DRIVER;
	wr(VMMIO_STATUS, 0);
	wr(VMMIO_STATUS, VS_ACKNOWLEDGE);
	wr(VMMIO_STATUS, found);
	wr(VMMIO_DEV_FEAT_SEL, 0);
	vc.sized = rd(VMMIO_DEV_FEAT) & F_SIZE;
	wr(VMMIO_DRV_FEAT_SEL, 0);
	wr(VMMIO_DRV_FEAT, vc.sized);
	wr(VMMIO_DRV_FEAT_SEL, 1);
	wr(VMMIO_DRV_FEAT, F_VERSION_1);
	wr(VMMIO_STATUS, found | VS_FEATURES_OK);
	if (!(rd(VMMIO_STATUS) & VS_FEATURES_OK)) return -1;
	if (setup_line(ASK) < 0 || setup_line(ANSWER) < 0) return -1;
	wr(VMMIO_STATUS, found | VS_FEATURES_OK | VS_DRIVER_OK);
	window();
	return 0;
}

/* After sched_init: it starts a thread. */
void virtio_console_init(void)
{
	for (unsigned slot = 0; slot < PLAT_VIRTIO_MMIO_MAX; slot++) {
		vc.mmio = PLAT_VIRTIO_MMIO_BASE + (uintptr_t)slot * PLAT_VIRTIO_MMIO_STRIDE;
		if (rd(VMMIO_MAGIC) != VIRTIO_MAGIC || rd(VMMIO_VERSION) != 2
		 || rd(VMMIO_DEVICE_ID) != VIRTIO_DEV_CONSOLE) continue;
		if (setup() < 0) {
			wr(VMMIO_STATUS, VS_FAILED);
			break;
		}
		intr_add(48 + slot, INTR_CONSOLE, virtio_console_irq);
		kthread_create("monitor", monitor, NULL);
		return;
	}
	vc.mmio = 0;
}
