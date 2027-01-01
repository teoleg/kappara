/*
 * include/kappara/arch/intr.h -- who interrupts a CPU, and what is called then
 *
 * A driver names itself and its handler, as with ddi_add_intr(9F) in Solaris, and irq_dispatch calls
 * the handler of the interrupt that has come and no other.
 */
#ifndef KAPPARA_INTR_H
#define KAPPARA_INTR_H

/* The names are in intr_name[], and in /proc/cpuload and /proc/dispq. */
enum intr_kind {
	INTR_CLOCK,		/* the timer of this CPU, 100 times a second */
	INTR_NETWORK,
	INTR_MODEL,		/* the machine has an answer of the model */
	INTR_CONSOLE,		/* the app asks how kappara is, or its window changed */
	INTR_CORES,		/* another CPU has work for this one (ipi.h) */
	INTR_KINDS
};
extern const char *const intr_name[INTR_KINDS];

/* From now on `handler` is called for this interrupt, on the first CPU. */
void intr_add(unsigned intid, enum intr_kind kind, void (*handler)(void));

/* The handler of this interrupt, or 0: only the numbers below INTR_IRQS can have one. */
#define INTR_IRQS	80
typedef void (*intr_fn)(void);
intr_fn intr_handler(unsigned irq);
enum intr_kind intr_kind_of(unsigned irq);	/* only for one that has a handler */

/* The last threads that an interrupt of this kind woke, the newest first.  Where tid is 0 there are no more. */
#define INTR_WOKE	6
struct intr_woke {
	unsigned      tid;
	char          name[32];
	unsigned long since;	/* when the handler began, in ticks of cntpct_el0 */
};
void intr_get_woke(enum intr_kind kind, struct intr_woke to[INTR_WOKE]);

/* Around each handler: they count it and its time and, when somebody records the scheduler's steps,
 * write it down (sched.c). */
void intr_begin(enum intr_kind kind);
void intr_end(void);

#endif
