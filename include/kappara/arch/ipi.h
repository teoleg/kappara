/*
 * include/kappara/arch/ipi.h -- inter-processor interrupts (GIC SGI 0)
 *
 * What this is
 * ------------
 * A kick from one core to another: it wakes the target from WFI so that
 * it looks at its dispatch queue again.  On the GIC that is a
 * software-generated interrupt (SGI), sent by uts/virt/ipi.c.
 *
 * It carries no reason.  The IPI IS the reason: "look at your runqueue,
 * somebody might have parked work on it, or you should re-check whether
 * you can steal."  The scheduler already does the right thing on return
 * from idle.
 */
#ifndef KAPPARA_IPI_H
#define KAPPARA_IPI_H

/* Enable mailbox-0 IRQ on the calling CPU.  Each secondary calls this
 * from secondary_main before unmasking IRQs; core 0 calls it from
 * kmain. */
void ipi_init_this_cpu(void);

/* Send a wake-up IPI to `target_cpu`.  No-op if `target_cpu` is
 * out of range or equals the calling CPU. */
void ipi_send(unsigned target_cpu);

/* Send wake-up IPIs to every CPU currently advertised as idle
 * (sched.c maintains a bitmask).  Pure best-effort: a CPU that
 * woke up between the read and the write just gets a redundant
 * IRQ, which is harmless. */
void ipi_wake_idle(void);

/* Called from irq_dispatch when the local IRQ_SOURCE shows mailbox 0
 * pending.  Reads + clears the mailbox; the act of returning from
 * the IRQ kicks the dispatcher into another scheduling round. */
void ipi_handle(void);

#endif
