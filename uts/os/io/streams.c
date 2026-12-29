/*
 * uts/os/io/streams.c -- SVR4 STREAMS framework, core
 * ================================================
 *
 * What this file is
 * -----------------
 * The bottom layer of the STREAMS subsystem: message allocation
 * and a simple per-queue deferred-message list.  See the comment
 * at the top of include/kappara/io/streams.h for the framework
 * overview and the data-structure diagrams.
 *
 * What's in here
 * --------------
 *   streams_init       create the slab caches for messages and queues
 *   allocb             allocate a message: header, data block and bytes
 *   freeb              drop one mblk's ref to the dblk; free if last
 *   freemsg            walk b_cont, freeb everything
 *   msgdsize           total size of an mblk chain
 *   allocq / freeq     a pair of queues from the queue cache, and back
 *   queue_init_pair    set up a pair: the read queue, the write queue behind it
 *   putq               append mp to q's deferred message list
 *   getq               pop the head of q's deferred message list
 *   flushq             free all of that list
 *   putnext            call q->q_next's put procedure
 *   backq              the queue that passes its messages on to q
 *   dupb / dupmsg      a second message for the same data, without a copy
 *   qenable            put q on the CPU's list of service procedures to run
 *   streams_run        run the service procedures on that list
 *   remove_runlist     take q off that list, before it is freed
 *
 * The stream head, open/close and I_PUSH/I_POP sit on top of these, in
 * stream_head.c: qattach and qdetach there put a module or driver on a
 * stream and take it off.  pullupmsg / linkb / unlinkb do not exist.
 *
 * The slab caches
 * ---------------
 *   dblk_16 ... dblk_2048   messages by the number of their bytes: the
 *                 data block, its first mblk_t and the bytes are one
 *                 object (ADR-0024), so allocb is one allocation
 *   mblk          an mblk_t for each dupb
 *   queue         a pair of queue_t, the read queue first: one for
 *                 each head, module and driver on a stream
 *
 * A message can have 2048 bytes at most.
 *
 * Refcount model
 * --------------
 *   allocb       one object of a dblk cache, db_ref = 1.
 *   freeb        --db_ref; the last one gives the object back.  An
 *                mblk that came from dupb goes back to its cache.
 *   freemsg      walk b_cont, freeb each link.
 *
 * dupb(mblk) returns a NEW mblk pointing at the
 * SAME dblk (incrementing db_ref).  Two views of the same payload,
 * one buffer.  This is the SVR4 "message duplication is cheap"
 * property and it's what makes STREAMS' fan-out reasonable.
 */

#include <stddef.h>
#include <stdint.h>

#include "kappara/core/atomic.h"
#include "kappara/core/kmem.h"
#include "kappara/core/printk.h"
#include "kappara/proc/sched.h"	/* curcpu, cpu_srvq_* */
#include "kappara/core/spinlock.h"
#include "kappara/io/streams.h"
#include "kappara/core/string.h"

static struct kmem_cache mblk_cache;
static struct kmem_cache queue_cache;

/* The sizes are picked so that 42, 28, 19, 12, 7, 3, 2 and 1 objects fill a
 * slab, each with the 80 bytes of its data block in front. */
static struct {
	const char        *name;
	size_t             size;	/* bytes of the message */
	struct kmem_cache  cache;
} dblk_caches[] = {
	{ .name = "dblk_16",   .size = 16   },
	{ .name = "dblk_64",   .size = 64   },
	{ .name = "dblk_128",  .size = 128  },
	{ .name = "dblk_256",  .size = 256  },
	{ .name = "dblk_496",  .size = 496  },
	{ .name = "dblk_1272", .size = 1272 },
	{ .name = "dblk_1944", .size = 1944 },
	{ .name = "dblk_2048", .size = 2048 },
};

#define N_DBLK_CACHES	(sizeof(dblk_caches) / sizeof(dblk_caches[0]))

void streams_init(void)
{
	kmem_cache_init(&mblk_cache, "mblk", sizeof(mblk_t));
	for (size_t i = 0; i < N_DBLK_CACHES; i++)
		kmem_cache_init(&dblk_caches[i].cache, dblk_caches[i].name,
				sizeof(dblk_t) + dblk_caches[i].size);
	kmem_cache_init(&queue_cache, "queue", 2 * sizeof(queue_t));

	kprintf("streams: caches up  mblk=%lu  dblk=%lu+data  queue=%lu  bytes\n",
		(unsigned long)sizeof(mblk_t),
		(unsigned long)sizeof(dblk_t),
		(unsigned long)(2 * sizeof(queue_t)));
}

/* ---- Message allocation ------------------------------------------------- */

