/*
 * ios/emu/devices.c -- interrupt controller, timer, clock, serial port, disk, network card
 *
 * The addresses are those of QEMU's `virt` machine, and each device does only what
 * the drivers in uts/virt/ need:
 *
 *   0x08000000  GICv3 distributor      0x080a0000  redistributors, one for each CPU
 *   0x09000000  PL011 serial port      0x09010000  PL031 clock chip
 *   0x0a000000  32 places for virtio devices
 *
 * All priorities are equal, so an interrupt never interrupts another.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "emu.h"
#include "net.h"
#include "../../include/kappara/io/model_req.h"

#define GICD		0x08000000UL
#define GICR		0x080a0000UL
#define UART		0x09000000UL
#define CLOCK_CHIP	0x09010000UL	/* boot.c tells kappara */
#define VIRTIO		0x0a000000UL
#define VIRTIO_SLOTS	32
#define VIRTIO_STRIDE	0x200UL
#define TIMER_PPI	30
#define VTIMER_PPI	27
#define NO_IRQ		1023

struct machine machine = {
	.lock = PTHREAD_MUTEX_INITIALIZER,
	.busy = PTHREAD_COND_INITIALIZER,
};

static pthread_cond_t model_work = PTHREAD_COND_INITIALIZER;
static pthread_t model_runs, ticker_runs;
static pthread_cond_t answered = PTHREAD_COND_INITIALIZER;	/* see monitor_ask */
/* An answer of kappara has no fixed length: the list of open streams grows with every
 * connection.  The room for it begins small and doubles, up to MONITOR_MOST. */
#define MONITOR_FIRST	4096
#define MONITOR_MOST	(1u << 20)

static void lock(void)   { pthread_mutex_lock(&machine.lock); }
static void unlock(void) { pthread_mutex_unlock(&machine.lock); }

/* ---- time ---------------------------------------------------------- */

static uint64_t started;		/* when the machine was switched on */

static uint64_t host_ticks(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return ((uint64_t)t.tv_sec * 1000000000 + (uint64_t)t.tv_nsec) / 16;
}

uint64_t counter(void) { return host_ticks() - started; }

static bool timer_rings(uint64_t ctl, uint64_t cval, uint64_t now)
{
	return (ctl & 3) == 1 && now >= cval;
}

static struct { uint64_t ctl, cval; } dummy;

static bool timer_field(struct cpu *s, unsigned reg, uint64_t **ctl, uint64_t **cval)
{
	switch (reg & ~7u) {
	case SYSREG(3, 3, 14, 2, 0): *ctl = &s->cntp_ctl; *cval = &s->cntp_cval; return true;
	case SYSREG(3, 3, 14, 3, 0): *ctl = &s->cntv_ctl; *cval = &s->cntv_cval; return true;
	}
	*ctl = &dummy.ctl;
	*cval = &dummy.cval;
	return false;
}

bool timer_read(struct cpu *s, unsigned reg, uint64_t *v)
{
	uint64_t *ctl, *cval, now = counter();
	if (reg == SYSREG(3, 3, 14, 0, 0)) { *v = CNTFRQ; return true; }
	if (reg == SYSREG(3, 3, 14, 0, 1) || reg == SYSREG(3, 3, 14, 0, 2)) { *v = now; return true; }
	if (!timer_field(s, reg, &ctl, &cval)) return false;
	switch (reg & 7) {
	case 0: *v = (uint32_t)(*cval - now); return true;
	case 1: *v = (*ctl & 3) | (*ctl & 1 && now >= *cval ? 4 : 0); return true;
	case 2: *v = *cval; return true;
	}
	return false;
}

bool timer_write(struct cpu *s, unsigned reg, uint64_t v)
{
	uint64_t *ctl, *cval;
	if (!timer_field(s, reg, &ctl, &cval)) return false;
	lock();
	switch (reg & 7) {
	case 0: *cval = counter() + (uint64_t)(int64_t)(int32_t)v; break;
	case 1: *ctl = v & 3; break;
	case 2: *cval = v; break;
	}
	unlock();
	return true;
}

/* ---- interrupts ---------------------------------------------------- */

static struct {
	uint32_t enabled[32], level[32], group[32];	/* one bit for each */
	uint32_t ctlr;
} gic;

