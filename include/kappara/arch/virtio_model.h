/*
 * include/kappara/arch/virtio_model.h -- a machine that computes the model (virt only)
 *
 * See uts/virt/virtio_model.c, ADR-0007 and ADR-0019.  The driver is the bottom piece of
 * /dev/model; programs reach it through the stream and nothing else does.
 */
#ifndef KAPPARA_ARCH_VIRTIO_MODEL_H
#define KAPPARA_ARCH_VIRTIO_MODEL_H

void virtio_model_init(void);		/* look for it, and make /dev/model */
void virtio_model_irq(void);

#endif
