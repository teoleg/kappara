/*
 * uts/virt/virtio_net.c -- virtio-mmio + virtio-net driver (QEMU virt)
 *
 * Phase 2 of the road to telnet-from-anywhere: bring up eth0 on the
 * QEMU virt machine so IP has an interface other than lo0.
 *
 * It finds the card on the virtio-mmio bus, sets up the receive and
 * transmit rings, and links eth0 under IP (wire_eth0_into_ip), so that
 * packets are routed to it.
 *
 * Layout (virtio v1.1 + virtio-mmio v2):
 *
 *   Device-config MMIO at 0x0A000000 + 0x200 * slot.
 *
 *   Selected registers we touch:
 *     0x000 Magic ("virt" LE = 0x74726976)
 *     0x004 Version (2 = modern)
 *     0x008 DeviceID (1 = net)
 *     0x010/0x014 DeviceFeatures + Sel
 *     0x020/0x024 DriverFeatures + Sel
 *     0x030 QueueSel
 *     0x034 QueueNumMax
 *     0x038 QueueNum
 *     0x044 QueueReady
 *     0x050 QueueNotify
 *     0x060/0x064 InterruptStatus + ACK
 *     0x070 Status
 *     0x080..0x0A8 Queue ring physical addresses
 *     0x100+ device config (net: MAC, link status)
 *
 * IRQ wiring: virt assigns virtio-mmio slot N to GIC SPI (16 + N);
 * the GIC INTID is (32 + 16 + N) = 48 for slot 0.  intr_add enables
 * it and names the handler, which irq_dispatch calls.
 */

#include <stdint.h>

#include "kappara/arch/intr.h"
#include "kappara/core/kmem.h"
#include "kappara/core/pmm.h"
#include "kappara/core/printk.h"
#include "kappara/core/string.h"
#include "kappara/io/streams.h"
#include "kappara/io/stream_head.h"
#include "kappara/net/arp.h"
#include "kappara/net/dl.h"
#include "kappara/net/ip.h"
#include "kappara/net/netif.h"
#include "kappara/proc/sched.h"
#include "platform.h"
#include "virtio_mmio.h"

#define VNET_F_MAC		(1u << 5)
#define VNET_F_STATUS		(1u << 16)

struct virtio_net_hdr {
	uint8_t  flags;
	uint8_t  gso_type;
	uint16_t hdr_len;
	uint16_t gso_size;
	uint16_t csum_start;
	uint16_t csum_offset;
} __attribute__((packed));

#define VNET_HDR_LEN	sizeof(struct virtio_net_hdr)

/* ---- Ethernet + ARP --------------------------------------------- */

struct ether_hdr {
	uint8_t  dst[6];
	uint8_t  src[6];
	uint16_t ethertype;	/* network byte order */
} __attribute__((packed));

#define ETH_HDR_LEN	14
#define ETHERTYPE_IPV4	0x0800
#define ETHERTYPE_ARP	0x0806

/* ARP moved to the shared cache (uts/os/net/arp.c, /proc/arp).
 * eth0_arpif carries our identity + raw TX into it. */
static struct arpif eth0_arpif;
static struct netif eth0_nif;
static struct dlif *eth0_dl;

/* ---- Virtqueue rings ------------------------------------------- */

struct vqueue {
	struct vring_desc  *desc;
	struct vring_avail *avail;
	struct vring_used  *used;
	uint16_t            num;
	uint16_t            free_head;
	uint16_t            last_used;
	uint16_t            qsel;
};

#define RXQ	0
#define TXQ	1

static struct {
	uintptr_t     mmio_base;
	unsigned      slot;
	unsigned      intid;
	uint8_t       mac[6];
	struct vqueue rx;
	struct vqueue tx;
	struct netif  nif;
	void         *rx_bufs[VQ_NUM];
	void         *tx_hdrs[VQ_NUM];
	void         *tx_bufs[VQ_NUM];	/* one for each header slot */
	int           ready;
} g_eth0;

static inline uint32_t mr32(unsigned off)
{
	return *(volatile uint32_t *)(g_eth0.mmio_base + off);
}
static inline void mw32(unsigned off, uint32_t val)
{
	*(volatile uint32_t *)(g_eth0.mmio_base + off) = val;
}

