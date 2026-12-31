/*
 * ios/emu/dev/virtio_mmio.c -- the places for virtio devices, and what those have in common
 *
 * The other half is uts/virt/virtio_mmio.h.
 */
#include <string.h>

#include "dev.h"

struct virtio slots[PLAT_VIRTIO_MMIO_MAX];

uint32_t virtio_read(uint64_t at, unsigned size)
{
	const struct virtio *d = &slots[at / PLAT_VIRTIO_MMIO_STRIDE];
	at %= PLAT_VIRTIO_MMIO_STRIDE;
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

void virtio_write(uint64_t at, uint32_t v)
{
	struct virtio *d = &slots[at / PLAT_VIRTIO_MMIO_STRIDE];
	at %= PLAT_VIRTIO_MMIO_STRIDE;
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
uint8_t *dma(uint64_t pa, uint64_t len)
{
	return pa >= RAM_BASE && len <= machine.ram_size
	    && pa - RAM_BASE <= machine.ram_size - len ? ram_at(pa) : NULL;
}

/* The next request of a queue: its first descriptor, or -1. */
int next_request(struct queue *q)
{
	uint16_t *avail = (uint16_t *)dma(q->avail, 4 + 2 * (uint64_t)q->num);
	if (!avail || !q->num) return -1;
	if (__atomic_load_n(&avail[1], __ATOMIC_ACQUIRE) == q->seen) return -1;
	return avail[2 + q->seen++ % q->num];
}

bool get_desc(struct queue *q, unsigned i, struct desc *d)
{
	const uint8_t *p = i < q->num ? dma(q->desc + 16 * (uint64_t)i, 16) : NULL;
	if (p) memcpy(d, p, 16);
	return p != NULL;
}

void request_done(struct virtio *d, struct queue *q, unsigned first, uint32_t len)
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

void virtio_start(void)
{
	for (unsigned i = 0; i < PLAT_VIRTIO_MMIO_MAX; i++) slots[i].intid = 48 + i;
}

void virtio_off(void) { memset(slots, 0, sizeof slots); }
