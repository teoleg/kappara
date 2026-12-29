/*
 * include/kappara/arch/timer.h -- the 100 Hz timer and IRQ dispatch
 *
 * timer_init(hz) arms the ARMv8 generic timer at hz ticks/sec.  Its
 * interrupt arrives through the GIC, once per core.
 *
 * irq_dispatch() is called from trap_dispatch (uts/aarch64/trap.c) for
 * every IRQ vector entry.  It asks the GIC which interrupt it is and
 * calls the handler: the timer, a kick from another core, or a device.
 */
#ifndef KAPPARA_TIMER_H
#define KAPPARA_TIMER_H

void timer_init(unsigned hz);
void timer_init_this_cpu(void);
void timer_tick_enable(int on);		/* on this CPU */
void irq_dispatch(void);

#endif