static int vq_init(struct vqueue *q, unsigned sel)
{
	q->qsel       = (uint16_t)sel;
	q->last_used  = 0;
	q->free_head  = 0;

	mw32(VMMIO_QSEL, sel);
	uint32_t qmax = mr32(VMMIO_QNUM_MAX);
	if (qmax == 0) {
		kprintf("virtio-net: queue %u not supported\n", sel);
		return -1;
	}
	q->num = (qmax < VQ_NUM) ? (uint16_t)qmax : VQ_NUM;
	mw32(VMMIO_QNUM, q->num);

	void *desc_pg  = pmm_alloc();
	void *avail_pg = pmm_alloc();
	void *used_pg  = pmm_alloc();
	if (!desc_pg || !avail_pg || !used_pg) {
		kprintf("virtio-net: pmm_alloc failed for queue %u\n", sel);
		return -1;
	}
	kmemset(desc_pg,  0, PAGE_SIZE);
	kmemset(avail_pg, 0, PAGE_SIZE);
	kmemset(used_pg,  0, PAGE_SIZE);

	q->desc  = desc_pg;
	q->avail = avail_pg;
	q->used  = used_pg;

	uint64_t da = (uint64_t)(uintptr_t)desc_pg;
	uint64_t aa = (uint64_t)(uintptr_t)avail_pg;
	uint64_t ua = (uint64_t)(uintptr_t)used_pg;
	mw32(VMMIO_QDESC_LO, (uint32_t)da);
	mw32(VMMIO_QDESC_HI, (uint32_t)(da >> 32));
	mw32(VMMIO_QDRV_LO,  (uint32_t)aa);
	mw32(VMMIO_QDRV_HI,  (uint32_t)(aa >> 32));
	mw32(VMMIO_QDEV_LO,  (uint32_t)ua);
	mw32(VMMIO_QDEV_HI,  (uint32_t)(ua >> 32));
	mw32(VMMIO_QREADY, 1);
	return 0;
}

/* Hand an RX slot back to the device. */
static void rx_post(unsigned slot)
{
	struct vring_desc *d = &g_eth0.rx.desc[slot];
	d->addr  = (uint64_t)(uintptr_t)g_eth0.rx_bufs[slot];
	d->len   = PAGE_SIZE;
	d->flags = VDESC_WRITE;
	d->next  = 0;

	uint16_t idx = g_eth0.rx.avail->idx;
	g_eth0.rx.avail->ring[idx % g_eth0.rx.num] = (uint16_t)slot;
	__asm__ volatile ("dmb sy" ::: "memory");
	g_eth0.rx.avail->idx = idx + 1;
	__asm__ volatile ("dmb sy" ::: "memory");
}

static int rx_prepare(void)
{
	for (unsigned i = 0; i < g_eth0.rx.num; i++) {
		g_eth0.rx_bufs[i] = pmm_alloc();
		if (!g_eth0.rx_bufs[i]) return -1;
		rx_post(i);
	}
	mw32(VMMIO_QNOTIFY, RXQ);
	return 0;
}

static int tx_prepare(void)
{
	for (unsigned i = 0; i < g_eth0.tx.num; i++) {
		g_eth0.tx_hdrs[i] = kmalloc(VNET_HDR_LEN);
		if (!g_eth0.tx_hdrs[i]) return -1;
		kmemset(g_eth0.tx_hdrs[i], 0, VNET_HDR_LEN);
	}
	for (unsigned i = 0; i < g_eth0.tx.num; i += 2)
		if (!(g_eth0.tx_bufs[i] = pmm_alloc())) return -1;
	return 0;
}

/* How far the card has got in a ring.  The barriers: after a write to a
 * register before it, and before the entries that it covers. */
static uint16_t used_idx(const struct vqueue *q)
{
	__asm__ volatile ("dsb sy" ::: "memory");
	uint16_t idx = *(const volatile uint16_t *)&q->used->idx;
	__asm__ volatile ("dmb sy" ::: "memory");
	return idx;
}

/* TX: build a 2-desc chain (header + payload), kick.  Caller passes
 * a flat buffer + length already containing the full Ethernet frame
 * (Ethernet header + payload).
 *
 * A thread sends, and so does the interrupt handler when it answers a packet,
 * hence IRQs are masked.  The slots are used in turn, and the card sends them in
 * that order.  If it has not got round to the next one yet, wait a little; then
 * the packet is lost, as on any network. */
#define TX_WAIT_US	10000

