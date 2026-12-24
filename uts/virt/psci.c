/*
 * uts/virt/psci.c -- power off through PSCI
 *
 * The call goes to whoever sits above the kernel.  Entered at EL1, that
 * is the hypervisor: HVC (EC2, and QEMU by default).  Entered at EL2, as
 * UTM does with virtualization=on, EL2 is ours and empty, so the firmware
 * is one level further up: SMC.  Entered at EL3, nobody is above us and
 * either instruction would be an undefined-instruction trap.
 */

#include "kappara/arch/psci.h"

#define PSCI_SYSTEM_OFF	0x84000008UL

extern unsigned long boot_el;	/* boot.S; 0 when UEFI started us (EL1) */

void psci_system_off(void)
{
	register unsigned long x0 __asm__("x0") = PSCI_SYSTEM_OFF;

	if (boot_el == 3)
		return;
	/* SMCCC: x0-x17 are the callee's to change. */
	if (boot_el == 2)
		__asm__ volatile ("smc #0" : "+r"(x0) : :
			"x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9",
			"x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17",
			"memory");
	else
		__asm__ volatile ("hvc #0" : "+r"(x0) : :
			"x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9",
			"x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17",
			"memory");
}
