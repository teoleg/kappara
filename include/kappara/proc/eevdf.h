/*
 * include/kappara/proc/eevdf.h -- the scheduling class EEVDF, for the dispatcher (ADR-0034)
 *
 * What the class does and why is told in uts/os/proc/eevdf.c.  The dispatcher calls all of this with
 * the cpu_disp_lock of the first CPU held and IRQs masked, but for eevdf_init.
 */
#ifndef KAPPARA_PROC_EEVDF_H
#define KAPPARA_PROC_EEVDF_H

#include "kappara/proc/sched.h"

/* All of them wait in one queue of the dispatcher. */
#define EEVDF_PRI	KSCHED_PRI_TS_DEFAULT

extern const struct sclass_ops eevdf_class;

static inline int eevdf_on(void) { return defaultcid == SCLASS_EEVDF; }

void eevdf_init(void);

/* The programs have just come into the class: the accounts begin. */
void eevdf_begin(void);

/* Adds up the time since the last call, before anybody goes or gets a CPU.  eevdf_enter does it too. */
void eevdf_look(void);

/* t, of any class, will come into its queue.  Then its place there, for one of this class. */
void eevdf_enter(struct kthread *t);
void eevdf_insert(struct kthread *t);

/* Who goes next on CPU c: `stays`, which runs there and may go on (or NULL), or one of those who
 * wait.  Then `before` is who stands before it in the queue.  NULL: nobody. */
struct kthread *eevdf_first(const struct cpu *c, struct kthread *stays, struct kthread **before);

/* CPU c goes from prev to next, which may be of another class; the time is that of the last look. */
uint64_t eevdf_switch(struct cpu *c, struct kthread *prev, struct kthread *next, int sleeps);

/* t, which runs, gives way: it goes to the end of the queue. */
void eevdf_yield(struct kthread *t);

/* For a record that begins now, and for one step of it (ADR-0032). */
void eevdf_record(void);
void eevdf_says(struct disp_step *s, const struct kthread *t);

#endif