mblk_t *allocb(size_t size, unsigned pri)
{
	(void)pri;	/* priority bands not honoured yet */

	size_t i = 0;
	while (i < N_DBLK_CACHES && dblk_caches[i].size < size)
		i++;
	if (i == N_DBLK_CACHES) {
		kprintf("allocb(%lu): too large\n", (unsigned long)size);
		return NULL;
	}

	dblk_t *db = kmem_cache_alloc(&dblk_caches[i].cache);
	if (!db)
		return NULL;

	db->db_base = (unsigned char *)(db + 1);
	db->db_lim  = db->db_base + size;	/* what was asked for */
	db->db_ref  = 1;
	db->db_type = M_DATA;

	mblk_t *mp = &db->db_mblk;
	mp->b_next  = NULL;
	mp->b_prev  = NULL;
	mp->b_cont  = NULL;
	mp->b_rptr  = db->db_base;
	mp->b_wptr  = db->db_base;
	mp->b_datap = db;
	mp->b_band  = 0;
	mp->b_flag  = 0;

	return mp;
}

void freeb(mblk_t *mp)
{
	if (!mp)
		return;
	dblk_t *db = mp->b_datap;
	if (mp != &db->db_mblk)		/* dupb made it */
		kmem_cache_free(&mblk_cache, mp);
	/* An interrupt can free one mblk of a data block while a thread frees
	 * another.  With only one left, nobody else has it. */
	if (db->db_ref == 1 || atomic_dec_and_test(&db->db_ref))
		kfree(db);
}

void freemsg(mblk_t *mp)
{
	while (mp) {
		mblk_t *next = mp->b_cont;
		freeb(mp);
		mp = next;
	}
}

size_t msgdsize(const mblk_t *mp)
{
	size_t n = 0;
	while (mp) {
		n += (size_t)(mp->b_wptr - mp->b_rptr);
		mp = mp->b_cont;
	}
	return n;
}

/* SVR4 dupb: allocate a new mblk_t referencing the same dblk.  The
 * buffer is NOT copied -- both mblks point at the same bytes -- but
 * the dblk's refcount goes up by one, so freeb on either correctly
 * decrements without freeing the shared buffer until the last
 * reference goes away.  b_rptr / b_wptr / b_band / b_flag are
 * copied so the new mblk sees the same window into the data; b_next
 * / b_prev / b_cont are reset.
 *
 * Used by stream muxes (IP demux multicast) to fan a single arriving
 * packet out to several bound upper streams without N copies of the
 * payload bytes -- only N tiny mblk headers. */
mblk_t *dupb(mblk_t *mp)
{
	if (!mp || !mp->b_datap)
		return NULL;
	mblk_t *cp = kmem_cache_alloc(&mblk_cache);
	if (!cp)
		return NULL;
	cp->b_next  = NULL;
	cp->b_prev  = NULL;
	cp->b_cont  = NULL;
	cp->b_rptr  = mp->b_rptr;
	cp->b_wptr  = mp->b_wptr;
	cp->b_datap = mp->b_datap;
	cp->b_band  = mp->b_band;
	cp->b_flag  = mp->b_flag;
	atomic_inc(&mp->b_datap->db_ref);
	return cp;
}

/* SVR4 dupmsg: dupb every link in the b_cont chain.  Returns the
 * head of a parallel chain, or NULL on alloc failure (partial chains
 * are freed -- caller never sees a half-built message). */
mblk_t *dupmsg(mblk_t *mp)
{
	mblk_t *head = NULL;
	mblk_t *tail = NULL;
	while (mp) {
		mblk_t *cp = dupb(mp);
		if (!cp) {
			if (head) freemsg(head);
			return NULL;
		}
		if (!head) head = cp;
		if (tail)  tail->b_cont = cp;
		tail = cp;
		mp = mp->b_cont;
	}
	return head;
}

/* ---- Queue plumbing ----------------------------------------------------- */

/*
 * allocq - a new pair of queues, set up for a module, a driver or the head:
 * System V's allocq and setq in one.  The pair is one object of the queue
 * cache.  Its read queue comes back, and the write queue lies behind it.
 * NULL when memory is missing.
 */
queue_t *allocq(struct qinit *rinit, struct qinit *winit)
{
	queue_t *rq = kmem_cache_alloc(&queue_cache);

	if (rq)
		queue_init_pair(rq, rinit, winit);
	return rq;
}

/* freeq - give a pair back to the cache.  rq is its read queue.  Only
 * qdetach calls it (ADR-0023). */
void freeq(queue_t *rq)
{
	kmem_cache_free(&queue_cache, rq);
}

/* Set up the pair that starts at rq: the read queue, and the write queue
 * behind it.  The cache hands out memory that was used before, so both are
 * cleared here. */
