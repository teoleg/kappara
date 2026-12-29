/*
 * include/kappara/arch/virtio_console.h -- the machine around us reads /proc (virt only)
 *
 * See uts/virt/virtio_console.c.
 */
#ifndef KAPPARA_ARCH_VIRTIO_CONSOLE_H
#define KAPPARA_ARCH_VIRTIO_CONSOLE_H

void virtio_console_init(void);		/* look for it */
void virtio_console_irq(void);

#endif
