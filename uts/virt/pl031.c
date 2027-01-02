/*
 * uts/virt/pl031.c -- the clock chip, ARM's PL031
 *
 * It counts the seconds since 1970, also while the machine is off.  kappara asks it once, at the
 * start, and from then on the kernel's own clock runs by itself (uts/os/core/clock.c).  The chip is
 * written when somebody sets the clock, so that the next start is right too.
 *
 * QEMU's machine has one, and so has the app's.  AWS has none.
 */

#include <stdint.h>

#include "kappara/core/clock.h"
#include "kappara/core/printk.h"

#define RTC_DR	0x000	/* read: the seconds since 1970, 32 bits */
#define RTC_LR	0x008	/* write: count on from here */

static uintptr_t chip;	/* 0: this machine has none */

static volatile uint32_t *reg(unsigned at) { return (volatile uint32_t *)(chip + at); }

void tod_init(uintptr_t at)
{
	chip = at;
	if (!chip) {
		kprintf("clock: this machine has no clock chip, so it is 1970\n");
		return;
	}
	const uint32_t now = *reg(RTC_DR);
	clock_start((int64_t)now * NSEC);
	kprintf("clock: chip at %p, %lu seconds since 1970\n", (void *)chip, (unsigned long)now);
}

void tod_set(int64_t seconds)
{
	if (chip) *reg(RTC_LR) = (uint32_t)seconds;
}