void queue_init_pair(queue_t *rq,
		     struct qinit *rinit, struct qinit *winit)
{
	queue_t *wq = rq + 1;

	kmemset(rq, 0, 2 * sizeof(*rq));

	rq->q_qinfo = rinit;
	wq->q_qinfo = winit;

	/* System V: which of the two it is.  WR, RD and OTHERQ go by it,
	 * so nothing may clear it. */
	rq->q_flag = QREADR;

	if (rinit && rinit->qi_minfo) {
		rq->q_minpsz = rinit->qi_minfo->mi_minpsz;
		rq->q_maxpsz = rinit->qi_minfo->mi_maxpsz;
		rq->q_hiwat  = rinit->qi_minfo->mi_hiwat;
		rq->q_lowat  = rinit->qi_minfo->mi_lowat;
	}
	if (winit && winit->qi_minfo) {
		wq->q_minpsz = winit->qi_minfo->mi_minpsz;
		wq->q_maxpsz = winit->qi_minfo->mi_maxpsz;
		wq->q_hiwat  = winit->qi_minfo->mi_hiwat;
		wq->q_lowat  = winit->qi_minfo->mi_lowat;
	}
}

void putq(queue_t *q, mblk_t *mp)
{
	mp->b_next = NULL;
	mp->b_prev = q->q_last;
	if (q->q_last)
		q->q_last->b_next = mp;
	else
		q->q_first = mp;
	q->q_last = mp;
	q->q_count += msgdsize(mp);

	if ((long)q->q_count >= q->q_hiwat)
		q->q_flag |= QFULL;
}

void putbq(queue_t *q, mblk_t *mp)
{
	mp->b_prev = NULL;
	mp->b_next = q->q_first;
	if (q->q_first)
		q->q_first->b_prev = mp;
	else
		q->q_last = mp;
	q->q_first = mp;
	q->q_count += msgdsize(mp);
	/* QFULL is not toggled here: we're putting back what we just
	 * pulled out, so the original ceiling state was already correct. */
}

mblk_t *getq(queue_t *q)
{
	mblk_t *mp = q->q_first;
	if (!mp)
		return NULL;
	q->q_first = mp->b_next;
	if (q->q_first)
		q->q_first->b_prev = NULL;
	else
		q->q_last = NULL;
	mp->b_next = NULL;
	mp->b_prev = NULL;

	q->q_count -= msgdsize(mp);
	if ((long)q->q_count <= q->q_lowat)
		q->q_flag &= ~QFULL;

	return mp;
}

void flushq(queue_t *q)
{
	for (mblk_t *mp; (mp = getq(q)); ) freemsg(mp);
}

int putnext(queue_t *q, mblk_t *mp)
{
	queue_t *next = q->q_next;
	if (!next || !next->q_qinfo || !next->q_qinfo->qi_putp) {
		freemsg(mp);
		return -1;
	}
	return next->q_qinfo->qi_putp(next, mp);
}

/* SVR4 put(): invoke a queue's own qi_putp.  Unlike putnext (which
 * traverses q->q_next), put delivers directly to the target queue
 * without following any chain.  This is the mux primitive: a driver
 * like IP whose rput needs to cross a stream boundary (to deliver
 * a demultiplexed packet to an upper protocol's queue stashed at
 * bind time) calls put on the foreign queue.  putnext would either
 * follow the wrong chain or jump into the destination's "next" hop;
 * put hits exactly the queue we have a pointer to. */
int put(queue_t *q, mblk_t *mp)
{
	if (!q || !q->q_qinfo || !q->q_qinfo->qi_putp) {
		freemsg(mp);
		return -1;
	}
	return q->q_qinfo->qi_putp(q, mp);
}

/* SVR4 backq(): the queue behind q, the one whose q_next is q.  It is the
 * partner of the queue that q's partner passes on to.  For the read queue of
 * a module that is the read queue of what lies below it; for its write queue,
 * the write queue of what lies above.  NULL at an end of the stream. */
queue_t *backq(queue_t *q)
{
	q = OTHERQ(q);
	if (q->q_next) {
		q = q->q_next;
		return OTHERQ(q);
	}
	return NULL;
}

/* ---- Service procedure scheduling -------------------------------------- */

