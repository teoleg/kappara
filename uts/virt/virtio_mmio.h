/*
 * uts/virt/virtio_mmio.h -- registers and rings of virtio devices on the
 * virtio-mmio bus (virtio 1.1), for virtio_net.c and virtio_blk.c
 */
#ifndef KAPPARA_VIRTIO_MMIO_H
#define KAPPARA_VIRTIO_MMIO_H

#include <stdint.h>

/* ---- MMIO register offsets -------------------------------------- */

#define VMMIO_MAGIC		0x000
#define VMMIO_VERSION		0x004
#define VMMIO_DEVICE_ID		0x008
#define VMMIO_VENDOR_ID		0x00C
#define VMMIO_DEV_FEAT		0x010
#define VMMIO_DEV_FEAT_SEL	0x014
#define VMMIO_DRV_FEAT		0x020
#define VMMIO_DRV_FEAT_SEL	0x024
#define VMMIO_QSEL		0x030
#define VMMIO_QNUM_MAX		0x034
#define VMMIO_QNUM		0x038
#define VMMIO_QREADY		0x044
#define VMMIO_QNOTIFY		0x050
#define VMMIO_INT_STATUS	0x060
#define VMMIO_INT_ACK		0x064
#define VMMIO_STATUS		0x070
#define VMMIO_QDESC_LO		0x080
#define VMMIO_QDESC_HI		0x084
#define VMMIO_QDRV_LO		0x090
#define VMMIO_QDRV_HI		0x094
#define VMMIO_QDEV_LO		0x0A0
#define VMMIO_QDEV_HI		0x0A4
#define VMMIO_CONFIG		0x100

#define VIRTIO_MAGIC		0x74726976
#define VIRTIO_DEV_NET		1
#define VIRTIO_DEV_BLK		2

#define VS_ACKNOWLEDGE		1
#define VS_DRIVER		2
#define VS_DRIVER_OK		4
#define VS_FEATURES_OK		8
#define VS_FAILED		0x80

#define VQ_NUM	64

struct vring_desc {
	uint64_t addr;
	uint32_t len;
	uint16_t flags;
	uint16_t next;
};
#define VDESC_NEXT	(1u << 0)
#define VDESC_WRITE	(1u << 1)

struct vring_avail {
	uint16_t flags;
	uint16_t idx;
	uint16_t ring[VQ_NUM];
	uint16_t used_event;
} __attribute__((packed));

struct vring_used_elem {
	uint32_t id;
	uint32_t len;
};
struct vring_used {
	uint16_t flags;
	uint16_t idx;
	struct vring_used_elem ring[VQ_NUM];
	uint16_t avail_event;
} __attribute__((packed));

#endif /* KAPPARA_VIRTIO_MMIO_H */
