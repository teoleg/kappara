/*
 * uts/os/proc/eevdf.c -- the scheduling class EEVDF: the same CPU time for each thread (ADR-0034)
 * ================================================================================================
 *
 * The rule
 * --------
 * Every thread of a program has an account of the CPU time that it got.  The average of the
 * accounts is what each of them should have got by now.  Who got less is owed time.  Who got more
 * waits until the others have caught up.
 *
 * A thread that wants to run asks for a piece of time.  Its request begins where its account
 * stands, and its deadline is as far behind that as the piece is long.  A CPU looks at the requests
 * that have begun, those that are not later than the average, and takes the one with the earliest
 * deadline.  In milliseconds, with an average of 50:
 *
 *     thread   request from   deadline
 *     A             48            68      has begun
 *     B             49            52      has begun, and has to be over first: B goes
 *     C             53            73      has not begun, for C got more than the average
 *
 * So a thread that needs little comes soon, and in the long run nobody gets more than the others.
 * This is "earliest eligible virtual deadline first" of Ion Stoica and Hussein Abdel-Wahab (1995).
 * Unix had fair shares before, by other rules: AT&T in 1984, the University of Sydney in 1988.
 *
 * What kappara needs besides
 * --------------------------
 * There is one queue for all CPUs, and only the first CPU runs the kernel (ADR-0006).  That asks for
 * four rules more:
 *
 *   - Time counts only while somebody waits who could have had it.  A thread on a CPU that nobody
 *     else wants takes nothing from anybody.  Its pieces go by all the same, one after the other.
 *   - A program does not say how long a piece it needs.  The kernel takes what the thread has needed
 *     before, from waking up until it slept again, and a whole piece for one that goes on longer.
 *     Such a one computes.  The others are not sent away before they sleep.
 *   - The first CPU takes those who need the kernel before those who compute, if they are not ahead
 *     of the average.  While another CPU is idle it leaves those who compute to that one, and who
 *     computes there gives way to who needs the kernel.
 *   - A thread can be owed one piece and no more: the rest could not be given to it.  Nor is one
 *     that computes on another CPU more than a piece ahead: those who waited for the kernel
 *     meanwhile could not have run there.
 *
 * The threads wait in one queue of the dispatcher, that of the priority which programs begin with, in
 * the order of their deadlines.  The kernel's threads have a higher priority and go first, as with
 * the class TS.  Everything here is under the cpu_disp_lock of the first CPU.
 */
#include <stddef.h>
#include <stdint.h>

#include "kappara/proc/eevdf.h"

#define PIECE_MS	20

static struct {			/* all times in ticks of cntpct_el0 */
	int64_t  n;		/* the threads that run or wait */
	int64_t  sum;		/* their accounts; of one that runs, less the clock when its turn began */
	int64_t  runs[2];	/* so many of them run on the first CPU, and on the others */
	int64_t  clock[2];	/* how long somebody has waited who needed the first CPU, or any */
	int64_t  average;	/* of the accounts, at the last look */
	uint64_t looked;	/* when that was */
	int64_t  began;		/* the average when the record of the steps began */
	int64_t  piece, tick;
} all;

void eevdf_init(void)
{
	uint64_t hz;
	__asm__ volatile ("mrs %0, cntfrq_el0" : "=r"(hz));
	all.piece = (int64_t)hz * PIECE_MS / 1000;
	all.tick  = (int64_t)hz / 100;
}

void eevdf_look(void)
{
	const uint64_t now  = cntpct();
	const int64_t  time = (int64_t)(now - all.looked);
	if (time > 0) {			/* another CPU may have read a later one */
		all.looked = now;
		if (MASTER->cpu_nrunnable) all.clock[0] += time;
		if (MASTER->cpu_nmovable)  all.clock[1] += time;
	}
	if (all.n)
		all.average = (all.sum + all.runs[0] * all.clock[0] + all.runs[1] * all.clock[1]) / all.n;
}

/* The account of the thread that runs on c. */
static int64_t account(const struct cpu *c, const struct kthread *t)
{
	return t->t_got + all.clock[c != MASTER] - c->cpu_took;
}

/* So much of its piece it has still to get.  That goes by also while its account stands still. */
static int64_t left(const struct cpu *c, const struct kthread *t)
{
	return t->t_till - t->t_got - (int64_t)(all.looked - c->cpu_since);
}

/* So where its deadline is now. */
static int64_t deadline(const struct cpu *c, const struct kthread *t)
{
	return account(c, t) + left(c, t);
}

/* It computes: it goes on for a whole piece, as far as is known. */
static int computes(const struct kthread *t) { return t->t_need == all.piece; }

/* ---- Coming and going -------------------------------------------------- */

