/*
 * uts/virt/psci.c -- power off, and switch CPUs on, through PSCI
 *
 * The call goes to whoever sits above the kernel.  Entered at EL1, that
 * is the hypervisor: HVC (EC2, and QEMU by default).  Entered at EL2, as
 * UTM does with virtualization=on, EL2 is ours and empty, so the firmware
 * is one level further up: SMC.  Entered at EL3, nobody is above us and
 * either instruction would be an undefined-instruction trap.
 */

#include "kappara/arch/psci.h"

#define PSCI_SYSTEM_OFF	0x84000008UL
#define PSCI_CPU_ON	0xC4000003UL
#define PSCI_AFFINITY_INFO 0xC4000004UL

extern unsigned long boot_el;	/* boot.S; 0 when UEFI started us (EL1) */

static long psci_call(unsigned long function, unsigned long a, unsigned long b,
		      unsigned long c)
{
	register unsigned long x0 __asm__("x0") = function;
	register unsigned long x1 __asm__("x1") = a;
	register unsigned long x2 __asm__("x2") = b;
	register unsigned long x3 __asm__("x3") = c;

	if (boot_el == 3)
		return -1;
	/* SMCCC: x0-x17 are the callee's to change. */
	if (boot_el == 2)
		__asm__ volatile ("smc #0"
			: "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) : :
			"x4", "x5", "x6", "x7", "x8", "x9",
			"x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17",
			"memory");
	else
		__asm__ volatile ("hvc #0"
			: "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) : :
			"x4", "x5", "x6", "x7", "x8", "x9",
			"x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17",
			"memory");
	return (long)x0;
}

void psci_system_off(void)
{
	psci_call(PSCI_SYSTEM_OFF, 0, 0, 0);
}

int psci_cpu_exists(unsigned cpu)
{
	return psci_call(PSCI_AFFINITY_INFO, cpu, 0, 0) >= 0;
}

long psci_cpu_on(unsigned cpu, unsigned long entry, unsigned long arg)
{
	return psci_call(PSCI_CPU_ON, cpu, entry, arg);
}
