/*
 * include/kappara/arch/virtio_model.h -- a machine that computes the model (virt only)
 *
 * See uts/virt/virtio_model.c and ADR-0007.
 */
#ifndef KAPPARA_ARCH_VIRTIO_MODEL_H
#define KAPPARA_ARCH_VIRTIO_MODEL_H

#include "kappara/io/streams.h"

void virtio_model_init(void);		/* look for it */
int  virtio_model_present(void);
void virtio_model_irq(void);

/* Pass on a struct model_req.  Its answer comes up from q later, or nowhere if q is NULL.
 * -1: too many wait, and req is still the caller's. */
int  virtio_model_ask(queue_t *q, mblk_t *req);

/* q goes away: drop the answers that are still to come. */
void virtio_model_forget(queue_t *q);

#endif