/* The interrupt to deliver now, or NO_IRQ.  Under the lock. */
static unsigned pending(struct cpu *s)
{
	if (s->irq_active || !s->igrpen || s->pmr <= 0xa0) return NO_IRQ;
	uint64_t now = counter();
	uint32_t mine = s->private_pending;
	if (timer_rings(s->cntp_ctl, s->cntp_cval, now)) mine |= 1u << TIMER_PPI;
	if (timer_rings(s->cntv_ctl, s->cntv_cval, now)) mine |= 1u << VTIMER_PPI;
	mine &= s->private_enabled;
	if (mine) return (unsigned)__builtin_ctz(mine);
	if (s->id == 0)			/* the shared ones all go to the first CPU */
		for (unsigned i = 1; i < 32; i++) {
			uint32_t on = gic.level[i] & gic.enabled[i];
			if (on) return 32 * i + (unsigned)__builtin_ctz(on);
		}
	return NO_IRQ;
}

bool irq_waiting(struct cpu *s)
{
	lock();
	bool yes = pending(s) != NO_IRQ;
	unlock();
	return yes;
}

static void notice(struct cpu *s)	/* under the lock */
{
	cpu_kick(s);
	pthread_cond_signal(&s->wake);
}

void cpus_kick_locked(void)
{
	for (unsigned i = 0; i < machine.ncpus; i++) notice(machine.cpus[i]);
}

/* A shared interrupt's line; the lock is held. */
static void set_level(unsigned intid, bool on)
{
	uint32_t bit = 1u << intid % 32, *w = &gic.level[intid / 32];
	*w = on ? *w | bit : *w & ~bit;
	if (on) notice(machine.cpus[0]);
}

bool icc_read(struct cpu *s, unsigned reg, uint64_t *v)
{
	switch (reg) {
	case SYSREG(3, 0, 12, 12, 0): {		/* IAR1 */
		lock();
		unsigned irq = pending(s);
		if (irq != NO_IRQ) s->irq_active = 1;
		if (irq < 16) s->private_pending &= ~(1u << irq);
		unlock();
		*v = irq;
		return true;
	}
	case SYSREG(3, 0, 12, 12, 5): *v = 7; return true;		/* SRE */
	case SYSREG(3, 0, 12, 12, 7): *v = (uint64_t)s->igrpen; return true;
	case SYSREG(3, 0, 4, 6, 0):   *v = s->pmr; return true;
	case SYSREG(3, 0, 12, 12, 3): case SYSREG(3, 0, 12, 12, 4): *v = 0; return true;
	}
	return false;
}

bool icc_write(struct cpu *s, unsigned reg, uint64_t v)
{
	switch (reg) {
	case SYSREG(3, 0, 12, 12, 1):		/* EOIR1 */
		lock();
		s->irq_active = 0;
		cpu_kick(s);			/* there may be another one */
		unlock();
		return true;
	case SYSREG(3, 0, 12, 11, 5):		/* SGI1R: to other CPUs */
		lock();
		for (unsigned i = 0; i < machine.ncpus; i++)
			if (v >> 40 & 1 ? i != s->id : v >> i & 1) {
				machine.cpus[i]->private_pending |= 1u << (v >> 24 & 15);
				notice(machine.cpus[i]);
			}
		unlock();
		return true;
	case SYSREG(3, 0, 12, 12, 7): s->igrpen = v & 1; cpu_kick(s); return true;
	case SYSREG(3, 0, 4, 6, 0):   s->pmr = v & 0xff; cpu_kick(s); return true;
	case SYSREG(3, 0, 12, 12, 3): case SYSREG(3, 0, 12, 12, 4):
	case SYSREG(3, 0, 12, 12, 5): return true;
	}
	return false;
}

static uint32_t gicd_read(uint64_t at)
{
	unsigned n = (unsigned)(at & 0x7f) / 4;
	switch (at >> 7) {
	case 0x000 / 0x80:
		return at == 0 ? gic.ctlr : at == 4 ? 0x780000 | 7 : 0;	/* TYPER: 256 lines */
	case 0x080 / 0x80: return gic.group[n];
	case 0x100 / 0x80: case 0x180 / 0x80: return gic.enabled[n];
	case 0x200 / 0x80: case 0x280 / 0x80: return gic.level[n];
	}
	if (at >= 0x400 && at < 0x800) return 0xa0a0a0a0;
	if (at == 0xffe8) return 0x3b;		/* PIDR2: GICv3 */
	return 0;
}

static void gicd_write(uint64_t at, uint32_t v)
{
	unsigned n = (unsigned)(at & 0x7f) / 4;
	switch (at >> 7) {
	case 0x000 / 0x80: if (at == 0) gic.ctlr = v; break;
	case 0x080 / 0x80: gic.group[n] = v; break;
	case 0x100 / 0x80: gic.enabled[n] |= v; notice(machine.cpus[0]); break;
	case 0x180 / 0x80: gic.enabled[n] &= ~v; break;
	}
}