/* It has slept, or it is new.  It is owed as much as when it went to sleep: its own coming moves the
 * average, and that is reckoned in.  What it got too much has shrunk while the others went on. */
static void begin_account(struct kthread *t)
{
	int64_t owed = t->t_owed;
	if (owed < 0 && all.average - t->t_got > owed)
		owed = all.average < t->t_got ? all.average - t->t_got : 0;
	if (all.n) owed += owed / all.n;
	t->t_got  = all.average - owed;
	t->t_from = t->t_got;
	t->t_till = t->t_from + t->t_need;
	t->t_ran  = 0;
	t->t_here = 1;
	all.sum  += t->t_got;
	all.n++;
}

void eevdf_enter(struct kthread *t)
{
	const struct kthread *there = MASTER->cpu_thread;
	if (!t->t_here) eevdf_look();	/* one that comes back from a CPU has waited since the last look */
	if (!t->t_in_user && there->t_here && computes(there))
		MASTER->cpu_runrun = 1;	/* t needs the kernel: who computes leaves it to t */
	if (t->t_cid != SCLASS_EEVDF) return;
	t->t_pri = EEVDF_PRI;
	if (!t->t_here) begin_account(t);
}

/* Is the request over, with so much left of it?  Then the next one begins, as long as this one.  A
 * whole piece is over at the clock interrupt that is nearest to its end. */
static void ask_again(struct kthread *t, int64_t got, int64_t more)
{
	if (more > (computes(t) ? all.tick / 2 : 0)) return;
	t->t_from  = got;
	t->t_till += t->t_need - more;
}

/* It gets CPU c. */
static void take(struct cpu *c)
{
	const int k = c != MASTER;
	c->cpu_took = all.clock[k];
	all.sum    -= all.clock[k];
	all.runs[k]++;
}

/* It leaves CPU c.  `sleeps`: and does not come back into the queue. */
static void leave(struct cpu *c, struct kthread *t, int sleeps)
{
	const int k = c != MASTER;
	const int64_t more = left(c, t);
	t->t_got  = account(c, t);
	t->t_till = t->t_got + more;
	t->t_ran += (int64_t)(all.looked - c->cpu_since);
	all.sum  += all.clock[k];
	all.runs[k]--;

	int64_t owed = all.average - t->t_got, rest = 0;
	if (owed > all.piece) rest = owed - all.piece;
	else if (k && owed < -all.piece) rest = owed + all.piece;
	t->t_got  += rest;
	t->t_from += rest;
	t->t_till += rest;
	all.sum   += rest;
	if (!sleeps) {
		ask_again(t, t->t_got, more);
		return;
	}
	t->t_owed = owed - rest;
	t->t_need = (t->t_need + t->t_ran) / 2;
	if (t->t_need > all.piece) t->t_need = all.piece;
	t->t_here = 0;
	all.sum  -= t->t_got;
	all.n--;
}

uint64_t eevdf_switch(struct cpu *c, struct kthread *prev, struct kthread *next, int sleeps)
{
	if (prev->t_here) leave(c, prev, sleeps);
	if (next->t_here) {
		take(c);
		if (c == MASTER && computes(next) && !next->t_in_user
		    && MASTER->cpu_nrunnable > MASTER->cpu_nmovable)
			c->cpu_runrun = 1;	/* others wait for the kernel: see eevdf_enter */
	}
	return all.looked;
}

void eevdf_begin(void)
{
	eevdf_look();
	all.n = all.sum = all.runs[0] = all.runs[1] = 0;
	for (unsigned i = 0; i < KSCHED_NCPU; i++) {
		struct cpu *c = &cpus[i];
		if (!c->cpu_online || c->cpu_thread->t_cid != SCLASS_EEVDF) continue;
		begin_account(c->cpu_thread);
		c->cpu_thread->t_till += (int64_t)(all.looked - c->cpu_since);	/* its piece begins now */
		take(c);
	}
}

/* ---- The queue --------------------------------------------------------- */

/* Before the first whose deadline is later. */
void eevdf_insert(struct kthread *t)
{
	struct cpu *m = MASTER;
	struct kthread *before = NULL, *next = m->cpu_dispq_head[EEVDF_PRI];
	while (next && next->t_till <= t->t_till) {
		before = next;
		next   = next->next;
	}
	t->next = next;
	if (before) before->next = t;
	else m->cpu_dispq_head[EEVDF_PRI] = t;
	if (!next) m->cpu_dispq_tail[EEVDF_PRI] = t;
}

static int has_begun(const struct kthread *t) { return t->t_from <= all.average; }

/* Among those who wait in user mode, or among those who need the kernel: the earliest deadline of a
 * request that has begun, and when there is none, the request that begins next. */
