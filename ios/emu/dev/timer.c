/*
 * ios/emu/dev/timer.c -- the timers of the CPUs, and a CPU that waits for an interrupt
 *
 * The other half is uts/virt/timer.c.
 */
#include <time.h>

#include "dev.h"

static pthread_t ticker_runs;

/* ---- time ---------------------------------------------------------- */

static uint64_t started;		/* when the machine was switched on */

uint64_t host_ticks(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return ((uint64_t)t.tv_sec * 1000000000 + (uint64_t)t.tv_nsec) / 16;
}

uint64_t counter(void) { return host_ticks() - started; }

static struct { uint64_t ctl, cval; } dummy;

static bool timer_field(struct cpu *s, unsigned reg, uint64_t **ctl, uint64_t **cval)
{
	switch (reg & ~7u) {
	case SYSREG(3, 3, 14, 2, 0): *ctl = &s->cntp_ctl; *cval = &s->cntp_cval; return true;
	case SYSREG(3, 3, 14, 3, 0): *ctl = &s->cntv_ctl; *cval = &s->cntv_cval; return true;
	}
	*ctl = &dummy.ctl;
	*cval = &dummy.cval;
	return false;
}

bool timer_read(struct cpu *s, unsigned reg, uint64_t *v)
{
	uint64_t *ctl, *cval, now = counter();
	if (reg == SYSREG(3, 3, 14, 0, 0)) { *v = CNTFRQ; return true; }
	if (reg == SYSREG(3, 3, 14, 0, 1) || reg == SYSREG(3, 3, 14, 0, 2)) { *v = now; return true; }
	if (!timer_field(s, reg, &ctl, &cval)) return false;
	switch (reg & 7) {
	case 0: *v = (uint32_t)(*cval - now); return true;
	case 1: *v = (*ctl & 3) | (*ctl & 1 && now >= *cval ? 4 : 0); return true;
	case 2: *v = *cval; return true;
	}
	return false;
}

bool timer_write(struct cpu *s, unsigned reg, uint64_t v)
{
	uint64_t *ctl, *cval;
	if (!timer_field(s, reg, &ctl, &cval)) return false;
	lock();
	switch (reg & 7) {
	case 0: *cval = counter() + (uint64_t)(int64_t)(int32_t)v; break;
	case 1: *ctl = v & 3; break;
	case 2: *cval = v; break;
	}
	unlock();
	return true;
}

/* ---- WFI and the clock's tick --------------------------------------- */

static bool all_idle(void)
{
	for (unsigned i = 0; i < machine.ncpus; i++)
		if (machine.cpus[i]->on && !machine.cpus[i]->idle) return false;
	return true;
}

/* A CPU that waits looks at its timers itself.  For those that run, this thread
 * does it every half millisecond; it sleeps when there are none. */
static void *ticker(void *unused)
{
	(void)unused;
	const struct timespec nap = { 0, 500000 };
	while (!__atomic_load_n(&machine.stop, __ATOMIC_SEQ_CST)) {
		nanosleep(&nap, NULL);
		lock();
		while (all_idle() && !machine.stop) pthread_cond_wait(&machine.busy, &machine.lock);
		uint64_t now = counter();
		for (unsigned i = 0; i < machine.ncpus; i++) {
			struct cpu *s = machine.cpus[i];
			if (s->on && !s->idle && !s->irq_active
			 && (timer_rings(s->cntp_ctl, s->cntp_cval, now)
			  || timer_rings(s->cntv_ctl, s->cntv_cval, now))) cpu_kick(s);
		}
		unlock();
	}
	return NULL;
}

/* Until an interrupt is pending, masked or not. */
void cpu_wait(struct cpu *s)
{
	lock();
	__atomic_store_n(&s->idle, 1, __ATOMIC_SEQ_CST);
	while (irq_pending(s) == NO_IRQ && !machine.stop) {
		uint64_t next = ~0UL;
		if ((s->cntp_ctl & 3) == 1) next = s->cntp_cval;
		if ((s->cntv_ctl & 3) == 1 && s->cntv_cval < next) next = s->cntv_cval;
		if (next == ~0UL) {
			pthread_cond_wait(&s->wake, &machine.lock);
			continue;
		}
		uint64_t now = counter(), ns = next > now ? (next - now) * 16 : 0;
		struct timespec t;
		clock_gettime(CLOCK_REALTIME, &t);
		if (ns > 1000000000) ns = 1000000000;
		t.tv_nsec += (long)ns;
		if (t.tv_nsec >= 1000000000) { t.tv_nsec -= 1000000000; t.tv_sec++; }
		pthread_cond_timedwait(&s->wake, &machine.lock, &t);
	}
	__atomic_store_n(&s->idle, 0, __ATOMIC_SEQ_CST);
	pthread_cond_signal(&machine.busy);
	unlock();
	cpu_kick(s);
}

void timer_start(void)
{
	started = host_ticks();
	pthread_create(&ticker_runs, NULL, ticker, NULL);
}

void timer_stop(void) { pthread_join(ticker_runs, NULL); }
