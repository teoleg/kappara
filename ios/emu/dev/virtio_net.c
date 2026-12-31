/*
 * ios/emu/dev/virtio_net.c -- the network card
 *
 * The other half is uts/virt/virtio_net.c.  At the other end of the cable is the router in ../net.c.
 */
#include <string.h>

#include "../net.h"
#include "dev.h"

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
		request_done(d, q, (unsigned)first, 0);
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
		request_done(d, &d->q[0], (unsigned)first, (uint32_t)n + NET_HEADER);
		ok = true;
	}
	unlock();
	return ok;
}

void net_card(void)
{
	static const uint8_t mac[6] = { 0x52, 0x54, 0, 0x12, 0x34, 0x56 };
	struct virtio *d = &slots[NET_SLOT];
	d->id       = 1;
	d->features = 1UL << 32 | 1UL << 5;	/* VERSION_1, MAC */
	d->notify   = net_notify;
	memcpy(d->config, mac, 6);
}