int virtio_net_tx_bytes(const void *buf, unsigned len)
{
	if (!g_eth0.ready || len == 0 || len > PAGE_SIZE) return -1;

	unsigned long irq;
	__asm__ volatile ("mrs %0, daif\n msr daifset, #2" : "=r"(irq) :: "memory");

	uint64_t hz, start, now;
	__asm__ volatile ("mrs %0, cntfrq_el0\n mrs %1, cntpct_el0" : "=r"(hz), "=r"(start));
	while ((uint16_t)(g_eth0.tx.avail->idx - used_idx(&g_eth0.tx)) >= g_eth0.tx.num / 2) {
		__asm__ volatile ("isb\n mrs %0, cntpct_el0" : "=r"(now));
		if (now - start > hz / 1000000 * TX_WAIT_US) {
			__asm__ volatile ("msr daif, %0" :: "r"(irq) : "memory");
			return -1;
		}
	}

	uint16_t hslot = g_eth0.tx.free_head;
	uint16_t pslot = (uint16_t)((hslot + 1) % g_eth0.tx.num);
	g_eth0.tx.free_head = (uint16_t)((hslot + 2) % g_eth0.tx.num);
	void *payload = g_eth0.tx_bufs[hslot];
	kmemcpy(payload, buf, len);

	struct vring_desc *h = &g_eth0.tx.desc[hslot];
	h->addr  = (uint64_t)(uintptr_t)g_eth0.tx_hdrs[hslot];
	h->len   = VNET_HDR_LEN;
	h->flags = VDESC_NEXT;
	h->next  = pslot;

	struct vring_desc *d = &g_eth0.tx.desc[pslot];
	d->addr  = (uint64_t)(uintptr_t)payload;
	d->len   = len;
	d->flags = 0;
	d->next  = 0;

	uint16_t idx = g_eth0.tx.avail->idx;
	g_eth0.tx.avail->ring[idx % g_eth0.tx.num] = hslot;
	__asm__ volatile ("dmb sy" ::: "memory");
	g_eth0.tx.avail->idx = idx + 1;
	__asm__ volatile ("dmb sy" ::: "memory");
	mw32(VMMIO_QNOTIFY, TXQ);
	eth0_nif.opackets++;
	eth0_nif.obytes += len;
	__asm__ volatile ("msr daif, %0" :: "r"(irq) : "memory");
	return 0;
}

/* Trampoline so the shared ARP module can transmit raw frames. */
static int eth0_arp_tx(void *cookie, const void *frame, unsigned len)
{
	(void)cookie;
	return virtio_net_tx_bytes(frame, len);
}

/* Forward declaration: queue_t to attach to RX delivery path. */
static struct stdata *eth0_sd;

static void rx_dispatch(const uint8_t *frame, unsigned len)
{
	if (len < ETH_HDR_LEN) return;
	eth0_nif.ipackets++;
	eth0_nif.rbytes += len;
	const struct ether_hdr *eh = (const struct ether_hdr *)frame;
	uint16_t et = (uint16_t)(((eh->ethertype & 0xff) << 8)
	                         | ((eh->ethertype >> 8) & 0xff));

	/* Raw datalink tap: dhcpagent and friends see every frame. */
	dl_input(eth0_dl, frame, len);

	if (et == ETHERTYPE_ARP) {
		arp_input(&eth0_arpif, frame, len);
		return;
	}

	if (et == ETHERTYPE_IPV4 && eth0_sd && eth0_sd->sd_rq) {
		/* Strip Ethernet header, send the IP datagram up to the
		 * IP mux via the netif stream's read side. */
		unsigned plen = len - ETH_HDR_LEN;
		mblk_t *mp = allocb(plen, 0);
		if (mp) {
			kmemcpy(mp->b_wptr, frame + ETH_HDR_LEN, plen);
			mp->b_wptr += plen;
			mp->b_datap->db_type = M_DATA;
			/* Put up the stream's read-side chain so ip_rput
			 * sees it. */
			queue_t *rq = eth0_sd->sd_drv_rq;
			if (rq && rq->q_next)
				putnext(rq, mp);
			else
				freemsg(mp);
		}
	}
}

/* IRQ entry: drain used rings.  Acknowledge first and look then: a packet that
 * comes after the look raises the interrupt again. */
static void virtio_net_irq(void)
{
	if (!g_eth0.ready) return;

	uint32_t status = mr32(VMMIO_INT_STATUS);
	mw32(VMMIO_INT_ACK, status);

	while (g_eth0.rx.last_used != used_idx(&g_eth0.rx)) {
		struct vring_used_elem e;
		kmemcpy(&e,
		    &g_eth0.rx.used->ring[g_eth0.rx.last_used % g_eth0.rx.num],
		    sizeof(e));
		unsigned slot = (unsigned)e.id;
		unsigned len  = (unsigned)e.len;
		g_eth0.rx.last_used++;
		if (len > VNET_HDR_LEN && len <= PAGE_SIZE) {
			rx_dispatch((uint8_t *)g_eth0.rx_bufs[slot]
			            + VNET_HDR_LEN,
			            len - VNET_HDR_LEN);
		}
		rx_post(slot);
	}
	mw32(VMMIO_QNOTIFY, RXQ);
}

