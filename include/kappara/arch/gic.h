/*
 * include/kappara/arch/gic.h -- GIC v3 interrupt controller, driver API
 *
 * Anyone touching IRQs -- the timer, the IPI backend, virtio probe -- goes through
 * here so the GIC programming details don't leak.
 */

#ifndef KAPPARA_ARCH_GIC_H
#define KAPPARA_ARCH_GIC_H

#include <stdint.h>

/* One-time distributor setup.  Call from kmain on the boot CPU before
 * any interrupt source is configured. */
void     gic_dist_init(void);

/* Per-CPU interface setup.  Call from each core's bring-up path
 * before it unmasks DAIF. */
void     gic_cpu_init(void);

/* Mark an interrupt ID as enabled in the distributor.  Idempotent. */
void     gic_enable_irq(unsigned intid);

/* How the controller has this interrupt: 1 in `edge` when it is one, and the core
 * that gets it, -1 when each core has its own.  Returns -1 when it was not read. */
int      gic_look(unsigned irq, int *edge, int *core);

/* Acknowledge the active IRQ and return its INTID.  Pair with
 * gic_eoi() once the handler is done. */
uint32_t gic_iar(void);
void     gic_eoi(uint32_t iar);

/* Trigger an SGI (software-generated interrupt) on `target_cpu`. */
void     gic_send_sgi(unsigned target_cpu, unsigned sgi);

#endif
