/*
 * ios/emu/dev/gic.c -- the interrupt controller, a GICv3
 *
 * The other half is uts/virt/gic.c.  There are a distributor, a redistributor for each CPU, and the CPU's own
 * registers for them.  All priorities are equal, so an interrupt never interrupts another.
 */
#include <string.h>

#include "dev.h"

#define VTIMER_PPI	27		/* the other timer's; kappara does not use it */

static struct {
	uint32_t enabled[32], level[32], group[32];	/* one bit for each */
	uint32_t ctlr;
} gic;

/* The interrupt to deliver now, or NO_IRQ.  Under the lock. */
unsigned irq_pending(struct cpu *s)
{
	if (s->irq_active || !s->igrpen || s->pmr <= 0xa0) return NO_IRQ;
	uint64_t now = counter();
	uint32_t mine = s->private_pending;
	if (timer_rings(s->cntp_ctl, s->cntp_cval, now)) mine |= 1u << PLAT_TIMER_PPI;
	if (timer_rings(s->cntv_ctl, s->cntv_cval, now)) mine |= 1u << VTIMER_PPI;
	mine &= s->private_enabled;
	if (mine) return (unsigned)__builtin_ctz(mine);
	if (s->id == 0)			/* the shared ones all go to the first CPU */
		for (unsigned i = 1; i < 32; i++) {
			uint32_t on = gic.level[i] & gic.enabled[i];
			if (on) return 32 * i + (unsigned)__builtin_ctz(on);
		}
	return NO_IRQ;
}

bool irq_waiting(struct cpu *s)
{
	lock();
	bool yes = irq_pending(s) != NO_IRQ;
	unlock();
	return yes;
}

static void notice(struct cpu *s)	/* under the lock */
{
	cpu_kick(s);
	pthread_cond_signal(&s->wake);
}

void cpus_kick_locked(void)
{
	for (unsigned i = 0; i < machine.ncpus; i++) notice(machine.cpus[i]);
}

/* A shared interrupt's line; the lock is held. */
void set_level(unsigned intid, bool on)
{
	uint32_t bit = 1u << intid % 32, *w = &gic.level[intid / 32];
	*w = on ? *w | bit : *w & ~bit;
	if (on) notice(machine.cpus[0]);
}

bool icc_read(struct cpu *s, unsigned reg, uint64_t *v)
{
	switch (reg) {
	case SYSREG(3, 0, 12, 12, 0): {		/* IAR1 */
		lock();
		unsigned irq = irq_pending(s);
		if (irq != NO_IRQ) s->irq_active = 1;
		if (irq < 16) s->private_pending &= ~(1u << irq);
		unlock();
		*v = irq;
		return true;
	}
	case SYSREG(3, 0, 12, 12, 5): *v = 7; return true;		/* SRE */
	case SYSREG(3, 0, 12, 12, 7): *v = (uint64_t)s->igrpen; return true;
	case SYSREG(3, 0, 4, 6, 0):   *v = s->pmr; return true;
	case SYSREG(3, 0, 12, 12, 3): case SYSREG(3, 0, 12, 12, 4): *v = 0; return true;
	}
	return false;
}

bool icc_write(struct cpu *s, unsigned reg, uint64_t v)
{
	switch (reg) {
	case SYSREG(3, 0, 12, 12, 1):		/* EOIR1 */
		lock();
		s->irq_active = 0;
		cpu_kick(s);			/* there may be another one */
		unlock();
		return true;
	case SYSREG(3, 0, 12, 11, 5):		/* SGI1R: to other CPUs */
		lock();
		for (unsigned i = 0; i < machine.ncpus; i++)
			if (v >> 40 & 1 ? i != s->id : v >> i & 1) {
				machine.cpus[i]->private_pending |= 1u << (v >> 24 & 15);
				notice(machine.cpus[i]);
			}
		unlock();
		return true;
	case SYSREG(3, 0, 12, 12, 7): s->igrpen = v & 1; cpu_kick(s); return true;
	case SYSREG(3, 0, 4, 6, 0):   s->pmr = v & 0xff; cpu_kick(s); return true;
	case SYSREG(3, 0, 12, 12, 3): case SYSREG(3, 0, 12, 12, 4):
	case SYSREG(3, 0, 12, 12, 5): return true;
	}
	return false;
}

uint32_t gicd_read(uint64_t at, unsigned size)
{
	(void)size;
	unsigned n = (unsigned)(at & 0x7f) / 4;
	switch (at >> 7) {
	case 0x000 / 0x80:
		return at == 0 ? gic.ctlr : at == 4 ? 0x780000 | 7 : 0;	/* TYPER: 256 lines */
	case 0x080 / 0x80: return gic.group[n];
	case 0x100 / 0x80: case 0x180 / 0x80: return gic.enabled[n];
	case 0x200 / 0x80: case 0x280 / 0x80: return gic.level[n];
	}
	if (at >= 0x400 && at < 0x800) return 0xa0a0a0a0;
	if (at == 0xffe8) return 0x3b;		/* PIDR2: GICv3 */
	return 0;
}

void gicd_write(uint64_t at, uint32_t v)
{
	unsigned n = (unsigned)(at & 0x7f) / 4;
	switch (at >> 7) {
	case 0x000 / 0x80: if (at == 0) gic.ctlr = v; break;
	case 0x080 / 0x80: gic.group[n] = v; break;
	case 0x100 / 0x80: gic.enabled[n] |= v; notice(machine.cpus[0]); break;
	case 0x180 / 0x80: gic.enabled[n] &= ~v; break;
	}
}

uint32_t gicr_read(uint64_t at, unsigned size)
{
	(void)size;
	unsigned id = (unsigned)(at >> 17);
	if (id >= machine.ncpus) return 0;
	at &= 0x1ffff;
	if (at == 8) return id << 8 | (id + 1 == machine.ncpus ? 1u << 4 : 0);	/* TYPER */
	if (at == 0xc) return id;
	if (at == 0xffe8) return 0x3b;
	if (at == 0x10100 || at == 0x10180) return machine.cpus[id]->private_enabled;
	if (at == 0x10c00) return 0xaaaaaaaa;	/* ICFGR0: a call of another CPU is always an edge */
	return 0;
}

void gicr_write(uint64_t at, uint32_t v)
{
	unsigned id = (unsigned)(at >> 17);
	if (id >= machine.ncpus) return;
	struct cpu *s = machine.cpus[id];
	at &= 0x1ffff;
	if (at == 0x10100) { s->private_enabled |= v; notice(s); }
	if (at == 0x10180) s->private_enabled &= ~v;
}

void gic_off(void) { memset(&gic, 0, sizeof gic); }