/* ---- eth0 streamtab + ip_attach_stream -------------------------- */
/*
 * Write side: IP wput sends an mblk containing a raw IP datagram.
 * We prepend an Ethernet header (dst = the next hop's MAC from ARP, src = our
 * MAC, ethertype = IPv4) and TX through virtio.
 */
static int eth0_wq_putp(queue_t *q, mblk_t *mp)
{
	(void)q;
	if (!mp) return 0;
	if (mp->b_datap->db_type != M_DATA) { freemsg(mp); return 0; }

	unsigned plen = (unsigned)msgdsize(mp);
	if (plen == 0 || plen > PAGE_SIZE - ETH_HDR_LEN) {
		freemsg(mp);
		return -1;
	}

	/* Build the frame first (dst MAC blank), then resolve: on an
	 * ARP miss the frame parks in the shared hold queue and goes
	 * out when the reply lands, so first packets are never lost. */
	uint8_t buf[ETH_HDR_LEN + 1500];
	struct ether_hdr *eh = (struct ether_hdr *)buf;
	kmemset(eh->dst, 0, 6);
	kmemcpy(eh->src, g_eth0.mac, 6);
	eh->ethertype = (uint16_t)((ETHERTYPE_IPV4 & 0xff) << 8
	                         | ((ETHERTYPE_IPV4 >> 8) & 0xff));

	unsigned char *p = buf + ETH_HDR_LEN;
	for (mblk_t *m = mp; m; m = m->b_cont) {
		unsigned n = (unsigned)(m->b_wptr - m->b_rptr);
		if (n == 0) continue;
		kmemcpy(p, m->b_rptr, n);
		p += n;
	}
	freemsg(mp);

	/* Next hop: on-subnet destinations get ARPed directly, anything
	 * else goes via the gateway (netif fields -- runtime plumbing
	 * changes them there).  IP dst lives at header bytes 16..19. */
	const uint8_t *iph = buf + ETH_HDR_LEN;
	uint32_t dst = ((uint32_t)iph[16] << 24) | ((uint32_t)iph[17] << 16)
	             | ((uint32_t)iph[18] <<  8) |  (uint32_t)iph[19];
	if (dst == 0xffffffffu) {
		kmemset(eh->dst, 0xff, 6);
	} else {
		uint32_t nh = ((dst & eth0_nif.netmask) ==
		               (eth0_nif.ip & eth0_nif.netmask)) ? dst
		                                    : eth0_nif.gateway;
		if (!arp_resolve_hold(&eth0_arpif, nh, buf,
		                      ETH_HDR_LEN + plen))
			return 0;	/* parked; arp transmits it */
	}

	virtio_net_tx_bytes(buf, ETH_HDR_LEN + plen);
	return 0;
}

static int eth0_rq_putp(queue_t *q, mblk_t *mp)
{
	return putnext(q, mp);
}

static int eth0_qopen(queue_t *rq)
{
	(void)rq;
	return 0;
}

static struct module_info eth0_minfo = {
	.mi_idnum  = 2000,
	.mi_idname = "eth0",
	.mi_minpsz = 0,
	.mi_maxpsz = 1500,
	.mi_hiwat  = 16384,
	.mi_lowat  = 8192,
};

static struct qinit eth0_rinit = {
	.qi_putp  = eth0_rq_putp,
	.qi_qopen = eth0_qopen,
	.qi_minfo = &eth0_minfo,
};
static struct qinit eth0_winit = {
	.qi_putp  = eth0_wq_putp,
	.qi_minfo = &eth0_minfo,
};
struct streamtab eth0_streamtab = {
	.st_rdinit = &eth0_rinit,
	.st_wrinit = &eth0_winit,
};

static void wire_eth0_into_ip(void)
{
	struct stdata *sd =
	    stream_build_kernel(&eth0_streamtab, "eth0_drv", 0);
	if (!sd) {
		kprintf("eth0: stream_build_kernel failed\n");
		return;
	}
	eth0_sd = sd;

	/* Registered UNPLUMBED (ip = 0): dhcpagent runs the lease
	 * exchange over /dev/eth0 from userland and plumbs the result
	 * via SIOCSIF* -- the Solaris shape (docs/DLPI.md). */
	eth0_nif.name     = "eth0";
	eth0_nif.ip       = 0;
	eth0_nif.netmask  = 0;
	eth0_nif.gateway  = 0;
	eth0_nif.mac      = g_eth0.mac;
	eth0_nif.mtu      = 1500;
	eth0_nif.streamtab = NULL;	/* using pre-built sd via attach */
	eth0_nif.tx       = NULL;
	netif_register(&eth0_nif);

	long muxid = ip_attach_stream(sd, &eth0_nif);
	if (muxid <= 0) {
		kprintf("eth0: ip_attach_stream failed rc=%ld\n", muxid);
		return;
	}
	kprintf("eth0: linked under IP muxid=%ld\n", muxid);
}

