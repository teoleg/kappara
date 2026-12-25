/*
 * uts/virt/ipi.c -- interrupts from one CPU to another (GIC SGI 0)
 *
 * timer_init_this_cpu() enables the SGI on each CPU.
 */

#include "kappara/arch/gic.h"
#include "kappara/arch/ipi.h"
#include "kappara/proc/sched.h"
#include "platform.h"

void ipi_send(unsigned target_cpu)
{
	gic_send_sgi(target_cpu, PLAT_IPI_SGI);
}

void ipi_handle(void)
{
	sched_ipi();
}