static uint32_t gicr_read(uint64_t at)
{
	unsigned id = (unsigned)(at >> 17);
	if (id >= machine.ncpus) return 0;
	at &= 0x1ffff;
	if (at == 8) return id << 8 | (id + 1 == machine.ncpus ? 1u << 4 : 0);	/* TYPER */
	if (at == 0xc) return id;
	if (at == 0xffe8) return 0x3b;
	if (at == 0x10100 || at == 0x10180) return machine.cpus[id]->private_enabled;
	return 0;
}

static void gicr_write(uint64_t at, uint32_t v)
{
	unsigned id = (unsigned)(at >> 17);
	if (id >= machine.ncpus) return;
	struct cpu *s = machine.cpus[id];
	at &= 0x1ffff;
	if (at == 0x10100) { s->private_enabled |= v; notice(s); }
	if (at == 0x10180) s->private_enabled &= ~v;
}

/* ---- WFI and the clock's tick --------------------------------------- */

static bool all_idle(void)
{
	for (unsigned i = 0; i < machine.ncpus; i++)
		if (machine.cpus[i]->on && !machine.cpus[i]->idle) return false;
	return true;
}

/* A CPU that waits looks at its timers itself.  For those that run, this thread
 * does it every half millisecond; it sleeps when there are none. */
static void *ticker(void *unused)
{
	(void)unused;
	const struct timespec nap = { 0, 500000 };
	while (!__atomic_load_n(&machine.stop, __ATOMIC_SEQ_CST)) {
		nanosleep(&nap, NULL);
		lock();
		while (all_idle() && !machine.stop) pthread_cond_wait(&machine.busy, &machine.lock);
		uint64_t now = counter();
		for (unsigned i = 0; i < machine.ncpus; i++) {
			struct cpu *s = machine.cpus[i];
			if (s->on && !s->idle && !s->irq_active
			 && (timer_rings(s->cntp_ctl, s->cntp_cval, now)
			  || timer_rings(s->cntv_ctl, s->cntv_cval, now))) cpu_kick(s);
		}
		unlock();
	}
	return NULL;
}

/* Until an interrupt is pending, masked or not. */
void cpu_wait(struct cpu *s)
{
	lock();
	__atomic_store_n(&s->idle, 1, __ATOMIC_SEQ_CST);
	while (pending(s) == NO_IRQ && !machine.stop) {
		uint64_t next = ~0UL;
		if ((s->cntp_ctl & 3) == 1) next = s->cntp_cval;
		if ((s->cntv_ctl & 3) == 1 && s->cntv_cval < next) next = s->cntv_cval;
		if (next == ~0UL) {
			pthread_cond_wait(&s->wake, &machine.lock);
			continue;
		}
		uint64_t now = counter(), ns = next > now ? (next - now) * 16 : 0;
		struct timespec t;
		clock_gettime(CLOCK_REALTIME, &t);
		if (ns > 1000000000) ns = 1000000000;
		t.tv_nsec += (long)ns;
		if (t.tv_nsec >= 1000000000) { t.tv_nsec -= 1000000000; t.tv_sec++; }
		pthread_cond_timedwait(&s->wake, &machine.lock, &t);
	}
	__atomic_store_n(&s->idle, 0, __ATOMIC_SEQ_CST);
	pthread_cond_signal(&machine.busy);
	unlock();
	cpu_kick(s);
}

/* ---- power --------------------------------------------------------- */

static void stop_locked(void)
{
	if (!machine.ncpus) return;
	__atomic_store_n(&machine.stop, 1, __ATOMIC_SEQ_CST);
	cpus_kick_locked();
	pthread_cond_signal(&machine.busy);
	pthread_cond_signal(&model_work);
	pthread_cond_broadcast(&answered);
}

void machine_stop(void)
{
	lock();
	stop_locked();
	unlock();
}

static void *cpu_thread(void *s) { cpu_run(s); return NULL; }

uint64_t psci(struct cpu *s, uint64_t fn, uint64_t a, uint64_t b, uint64_t c)
{
	const uint64_t invalid = (uint64_t)-2, already = (uint64_t)-4;
	(void)s;
	switch (fn) {
	case 0x84000000: return 0x10000;			/* version 1.0 */
	case 0x84000009: machine.again = 1; machine_stop(); return 0;
	case 0x84000008: machine_stop(); return 0;
	case 0xc4000004:					/* does it exist, is it on? */
		if (a >= machine.ncpus) return invalid;
		return !machine.cpus[a]->on;
	case 0xc4000003: {
		if (a >= machine.ncpus) return invalid;
		struct cpu *t = machine.cpus[a];
		if (t->on) return already;
		t->pc   = b;
		t->x[0] = c;
		lock();
		__atomic_store_n(&t->on, 1, __ATOMIC_SEQ_CST);
		t->attention = 1;		/* it may have to stop at once */
		pthread_cond_signal(&machine.busy);
		unlock();
		start_thread(&t->thread, cpu_thread, t);
		return 0;
	}
	}
	return (uint64_t)-1;
}

