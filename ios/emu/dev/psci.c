/*
 * ios/emu/dev/psci.c -- the power switch, also of the single CPUs
 *
 * The other half is uts/virt/psci.c, which calls the firmware of an ARM computer.  Here that is psci().
 */
#include "dev.h"

void stop_locked(void)
{
	if (!machine.ncpus) return;
	__atomic_store_n(&machine.stop, 1, __ATOMIC_SEQ_CST);
	cpus_kick_locked();
	pthread_cond_signal(&machine.busy);
	pthread_cond_signal(&model_work);
	pthread_cond_broadcast(&answered);
}

void machine_stop(void)
{
	lock();
	stop_locked();
	unlock();
}

static void *cpu_thread(void *s) { cpu_run(s); return NULL; }

uint64_t psci(struct cpu *s, uint64_t fn, uint64_t a, uint64_t b, uint64_t c)
{
	const uint64_t invalid = (uint64_t)-2, already = (uint64_t)-4;
	(void)s;
	switch (fn) {
	case 0x84000000: return 0x10000;			/* version 1.0 */
	case 0x84000009: machine.again = 1; machine_stop(); return 0;
	case 0x84000008: machine_stop(); return 0;
	case 0xc4000004:					/* does it exist, is it on? */
		if (a >= machine.ncpus) return invalid;
		return !machine.cpus[a]->on;
	case 0xc4000003: {
		if (a >= machine.ncpus) return invalid;
		struct cpu *t = machine.cpus[a];
		if (t->on) return already;
		t->pc   = b;
		t->x[0] = c;
		lock();
		__atomic_store_n(&t->on, 1, __ATOMIC_SEQ_CST);
		t->attention = 1;		/* it may have to stop at once */
		pthread_cond_signal(&machine.busy);
		unlock();
		start_thread(&t->thread, cpu_thread, t);
		return 0;
	}
	}
	return (uint64_t)-1;
}
