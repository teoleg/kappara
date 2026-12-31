/*
 * ios/emu/dev/pl031.c -- the clock chip, a PL031
 *
 * The other half is uts/virt/pl031.c, which finds it in the device tree (boot.c).
 */
#include <time.h>

#include "dev.h"

/* The seconds since 1970, by this computer's or this iPhone's clock.  kappara can write them,
 * and that does nothing: nobody sets the time of an iPhone from in here. */
uint32_t pl031_read(uint64_t at, unsigned size)
{
	(void)at;
	(void)size;
	return (uint32_t)time(NULL);
}

void pl031_write(uint64_t at, uint32_t v)
{
	(void)at;
	(void)v;
}