/* ---- serial port --------------------------------------------------- */

static struct { uint8_t buf[4096]; unsigned head, tail; } input;
void (*serial_output)(uint8_t c);

size_t serial_input(const uint8_t *p, size_t n)
{
	size_t took = 0;
	lock();
	while (took < n && input.tail - input.head < sizeof input.buf)
		input.buf[input.tail++ % sizeof input.buf] = p[took++];
	unlock();
	return took;
}

static uint32_t uart_read(uint64_t at)
{
	bool empty = input.head == input.tail;
	switch (at) {
	case 0x00: return empty ? 0 : input.buf[input.head++ % sizeof input.buf];
	case 0x18: return 0x80 | (empty ? 0x10 : 0);
	}
	return 0;
}

/* ---- virtio -------------------------------------------------------- */

struct queue {
	uint32_t num, ready;
	uint64_t desc, avail, used;
	uint16_t seen;			/* requests taken from `avail` so far */
};

struct virtio {
	uint32_t     id;		/* 0: nothing here */
	uint32_t     status, dev_sel, drv_sel, qsel, interrupt;
	uint64_t     features, taken;	/* offered, and what the driver took */
	uint8_t      config[16];
	struct queue q[2];
	void       (*notify)(struct virtio *d, unsigned q);
	unsigned     intid;
};
static struct virtio slots[VIRTIO_SLOTS];

struct desc { uint64_t addr; uint32_t len; uint16_t flags, next; };
#define DESC_NEXT	1
#define DESC_WRITE	2

static uint32_t virtio_read(struct virtio *d, uint64_t at, unsigned size)
{
	if (at >= 0x100) {
		uint32_t v = 0;
		if (at - 0x100 + size <= sizeof d->config) memcpy(&v, d->config + at - 0x100, size);
		return v;
	}
	const struct queue *q = &d->q[d->qsel & 1];
	switch (at) {
	case 0x00: return 0x74726976;
	case 0x04: return 2;
	case 0x08: return d->id;
	case 0x0c: return 0x4150504b;
	case 0x10: return (uint32_t)(d->dev_sel ? d->features >> 32 : d->features);
	case 0x34: return d->id && d->qsel < 2 ? 256 : 0;
	case 0x44: return q->ready;
	case 0x60: return d->interrupt;
	case 0x70: return d->status;
	}
	return 0;
}

static void half(uint64_t *v, bool high, uint32_t x)
{
	*v = high ? (*v & 0xffffffff) | (uint64_t)x << 32 : (*v & ~0xffffffffUL) | x;
}

static void virtio_write(struct virtio *d, uint64_t at, uint32_t v)
{
	struct queue *q = &d->q[d->qsel & 1];
	switch (at) {
	case 0x14: d->dev_sel = v; break;
	case 0x20: half(&d->taken, d->drv_sel, v); break;
	case 0x24: d->drv_sel = v; break;
	case 0x30: d->qsel = v; break;
	case 0x38: q->num = v; break;
	case 0x44: q->ready = v; break;
	case 0x50: if (v < 2 && d->notify && d->q[v].ready) d->notify(d, v); break;
	case 0x64:
		d->interrupt &= ~v;
		if (!d->interrupt) set_level(d->intid, false);
		break;
	case 0x70:
		d->status = v;
		if (!v) memset(d->q, 0, sizeof d->q);
		break;
	case 0x80: case 0x84: half(&q->desc,  at & 4, v); break;
	case 0x90: case 0x94: half(&q->avail, at & 4, v); break;
	case 0xa0: case 0xa4: half(&q->used,  at & 4, v); break;
	}
}

/* Bytes in RAM from pa on, or NULL if they are not all there. */
static uint8_t *dma(uint64_t pa, uint64_t len)
{
	return pa >= RAM_BASE && len <= machine.ram_size
	    && pa - RAM_BASE <= machine.ram_size - len ? ram_at(pa) : NULL;
}

/* The next request of a queue: its first descriptor, or -1. */
static int next_request(struct queue *q)
{
	uint16_t *avail = (uint16_t *)dma(q->avail, 4 + 2 * (uint64_t)q->num);
	if (!avail || !q->num) return -1;
	if (__atomic_load_n(&avail[1], __ATOMIC_ACQUIRE) == q->seen) return -1;
	return avail[2 + q->seen++ % q->num];
}

