#ifndef KAPPARA_ARCH_PSCI_H
#define KAPPARA_ARCH_PSCI_H

/*
 * PSCI -- the firmware calls for power (Arm DEN 0022).
 *
 * Switches the machine off.  Returns only if the firmware refuses or
 * there is none to ask.
 */
void psci_system_off(void);

/*
 * Switches CPU `cpu` on.  It starts at `entry` with the MMU off and `arg` in
 * x0.  Returns 0, or a negative number.
 */
int  psci_cpu_exists(unsigned cpu);
long psci_cpu_on(unsigned cpu, unsigned long entry, unsigned long arg);

/* What the command halt does (uts/os/proc/syscall.c). */
void machine_off(void) __attribute__((noreturn));

#endif