static int try_init_net(unsigned slot)
{
	uintptr_t base = PLAT_VIRTIO_MMIO_BASE
	               + (uintptr_t)slot * PLAT_VIRTIO_MMIO_STRIDE;
	uint32_t magic = *(volatile uint32_t *)(base + VMMIO_MAGIC);
	if (magic != VIRTIO_MAGIC) return -1;
	uint32_t ver = *(volatile uint32_t *)(base + VMMIO_VERSION);
	if (ver != 2) return -1;
	uint32_t did = *(volatile uint32_t *)(base + VMMIO_DEVICE_ID);
	if (did != VIRTIO_DEV_NET) return -1;

	g_eth0.mmio_base = base;
	g_eth0.slot      = slot;
	g_eth0.intid     = 32 + 16 + slot;

	mw32(VMMIO_STATUS, 0);
	mw32(VMMIO_STATUS, VS_ACKNOWLEDGE);
	mw32(VMMIO_STATUS, VS_ACKNOWLEDGE | VS_DRIVER);

	mw32(VMMIO_DEV_FEAT_SEL, 0);
	uint32_t feat_lo = mr32(VMMIO_DEV_FEAT);
	mw32(VMMIO_DRV_FEAT_SEL, 0);
	mw32(VMMIO_DRV_FEAT, feat_lo & (VNET_F_MAC | VNET_F_STATUS));
	mw32(VMMIO_DRV_FEAT_SEL, 1);
	mw32(VMMIO_DRV_FEAT, 0);
	mw32(VMMIO_STATUS, VS_ACKNOWLEDGE | VS_DRIVER | VS_FEATURES_OK);
	if (!(mr32(VMMIO_STATUS) & VS_FEATURES_OK)) {
		kprintf("virtio-net: FEATURES_OK rejected\n");
		mw32(VMMIO_STATUS, VS_FAILED);
		return -1;
	}

	for (int i = 0; i < 6; i++)
		g_eth0.mac[i] = *(volatile uint8_t *)(base + VMMIO_CONFIG + i);

	if (vq_init(&g_eth0.rx, RXQ) < 0) return -1;
	if (vq_init(&g_eth0.tx, TXQ) < 0) return -1;
	if (rx_prepare() < 0) return -1;
	if (tx_prepare() < 0) return -1;

	mw32(VMMIO_STATUS, VS_ACKNOWLEDGE | VS_DRIVER | VS_FEATURES_OK
	                 | VS_DRIVER_OK);

	intr_add(g_eth0.intid, INTR_NETWORK, virtio_net_irq);

	kprintf("virtio-net: eth0 slot %u intid %u "
		"mac %02x:%02x:%02x:%02x:%02x:%02x\n",
		slot, g_eth0.intid,
		g_eth0.mac[0], g_eth0.mac[1], g_eth0.mac[2],
		g_eth0.mac[3], g_eth0.mac[4], g_eth0.mac[5]);

	/* Shared ARP cache identity: valid before RX starts so
	 * arp_input can learn from the first broadcast we see. */
	eth0_nif.name     = "eth0";	/* re-set at netif_register; ARP
					 * entries need it before that */
	eth0_arpif.nif    = &eth0_nif;
	eth0_arpif.mac    = g_eth0.mac;
	eth0_arpif.tx     = eth0_arp_tx;
	eth0_arpif.cookie = 0;
	arp_ifattach(&eth0_arpif);

	g_eth0.ready = 1;

	/* Raw datalink device for userland (dhcpagent). */
	eth0_dl = dl_register("eth0", g_eth0.mac, 1500,
	                      eth0_arp_tx, 0);

	wire_eth0_into_ip();
	return 0;
}

void virtio_net_init(void)
{
	/* QEMU virt places devices starting from the HIGHEST slot, so we
	 * scan top-down to find the net device with the least latency. */
	for (int slot = (int)PLAT_VIRTIO_MMIO_MAX - 1; slot >= 0; slot--) {
		if (try_init_net((unsigned)slot) == 0)
			return;
	}
	kprintf("virtio-net: no device found in MMIO slots 0..%u\n",
		(unsigned)PLAT_VIRTIO_MMIO_MAX);
}