static bool get_desc(struct queue *q, unsigned i, struct desc *d)
{
	const uint8_t *p = i < q->num ? dma(q->desc + 16 * (uint64_t)i, 16) : NULL;
	if (p) memcpy(d, p, 16);
	return p != NULL;
}

static void done(struct virtio *d, struct queue *q, unsigned first, uint32_t len)
{
	uint8_t *used = dma(q->used, 4 + 8 * (uint64_t)q->num);
	uint16_t *avail = (uint16_t *)dma(q->avail, 4), at;
	if (!used || !avail) return;
	memcpy(&at, used + 2, 2);
	uint32_t e[2] = { first, len };
	memcpy(used + 4 + 8 * (at % q->num), e, 8);
	__atomic_store_n((uint16_t *)(used + 2), (uint16_t)(at + 1), __ATOMIC_RELEASE);
	if (!(avail[0] & 1)) {
		d->interrupt |= 1;
		set_level(d->intid, true);
	}
}

/* ---- disk ---------------------------------------------------------- */

static int disk = -1;	/* also -1 after devices_free */

#define DISK_FLUSH	(1UL << 9)	/* the feature: the driver says when the order matters */

/* What the disk got so far reaches it before what comes later, also when the phone stops.  That
 * takes milliseconds there, so the other devices do not wait for it.  With fsync alone the phone may
 * still take the writes in any order. */
static bool disk_flush(void)
{
	bool ok = false;
	unlock();
#ifdef F_BARRIERFSYNC
	ok = fcntl(disk, F_BARRIERFSYNC) == 0;
#endif
	ok = ok || fsync(disk) == 0;
	lock();
	return ok;
}

static bool disk_transfer(bool write, uint8_t *p, uint64_t len, uint64_t at)
{
	while (len) {
		ssize_t n = write ? pwrite(disk, p, len, (off_t)at) : pread(disk, p, len, (off_t)at);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) return false;
		p += n;
		at += (uint64_t)n;
		len -= (uint64_t)n;
	}
	return true;
}

static void disk_notify(struct virtio *d, unsigned which)
{
	struct queue *q = &d->q[which];
	int first;
	while ((first = next_request(q)) >= 0) {
		struct { uint32_t type, reserved; uint64_t sector; } head;
		struct desc e;
		uint8_t *status = NULL, *p;
		uint32_t written = 1;
		if (!get_desc(q, (unsigned)first, &e) || e.len < sizeof head
		 || !(p = dma(e.addr, e.len))) return;
		memcpy(&head, p, sizeof head);
		bool ok = head.type <= 1 || head.type == 4;
		uint64_t at = head.sector * 512;
		for (unsigned n = 0; e.flags & DESC_NEXT && n < 256; n++) {
			if (!get_desc(q, e.next, &e) || !(p = dma(e.addr, e.len))) return;
			if (!(e.flags & DESC_NEXT)) { status = p; break; }
			if (head.type <= 1) ok = ok && disk_transfer(head.type, p, e.len, at);
			if (head.type == 0) written += e.len;
			at += e.len;
		}
		/* A driver that does not take DISK_FLUSH counts on each write. */
		if (head.type == 4 || (ok && head.type == 1 && !(d->taken & DISK_FLUSH)))
			ok = disk_flush();
		if (status) *status = ok ? 0 : 1;
		done(d, q, (unsigned)first, written);
	}
}

int disk_open(const char *path)
{
	struct stat st;
	disk = open(path, O_RDWR);
	if (disk < 0 || fstat(disk, &st) < 0) return -1;
	struct virtio *d = &slots[31];
	uint64_t sectors = (uint64_t)st.st_size / 512;
	d->id       = 2;
	d->features = 1UL << 32 | DISK_FLUSH;	/* bit 32: VERSION_1 */
	d->notify   = disk_notify;
	memcpy(d->config, &sectors, 8);
	return 0;
}

/* ---- the network card ---------------------------------------------- */

/* In front of each packet is a header that says nothing here: all zero. */
#define NET_HEADER	10
#define NET_SLOT	28

static void net_notify(struct virtio *d, unsigned which)
{
	struct queue *q = &d->q[which];
	int first;
	if (which != 1) return;			/* new room; net_receive looks itself */
	while ((first = next_request(q)) >= 0) {
		uint8_t frame[NET_HEADER + 1514], *p;
		size_t n = 0;
		struct desc e = { .flags = DESC_NEXT, .next = (uint16_t)first };
		for (unsigned i = 0; e.flags & DESC_NEXT && i < 16; i++) {
			if (!get_desc(q, e.next, &e) || !(p = dma(e.addr, e.len))) break;
			if (e.len > sizeof frame - n) { n = 0; break; }
			memcpy(frame + n, p, e.len);
			n += e.len;
		}
		if (n > NET_HEADER) net_send(frame + NET_HEADER, n - NET_HEADER);
		done(d, q, (unsigned)first, 0);
	}
}

