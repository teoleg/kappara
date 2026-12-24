#ifndef KAPPARA_ARCH_PSCI_H
#define KAPPARA_ARCH_PSCI_H

/*
 * PSCI -- the firmware call for machine power (Arm DEN 0022).
 *
 * Switches the machine off.  Returns only if the firmware refuses or
 * there is none to ask.
 */
void psci_system_off(void);

#endif