/*
 * Per-CPU service-procedure runqueue.  Each cpu_t (sched.h) carries
 * cpu_srvq_head + cpu_srvq_tail + cpu_srvq_lock.  qenable pushes
 * onto the CALLING CPU's runqueue; streams_run drains the CALLING
 * CPU's runqueue.
 *
 * This is the SVR4-natural alignment for STREAMS on SMP: service
 * work follows the producer.  A driver that calls qenable from an
 * IRQ pinned to CPU N has its srvp drained on CPU N -- the data
 * cache locality of the mblks just stays where the work was done.
 * No cross-CPU runqueue contention in the common case.
 *
 * Threaded via q->q_runlink; QENAB in q_flag is the "I am already
 * on SOMEONE's runqueue" sentinel.  Note QENAB doesn't say WHICH
 * CPU; the migration story (qenable bound to CPU A while srvp
 * drains on CPU B because the queue moved) is a follow-up.  For
 * now a queue stays on whatever CPU first qenable'd it.
 */
void qenable(queue_t *q)
{
	if (!q || !q->q_qinfo || !q->q_qinfo->qi_srvp)
		return;
	struct cpu *c = curcpu();
	unsigned long f = spin_lock_irq_save(&c->cpu_srvq_lock);
	/* Not when it is on the list already, and not when it is being
	 * closed: qdetach frees it, and a freed queue must not be on the
	 * list (ADR-0023).  Solaris has the same test and the same flag. */
	if (q->q_flag & (QWCLOSE | QENAB)) {
		spin_unlock_irq_restore(&c->cpu_srvq_lock, f);
		return;
	}
	q->q_flag |= QENAB;
	q->q_runlink = NULL;
	if (c->cpu_srvq_tail)
		c->cpu_srvq_tail->q_runlink = q;
	else
		c->cpu_srvq_head = q;
	c->cpu_srvq_tail = q;
	spin_unlock_irq_restore(&c->cpu_srvq_lock, f);
}

/*
 * Per-CPU re-entrancy guard.  Now that syscalls run with IRQs
 * unmasked the timer can preempt a thread that's already inside
 * streams_run (via sys_yield); without this the IRQ-driven
 * sched_tick would walk the same runqueue from underneath us.
 * Keyed off cpu_id so different CPUs' streams_run calls don't
 * exclude each other.
 */
static volatile int streams_running[4];

void streams_run(void)
{
	struct cpu *c = curcpu();
	if (streams_running[c->cpu_id])
		return;
	streams_running[c->cpu_id] = 1;

	for (;;) {
		unsigned long f = spin_lock_irq_save(&c->cpu_srvq_lock);
		queue_t *q = c->cpu_srvq_head;
		if (!q) {
			spin_unlock_irq_restore(&c->cpu_srvq_lock, f);
			break;
		}
		c->cpu_srvq_head = q->q_runlink;
		if (!c->cpu_srvq_head)
			c->cpu_srvq_tail = NULL;
		q->q_runlink = NULL;
		q->q_flag &= ~QENAB;
		spin_unlock_irq_restore(&c->cpu_srvq_lock, f);

		/*
		 * srvp may call putnext -> downstream putp -> putq +
		 * qenable, which (on this same CPU) appends to our own
		 * runqueue.  That's the whole point of having a
		 * worklist: those appends get picked up by the next
		 * iteration.  Call srvp with NO locks held.
		 *
		 * Not for a queue that is being closed (QWCLOSE).  This
		 * tick can have come while its close routine runs, and
		 * what the service routine works with may be gone.
		 */
		if (q->q_qinfo->qi_srvp && !(q->q_flag & QWCLOSE))
			q->q_qinfo->qi_srvp(q);
	}

	streams_running[c->cpu_id] = 0;
}

/*
 * Take q off the list of service procedures, if it is on it.  Solaris
 * has the name.  qdetach calls this for both queues of a pair before it
 * frees them: a queue that stayed on the list was read, written and
 * called through at the next tick, after its memory had gone to
 * somebody else (ADR-0023).
 *
 * The list is searched, whatever QENAB says, so a flag that is wrong
 * cannot leave the queue on it.  Only the first CPU runs kernel code
 * and takes the interrupts of devices (ADR-0006), so every qenable
 * happened on the CPU that this runs on, and its list is the only one
 * a queue can be on.
 */
void remove_runlist(queue_t *q)
{
	struct cpu *c = curcpu();
	unsigned long f = spin_lock_irq_save(&c->cpu_srvq_lock);
	queue_t *prev = NULL, *p = c->cpu_srvq_head;

	while (p && p != q) {
		prev = p;
		p = p->q_runlink;
	}
	if (p) {
		if (prev)
			prev->q_runlink = q->q_runlink;
		else
			c->cpu_srvq_head = q->q_runlink;
		if (c->cpu_srvq_tail == q)
			c->cpu_srvq_tail = prev;
		q->q_runlink = NULL;
	}
	q->q_flag &= ~QENAB;
	spin_unlock_irq_restore(&c->cpu_srvq_lock, f);
}