bool net_receive(const uint8_t *frame, size_t n)
{
	struct virtio *d = &slots[NET_SLOT];
	struct desc e;
	uint8_t *p;
	bool ok = false;
	lock();
	int first = machine.ncpus && d->status & 4 ? next_request(&d->q[0]) : -1;
	if (first >= 0 && get_desc(&d->q[0], (unsigned)first, &e) && e.len >= n + NET_HEADER
	 && (p = dma(e.addr, n + NET_HEADER))) {
		memset(p, 0, NET_HEADER);
		memcpy(p + NET_HEADER, frame, n);
		done(d, &d->q[0], (unsigned)first, (uint32_t)n + NET_HEADER);
		ok = true;
	}
	unlock();
	return ok;
}

static void net_card(void)
{
	static const uint8_t mac[6] = { 0x52, 0x54, 0, 0x12, 0x34, 0x56 };
	struct virtio *d = &slots[NET_SLOT];
	d->id       = 1;
	d->features = 1UL << 32 | 1UL << 5;	/* VERSION_1, MAC */
	d->notify   = net_notify;
	memcpy(d->config, mac, 6);
}

/* ---- the language model -------------------------------------------- */


static void model_notify(struct virtio *d, unsigned which)
{
	(void)d;
	(void)which;
	pthread_cond_signal(&model_work);
}

/* One request after the other, on a thread of its own: each takes milliseconds.
 *
 * Every program has a text of its own, but what the model keeps while it reads is there once:
 * a change from one text to another reads the whole text again (model.c).  So the machine stays
 * with one text as long as that keeps asking, and a request for another text waits here.  The
 * turn goes on when the text has not asked for TURN_NS, or when its program has closed the file;
 * then the request that has waited longest has it (ADR-0015). */
#define HOLD	128			/* requests that can wait: half of the largest queue */
#define TURN_NS	250000000ULL

/* A request that waits.  The driver resets the device only when kappara starts, and then none
 * waits. */
struct held {
	unsigned         first;		/* its descriptor */
	struct model_req r;
	uint8_t         *answer;	/* where the kernel wants it */
};

static uint64_t host_ns(void) { return host_ticks() * 16; }

static void model_done(struct virtio *d, struct queue *q, const struct held *h,
		       struct model_ans *a, int error)
{
	a->error = error;
	memcpy(h->answer, a, sizeof *a);
	done(d, q, h->first, sizeof *a);
}

/* The requests that have come go behind those that wait.  One that computes nothing does not
 * wait.  A close first ends what waits for its own text: that program is gone, and the kernel
 * wants an answer for each request all the same. */
static unsigned model_take(struct virtio *d, struct queue *q, struct held *held, unsigned n,
			   uint32_t *turn)
{
	int first;
	while (q->ready && (first = next_request(q)) >= 0) {
		struct held h = { .first = (unsigned)first };
		struct model_ans a;
		struct desc e;
		uint8_t *p;
		if (!get_desc(q, h.first, &e) || e.len < sizeof h.r || !(e.flags & DESC_NEXT)
		 || !(p = dma(e.addr, sizeof h.r))) continue;
		memcpy(&h.r, p, sizeof h.r);
		if (!get_desc(q, e.next, &e) || e.len < sizeof a || !(e.flags & DESC_WRITE)
		 || !(h.answer = dma(e.addr, sizeof a))) continue;
		memset(&a, 0, sizeof a);
		if (h.r.op == MODEL_CLOSE) {
			unsigned kept = 0;
			for (unsigned i = 0; i < n; i++) {
				if (held[i].r.text == h.r.text) model_done(d, q, &held[i], &a, ECANCELED);
				else held[kept++] = held[i];
			}
			n = kept;
			if (*turn == h.r.text) *turn = 0;
		}
		if (h.r.op == MODEL_HELLO || h.r.op == MODEL_CLOSE)
			model_done(d, q, &h, &a, model_answer(&h.r, &a));
		else if (n == HOLD)
			model_done(d, q, &h, &a, EBUSY);
		else
			held[n++] = h;
	}
	return n;
}

