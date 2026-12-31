/*
 * ios/emu/devices.c -- what is at which address
 *
 * The devices themselves are in dev/, each in the file with the name of kappara's driver for it.  The
 * addresses are kappara's own, those of QEMU's `virt` machine, and each device does only what its driver
 * needs.
 */

#include "dev/dev.h"
#include "net.h"

struct machine machine = {
	.lock = PTHREAD_MUTEX_INITIALIZER,
	.busy = PTHREAD_COND_INITIALIZER,
};

static const struct device devices[] = {
	{ PLAT_PL011_BASE,       4 << 10,    uart_read,    uart_write,    false },
	{ PLAT_GIC_DIST_BASE,    64 << 10,   gicd_read,    gicd_write,    true },
	{ PLAT_GIC_REDIST_BASE,  512 << 10,  gicr_read,    gicr_write,    true },
	{ CLOCK_CHIP,            4,          pl031_read,   pl031_write,   false },
	{ PLAT_VIRTIO_MMIO_BASE, 16 << 10,   virtio_read,  virtio_write,  true },
};

/* The device at pa, or NULL: an empty bus. */
static const struct device *device_at(uint64_t pa)
{
	for (unsigned i = 0; i < sizeof devices / sizeof *devices; i++)
		if (pa - devices[i].base < devices[i].size) return &devices[i];
	return NULL;
}

uint64_t device_read(struct cpu *s, uint64_t pa, unsigned size)
{
	const struct device *d = device_at(pa);
	(void)s;
	if (!d) return ~0UL;
	lock();
	uint64_t v = d->read(pa - d->base, size);
	unlock();
	return v;
}

void device_write(struct cpu *s, uint64_t pa, unsigned size, uint64_t v)
{
	const struct device *d = device_at(pa);
	(void)s;
	(void)size;
	if (!d) return;
	if (d->locks) lock();
	d->write(pa - d->base, (uint32_t)v);
	if (d->locks) unlock();
}

void devices_init(void)
{
	virtio_start();
	if (machine.rom) model_start();
	monitor_start();
	if (machine.net) net_card();
	timer_start();
}

/* After all CPUs have stopped.  Others may still call machine_stop, serial_input and
 * monitor_ask: without CPUs those do nothing. */
void devices_free(void)
{
	if (machine.net) net_stop();
	timer_stop();
	if (machine.rom) model_stop();
	lock();
	for (unsigned i = 0; i < machine.ncpus; i++) cpu_free(machine.cpus[i]);
	machine.ncpus = 0;
	virtio_off();
	gic_off();
	uart_off();
	disk_close();
	unlock();
}
