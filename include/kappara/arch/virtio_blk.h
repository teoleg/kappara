/*
 * include/kappara/arch/virtio_blk.h -- virtio disk (virt only)
 *
 * /home of the iPhone bundle is on it (docs/PHONE.md), so files survive a
 * restart.  See uts/virt/virtio_blk.c.
 */
#ifndef KAPPARA_ARCH_VIRTIO_BLK_H
#define KAPPARA_ARCH_VIRTIO_BLK_H

struct block_device;

/* Look for a virtio disk and set it up.  Does nothing without one. */
void                 virtio_blk_init(void);

/* The disk, or NULL. */
struct block_device *virtio_blk_get(void);

/* 1 when the start of the disk has only zeros, so nobody has used it yet. */
int                  virtio_blk_is_blank(void);

#endif /* KAPPARA_ARCH_VIRTIO_BLK_H */