static void *model_thread(void *arg)
{
	struct virtio *d = arg;
	struct queue *q = &d->q[0];
	static struct held held[HOLD];	/* the oldest first */
	unsigned n = 0;
	uint32_t turn = 0;		/* the text that the machine stays with; 0: none */
	uint64_t asked = 0;		/* when that one got its last answer */
	lock();
	while (!machine.stop) {
		n = model_take(d, q, held, n, &turn);
		unsigned i = 0;
		while (i < n && held[i].r.text != turn) i++;
		if (i == n && n) {		/* only other texts wait: is it their turn yet? */
			const uint64_t quiet = host_ns() - asked;
			if (turn && quiet < TURN_NS) {
				struct timespec t;
				clock_gettime(CLOCK_REALTIME, &t);
				t.tv_nsec += (long)(TURN_NS - quiet);
				if (t.tv_nsec >= 1000000000) { t.tv_nsec -= 1000000000; t.tv_sec++; }
				pthread_cond_timedwait(&model_work, &machine.lock, &t);
				continue;
			}
			i = 0;
			turn = held[0].r.text;
		}
		if (i == n) {
			pthread_cond_wait(&model_work, &machine.lock);
			continue;
		}
		const struct held h = held[i];
		memmove(held + i, held + i + 1, (n - i - 1) * sizeof *held);
		n--;
		unlock();
		struct model_ans a;
		int error = model_answer(&h.r, &a);
		lock();
		model_done(d, q, &h, &a, error);
		asked = host_ns();
	}
	unlock();
	return NULL;
}

static void model_start(void)
{
	struct virtio *d = &slots[30];
	d->id       = 0x4b41;
	d->features = 1UL << 32;
	d->notify   = model_notify;
	memcpy(d->config, &machine.rom_size, 8);
	start_thread(&model_runs, model_thread, d);
}

/* ---- all of them --------------------------------------------------- */

uint64_t device_read(struct cpu *s, uint64_t pa, unsigned size)
{
	uint64_t v = 0;
	(void)s;
	lock();
	if (pa - GICD < 0x10000)      v = gicd_read(pa - GICD);
	else if (pa - GICR < 0x20000 * MAX_CPUS) v = gicr_read(pa - GICR);
	else if (pa - UART < PAGE)    v = uart_read(pa - UART);
	/* The seconds since 1970, by this computer's or this iPhone's clock.  kappara can write them,
	 * and that does nothing: nobody sets the time of an iPhone from in here. */
	else if (pa == CLOCK_CHIP)    v = (uint32_t)time(NULL);
	else if (pa - VIRTIO < VIRTIO_SLOTS * VIRTIO_STRIDE)
		v = virtio_read(&slots[(pa - VIRTIO) / VIRTIO_STRIDE],
		                (pa - VIRTIO) % VIRTIO_STRIDE, size);
	else v = ~0UL;			/* an empty bus */
	unlock();
	return v;
}

void device_write(struct cpu *s, uint64_t pa, unsigned size, uint64_t v)
{
	(void)s;
	(void)size;
	if (pa == UART) {
		if (serial_output) serial_output((uint8_t)v);
		return;
	}
	lock();
	if (pa - GICD < 0x10000)      gicd_write(pa - GICD, (uint32_t)v);
	else if (pa - GICR < 0x20000 * MAX_CPUS) gicr_write(pa - GICR, (uint32_t)v);
	else if (pa - VIRTIO < VIRTIO_SLOTS * VIRTIO_STRIDE)
		virtio_write(&slots[(pa - VIRTIO) / VIRTIO_STRIDE],
		             (pa - VIRTIO) % VIRTIO_STRIDE, (uint32_t)v);
	unlock();
}

/* ---- how is kappara? ------------------------------------------------ */

/* A virtio console.  kappara puts a buffer for the question into queue 0, and the answer, in
 * pieces and with a 0 at the end, into queue 1. */
static struct {
	char    ask[32];		/* empty: nothing to ask, or kappara has it */
	char   *text;			/* the answer so far */
	size_t  n, room;		/* its length, and the room that it has */
	bool    complete;
	unsigned late;			/* answers to come for which nobody waits any more */
} monitor;

/* One byte of an answer; a 0 ends it.  What does not fit is left out, but the end still ends
 * the answer: else the next question would get the rest of this one, and so on for ever. */
static void monitor_byte(uint8_t c)
{
	if (monitor.n + 1 >= monitor.room && monitor.room < MONITOR_MOST) {
		char *more = realloc(monitor.text, monitor.room * 2);
		if (more) {
			monitor.text  = more;
			monitor.room *= 2;
		}
	}
	if (!c) {
		monitor.text[monitor.n] = 0;
		monitor.complete = true;
	} else if (monitor.n + 1 < monitor.room) {
		monitor.text[monitor.n++] = (char)c;
	}
}