static struct kthread *look_for(int in_user, struct kthread **before)
{
	struct kthread *b = NULL, *found = NULL;
	for (struct kthread *t = MASTER->cpu_dispq_head[EEVDF_PRI]; t; b = t, t = t->next) {
		if (t->t_in_user != in_user) continue;
		if (has_begun(t)) { *before = b; return t; }
		if (found && t->t_from >= found->t_from) continue;
		found   = t;
		*before = b;
	}
	return found;
}

static int another_idles(void)
{
	for (unsigned i = 1; i < KSCHED_NCPU; i++)
		if (cpus[i].cpu_online && cpus[i].cpu_idling) return 1;
	return 0;
}

static struct kthread *first_waiting(const struct cpu *c, struct kthread **before)
{
	const struct cpu *m = MASTER;
	struct kthread *call = NULL, *call_b = NULL;
	if (c == m && m->cpu_nrunnable > m->cpu_nmovable) {
		call = look_for(0, &call_b);
		if (call && (has_begun(call) || !m->cpu_nmovable || another_idles())) {
			*before = call_b;
			return call;
		}
	}
	struct kthread *t = m->cpu_nmovable ? look_for(1, before) : NULL;
	if (call && (!t || (!has_begun(t) && call->t_from < t->t_from))) {
		*before = call_b;
		return call;
	}
	return t;
}

/* t runs on c.  Does it go on, although `other` waits? */
static int goes_on(const struct cpu *c, const struct kthread *t, const struct kthread *other)
{
	const int mine = has_begun(t), its = has_begun(other);
	if (c == MASTER && t->t_in_user && !other->t_in_user && (its || another_idles())) return 0;
	if (mine != its) return mine;
	return mine ? deadline(c, t) <= other->t_till : t->t_from <= other->t_from;
}

struct kthread *eevdf_first(const struct cpu *c, struct kthread *stays, struct kthread **before)
{
	if (stays) {
		ask_again(stays, account(c, stays), left(c, stays));
		if (!computes(stays)) return stays;
	}
	struct kthread *t = first_waiting(c, before);
	return stays && (!t || goes_on(c, stays, t)) ? stays : t;
}

void eevdf_yield(struct kthread *t)
{
	const struct kthread *last = MASTER->cpu_dispq_tail[EEVDF_PRI];
	const int64_t till = deadline(curcpu(), t);
	if (last && till < last->t_till) t->t_till += last->t_till - till;
}

/* ---- The class --------------------------------------------------------- */

/* Its account begins when it comes into the queue. */
static void eevdf_cl_wakeup(struct kthread *t) { (void)t; }

/* The clock, on every CPU that runs a thread of the class.  One that goes on longer than it used to,
 * and for more than a moment, computes. */
static int eevdf_cl_tick(struct kthread *t)
{
	const struct cpu *c = curcpu();
	eevdf_look();
	const int64_t ran = t->t_ran + (int64_t)(all.looked - c->cpu_since);
	if (ran > t->t_need && ran > all.tick / 2) t->t_need = all.piece;
	struct kthread *before;
	return eevdf_first(c, t, &before) != t;
}

static void eevdf_cl_fork(struct kthread *t)
{
	t->t_pri  = EEVDF_PRI;
	t->t_quantum_left = 0;
	t->t_here = 0;
	t->t_got  = 0;
	t->t_owed = 0;
	t->t_need = all.piece;
}

const struct sclass_ops eevdf_class = {
	.name      = "EEVDF",
	.cl_wakeup = eevdf_cl_wakeup,
	.cl_tick   = eevdf_cl_tick,
	.cl_fork   = eevdf_cl_fork,
};

/* ---- For the record of the steps (ADR-0032) ---------------------------- */

void eevdf_record(void)
{
	eevdf_look();
	all.began = all.average;
}

static int32_t in_10us(int64_t ticks) { return (int32_t)(ticks * 1000 / all.tick); }

static int16_t in_short(int64_t ticks)
{
	const int32_t v = in_10us(ticks);
	return (int16_t)(v > INT16_MAX ? INT16_MAX : v < -INT16_MAX ? -INT16_MAX : v);
}

void eevdf_says(struct disp_step *s, const struct kthread *t)
{
	int64_t got = t->t_got, till = t->t_till;
	for (unsigned i = 0; i < KSCHED_NCPU; i++) {
		if (!cpus[i].cpu_online || cpus[i].cpu_thread != t) continue;
		got  = account(&cpus[i], t);
		till = deadline(&cpus[i], t);
	}
	s->ds_share = in_10us(all.average - all.began);
	s->ds_owed  = in_short(t->t_here ? all.average - got : t->t_owed);
	s->ds_due   = t->t_here ? in_short(till - all.average) : 0;
}
