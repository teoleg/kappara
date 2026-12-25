/*
 * include/kappara/arch/ipi.h -- inter-processor interrupts (GIC SGI 0)
 *
 * What this is
 * ------------
 * A kick from one core to another: it wakes the target from WFI so that
 * it looks at its dispatch queue again.  On the GIC that is a
 * software-generated interrupt (SGI), sent by uts/virt/ipi.c.
 *
 * It carries no reason: it means "look at the queue again".  See
 * "Several CPUs" in uts/os/proc/sched.c.
 */
#ifndef KAPPARA_IPI_H
#define KAPPARA_IPI_H

void ipi_send(unsigned target_cpu);

/* Called from irq_dispatch, after the EOI, because it may switch threads. */
void ipi_handle(void);

#endif