static void monitor_notify(struct virtio *d, unsigned which)
{
	struct queue *q = &d->q[which];
	struct desc e;
	uint8_t *p;
	int first;
	if (which == 0) {
		size_t n = strlen(monitor.ask);
		if (!n || !q->ready || (first = next_request(q)) < 0) return;
		if (!get_desc(q, (unsigned)first, &e) || e.len < n || !(p = dma(e.addr, n))) return;
		memcpy(p, monitor.ask, n);
		monitor.ask[0] = 0;
		done(d, q, (unsigned)first, (uint32_t)n);
		return;
	}
	while ((first = next_request(q)) >= 0) {
		if (!get_desc(q, (unsigned)first, &e) || !(p = dma(e.addr, e.len))) return;
		for (uint32_t i = 0; i < e.len; i++) {
			if (monitor.late) {
				monitor.late -= !p[i];
			} else if (monitor.text && !monitor.complete) {
				monitor_byte(p[i]);
			}
		}
		if (monitor.complete) pthread_cond_broadcast(&answered);
		done(d, q, (unsigned)first, 0);
	}
}

/* The size of the window belongs to the same device. */
static uint16_t window[2];		/* columns and rows; 0: not known */

static void monitor_start(void)
{
	/* Somebody may still wait for an answer of the machine before: the room is theirs to free. */
	char *text = monitor.text;
	const size_t room = monitor.room;
	memset(&monitor, 0, sizeof monitor);
	monitor.text = text;
	monitor.room = room;
	struct virtio *d = &slots[29];
	d->id       = 3;
	d->features = 1UL << 32 | 1UL << 0;	/* VERSION_1, SIZE */
	d->notify   = monitor_notify;
	memcpy(d->config, window, sizeof window);
}

void window_size(unsigned cols, unsigned rows)
{
	struct virtio *d = &slots[29];
	const uint16_t size[2] = { (uint16_t)cols, (uint16_t)rows };
	lock();
	if (memcmp(size, window, sizeof size)) {
		memcpy(window, size, sizeof size);
		memcpy(d->config, size, sizeof size);
		if (machine.ncpus && d->status & 4) {	/* the driver is there */
			d->interrupt |= 2;
			set_level(d->intid, true);
		}
	}
	unlock();
}

char *monitor_ask(const char *what)
{
	static pthread_mutex_t turn = PTHREAD_MUTEX_INITIALIZER;
	struct virtio *d = &slots[29];
	struct timespec until;
	char *text = NULL;
	pthread_mutex_lock(&turn);
	lock();
	if (machine.ncpus && !machine.stop && d->status & 4		/* the driver is there */
	 && (monitor.text = malloc(MONITOR_FIRST))) {
		clock_gettime(CLOCK_REALTIME, &until);
		until.tv_sec += 2;
		snprintf(monitor.ask, sizeof monitor.ask, "%s\n", what);
		monitor.n        = 0;
		monitor.room     = MONITOR_FIRST;
		monitor.complete = false;
		monitor_notify(d, 0);
		while (!monitor.complete && !machine.stop
		    && !pthread_cond_timedwait(&answered, &machine.lock, &until)) { }
		text = monitor.text;		/* it may have moved as it grew */
		if (!monitor.complete) {
			if (!monitor.ask[0]) monitor.late++;
			monitor.ask[0] = 0;
			free(text);
			text = NULL;
		}
		monitor.text = NULL;
	}
	if (!strcmp(what, "halt")) stop_locked();	/* it did not do it itself */
	unlock();
	pthread_mutex_unlock(&turn);
	return text;
}

void devices_init(void)
{
	started = host_ticks();
	for (unsigned i = 0; i < VIRTIO_SLOTS; i++) slots[i].intid = 48 + i;
	if (machine.rom) model_start();
	monitor_start();
	if (machine.net) net_card();
	pthread_create(&ticker_runs, NULL, ticker, NULL);
}

/* After all CPUs have stopped.  Others may still call machine_stop, serial_input and
 * monitor_ask: without CPUs those do nothing. */
void devices_free(void)
{
	if (machine.net) net_stop();
	pthread_join(ticker_runs, NULL);
	if (machine.rom) pthread_join(model_runs, NULL);
	lock();
	for (unsigned i = 0; i < machine.ncpus; i++) cpu_free(machine.cpus[i]);
	machine.ncpus = 0;
	memset(slots, 0, sizeof slots);
	memset(&gic, 0, sizeof gic);
	memset(&input, 0, sizeof input);
	if (disk >= 0) close(disk);
	disk = -1;
	unlock();
}
