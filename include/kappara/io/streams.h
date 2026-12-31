/*
 * include/kappara/io/streams.h -- SVR4-style STREAMS framework
 * =========================================================
 *
 * This is the first piece of the STREAMS subsystem.  The names and
 * data structures match Unix System V Release 4 conventions so the
 * code reads the same as a 1990s SVR4 driver: mblk_t / dblk_t /
 * queue_t / qinit / module_info, plus allocb / freeb / freemsg /
 * putq / getq / putnext.
 *
 * Why STREAMS at all
 * ------------------
 * STREAMS turns any character-ish I/O path (tty, pipe, network,
 * pseudo-devices) into a stack of small, composable modules with
 * message-passing between them.  A user does open() on a stream
 * head; data flows up and down as mblk_t messages through the
 * module stack to a driver at the bottom.  Modules can be pushed
 * and popped at runtime (I_PUSH / I_POP) so the same driver can
 * be wrapped in line discipline, packetisation, encryption, ...
 *
 *      user (read / write / putmsg / getmsg via the stream head)
 *         |
 *         v
 *      +-------------+    stream head -- the boundary with user code
 *      |  sthread    |
 *      +-------------+
 *         | ^
 *         v |
 *      +-------------+    a pushed module, e.g. ldterm (line discipline)
 *      | module N    |
 *      +-------------+
 *         | ^
 *         v |
 *      +-------------+
 *      | ...         |
 *      +-------------+
 *         | ^
 *         v |
 *      +-------------+    bottom of the stack: the driver
 *      | driver      |    (e.g. PL011 UART driver as a STREAMS driver)
 *      +-------------+
 *         | ^
 *         v |
 *       hardware
 *
 * Each module exposes a paired queue_t (read queue going up,
 * write queue going down).  Messages flow downstream via
 * putnext(WR(q), mp) and upstream via putnext(RD(q), mp).
 *
 * Messages: mblk_t + dblk_t
 * -------------------------
 *
 *   mblk_t     "message block": header / linkage (cheap)
 *   dblk_t     "data block": where the bytes begin and end, their type,
 *              and how many mblks point at them
 *
 * allocb takes both in one piece, a struct mdbblock, as System V does
 * (ADR-0039): the message block comes first, its data block behind it.
 * Then there is room for the bytes of a small message.  More bytes lie
 * apart, in an object of a cache databuf_N.
 *
 *       up to 64 bytes         more
 *      +--------------+       +--------------+
 *      |  mblk_t      |       |  mblk_t      |
 *      |  b_datap --+ |       |  b_datap --+ |
 *      +------------|-+       +------------|-+
 *      |  dblk_t  <-+ |       |  dblk_t  <-+ |       +-----------+
 *      |  db_base --+ |       |  db_base ----------->|  N bytes  |
 *      +------------|-+       +--------------+       +-----------+
 *      |  databuf <-+ |       |  not used    |
 *      +--------------+       +--------------+
 *
 * Two mblks can share one dblk -- that's how SVR4 does cheap
 * message duplication (dupb / dupmsg).  freeb of the last mblk that
 * points at it gives the data block and the bytes back, whichever of
 * them that is.
 *
 * b_next chains messages in a queue's deferred-message list.
 * b_cont chains continuation pieces of the SAME message (a long
 * read split across multiple buffers, say).
 *
 * Message types (db_type)
 * -----------------------
 *   M_DATA   ordinary data (the vast majority)
 *   M_PROTO  protocol-control information that travels with data
 *   M_CTL    module-private control
 *   M_FLUSH  flush queues
 *   M_BREAK  line break (tty)
 *   ...      many more in real SVR4; we'll add as needed
 */

#ifndef KAPPARA_STREAMS_H
#define KAPPARA_STREAMS_H

#include <stddef.h>
#include <stdint.h>

/* ---- Message types ------------------------------------------------------ */

#define M_DATA		0x00	/* ordinary data */
#define M_PROTO		0x01	/* protocol control information */
#define M_CTL		0x0d	/* module-private control */
#define M_BREAK		0x08	/* line break */
#define M_HANGUP	0x07	/* no more data this side (SVR4 stream
				 * head turns this into SD_EOF -- used by
				 * the procfs and klog snapshots once
				 * their one-shot data is enqueued). */
#define M_FLUSH		0x06	/* flush queues: its one byte says which */
#define FLUSHR		0x01	/* what goes up, to the reader */
#define M_ERROR		0x05	/* error from driver / module */
#define M_IOCTL		0x09	/* ioctl command going DOWN */
#define M_IOCACK	0x0c	/* successful ack going UP */
#define M_IOCNAK	0x10	/* failure nak going UP */

/* ---- Ioctl control block ------------------------------------------------
 *
 * SVR4 strioctl: ioctl(fd, cmd, &data) on a STREAMS file builds one
 * of these (in the first mblk of an M_IOCTL chain) and sends it down
 * the write side.  Modules and the driver inspect ic_cmd; if they
 * recognise it they fill ic_error + ic_count, flip db_type to
 * M_IOCACK (success) or M_IOCNAK (failure), and putnext back UP.
 * The stream head wakes the calling thread and stream_ioctl copies
 * the response payload back to user space.
 *
 *   ic_cmd     opaque command number (TCGETA, TCSETA, ...).
 *   ic_count   on the way down: bytes in the b_cont payload.  On
 *              the way back up: bytes in the response.  Set to 0
 *              for "no payload" commands.
 *   ic_error   0 on M_IOCACK, errno-shaped int on M_IOCNAK.
 *   ic_tid     tid of the calling thread.  Lets the head match the
 *              ack to the right waiter (one stream can have many
 *              concurrent ioctl callers in principle, though only
 *              one is realistic with the current shell).
 */
struct iocblk {
	int  ic_cmd;
	int  ic_count;
	int  ic_error;
	int  ic_tid;
};

/* ---- Message block ------------------------------------------------------ */

struct msgb {
	struct msgb	*b_next;	/* next message in this queue */
	struct msgb	*b_prev;	/* previous message in this queue */
	struct msgb	*b_cont;	/* continuation of THIS message */
	unsigned char	*b_rptr;	/* read pointer within db_base..db_lim */
	unsigned char	*b_wptr;	/* write pointer */
	struct dblk	*b_datap;	/* the data block we point at */
	unsigned char	 b_band;	/* priority band */
	unsigned char	 b_flag;	/* per-mblk flags */
};

typedef struct msgb mblk_t;

/* ---- Data block --------------------------------------------------------- */

struct dblk {
	unsigned char	*db_base;	/* start of data buffer */
	unsigned char	*db_lim;	/* one past end of buffer */
	int		 db_ref;	/* how many mblks point at this dblk */
	unsigned char	 db_type;	/* M_DATA, M_PROTO, ... */
};

typedef struct dblk dblk_t;

/* ---- What allocb takes: both blocks and room for a small message ------- */

#define FASTBUF		64		/* with it a piece has 144 bytes, 28 to a page */

struct mdbblock {
	mblk_t		 msgblk;	/* first: both have one address */
	dblk_t		 datblk;	/* only allocb and freeb look for it here;
					 * all others follow b_datap */
	unsigned char	 databuf[FASTBUF];
};

/* ---- Module info -------------------------------------------------------- */

struct module_info {
	unsigned short	 mi_idnum;	/* module ID */
	const char	*mi_idname;	/* module name */
	long		 mi_minpsz;	/* min packet size */
	long		 mi_maxpsz;	/* max packet size */
	long		 mi_hiwat;	/* high water mark */
	long		 mi_lowat;	/* low water mark */
};

/* ---- qinit -- per-direction module config ------------------------------- */

struct queue;

struct qinit {
	int		(*qi_putp)(struct queue *q, mblk_t *mp);
	int		(*qi_srvp)(struct queue *q);
	int		(*qi_qopen)(struct queue *q);
	int		(*qi_qclose)(struct queue *q);
	struct module_info *qi_minfo;
};

/* ---- queue -- one direction of a module pair ---------------------------- */

#define QFULL		(1u << 0)	/* hit hi water mark */
#define QWANTR		(1u << 1)	/* reader is waiting */
#define QWANTW		(1u << 2)	/* writer is waiting */
#define QENAB		(1u << 3)	/* on the runqueue, srvp pending */
#define QWCLOSE		(1u << 4)	/* being closed: no service routine
					 * any more (qdetach sets it) */
#define QREADR		(1u << 5)	/* the read queue of its pair */

struct queue {
	struct qinit	*q_qinfo;	/* put / srv / open / close */
	mblk_t		*q_first;	/* head of deferred message list */
	mblk_t		*q_last;	/* tail of deferred message list */
	struct queue	*q_next;	/* the queue downstream of this one */
	struct queue	*q_runlink;	/* next queue on the service runqueue */
	void		*q_ptr;		/* module-private state */
	size_t		 q_count;	/* bytes currently queued */
	long		 q_minpsz;	/* per-queue copies of mi_* limits */
	long		 q_maxpsz;
	long		 q_hiwat;
	long		 q_lowat;
	unsigned	 q_flag;	/* QFULL / QWANT* / QENAB / QWCLOSE /
					 * QREADR */
};

typedef struct queue queue_t;

/* ---- streamtab: a module/driver's pair of qinits ------------------------ */

struct streamtab {
	struct qinit *st_rdinit;	/* read-side  (upstream) qinit */
	struct qinit *st_wrinit;	/* write-side (downstream) qinit */
};

/* ---- Public API --------------------------------------------------------- */

void    streams_init(void);

/* Line-discipline module (SVR4 ldterm).  ldterm_init registers it
 * with the module registry so I_PUSH "ldterm" can find it.
 * ldterm_selftest exercises canonical input, erase, VINTR, and
 * OPOST on a self-contained synthetic queue stack. */
void    ldterm_init(void);
void    ldterm_selftest(void);
void    ldterm_mioctl_selftest(void);

mblk_t *allocb(size_t size, unsigned pri);
void    freeb(mblk_t *mp);
void    freemsg(mblk_t *mp);
size_t  msgdsize(const mblk_t *mp);

/* dupb: new mblk sharing the same dblk via db_ref++.  dupmsg: dupb
 * every link in the b_cont chain.  Used by mux demux to fan one
 * arriving packet out to multiple bound upper streams without
 * copying the payload bytes. */
mblk_t *dupb (mblk_t *mp);
mblk_t *dupmsg(mblk_t *mp);

/* A pair of queues is one object, the read queue first and the write queue
 * behind it.  allocq takes a pair from the queue cache and sets it up, and
 * gives back its read queue; freeq gives the pair back.  queue_init_pair
 * sets up a pair that the caller keeps in memory of its own. */
queue_t *allocq(struct qinit *rinit, struct qinit *winit);
void    freeq(queue_t *rq);
void    queue_init_pair(queue_t *rq,
			struct qinit *rinit, struct qinit *winit);

void    putq(queue_t *q, mblk_t *mp);
mblk_t *getq(queue_t *q);
int     putnext(queue_t *q, mblk_t *mp);

/* SVR4 put: deliver directly to q's own qi_putp (no q_next walk).
 * The mux demux primitive -- a driver crossing into a foreign
 * stream via a queue pointer stashed at bind time uses put, not
 * putnext, because there's no shared q_next chain to follow. */
int     put    (queue_t *q, mblk_t *mp);

/* SVR4 backq: the queue that passes its messages on to q, or NULL
 * when there is none.  qdetach finds a pair's two neighbours with it. */
queue_t *backq  (queue_t *q);

/* Push mp back at the HEAD of q's deferred list.  Used by stream_read
 * when a read only partially consumed an mblk -- the rest needs to be
 * the next thing getq returns, not appended at the tail. */
void    putbq(queue_t *q, mblk_t *mp);

/* Free all messages that wait in q: SVR4's flushq(q, FLUSHALL).  Whoever may be interrupted by
 * the one who puts messages there holds the same lock as for getq. */
void    flushq(queue_t *q);

/*
 * Flow control, as in System V (ADR-0044).
 *
 *   canputnext(q)  is there room in the next queue?  0 when it is full; then the queue
 *                  remembers that somebody asked (QWANTW).
 *   backenable(q)  there is room in q again: run the service routine of the nearest
 *                  queue behind it that has one.  getq does it.
 */
int     canputnext(queue_t *q);
void    backenable(queue_t *q);

/* System V's splstr(D3DK) and splx(D3DK): no interrupt comes in between.  For a module that
 * keeps messages on its queue, because a packet or the clock tick can use the queue too. */
static inline unsigned long splstr(void)
{
	unsigned long s;
	__asm__ volatile ("mrs %0, daif; msr daifset, #2" : "=r"(s) : : "memory");
	return s;
}

static inline void splx(unsigned long s)
{
	__asm__ volatile ("msr daif, %0" : : "r"(s) : "memory");
}

/*
 * Service-procedure machinery.
 *
 *   qenable(q)     schedule q's qi_srvp to be called by streams_run.
 *                  Idempotent: a queue already on the runqueue is not
 *                  re-added.  A queue that is being closed (QWCLOSE)
 *                  is not added.
 *   streams_run()  drain the runqueue until empty; 0 when there was
 *                  nothing on it.  It is called before any program goes
 *                  on, as srv(9E) says, and before the CPU rests
 *                  (ADR-0044).
 *   streams_in_service()  a service routine is on its way.  It must not
 *                  sleep until another one wakes it.
 *   remove_runlist(q)  take q off the runqueue if it is on it.  A
 *                  queue has to be off before it is freed (ADR-0023);
 *                  qdetach in stream_head.c is the one caller.
 */
void    qenable(queue_t *q);
int     streams_run(void);
int     streams_in_service(void);
void    remove_runlist(queue_t *q);

/* From one queue of a pair to the other.  The two are one object, the read
 * queue first and the write queue behind it, as in System V, so the other
 * one is found by its place: no pointer joins them.  QREADR in q_flag says
 * which of the two a queue is.  As in Solaris, RD and WR take either queue
 * of a pair and give its read queue and its write queue. */
#define OTHERQ(q)	(((q)->q_flag & QREADR) ? (q) + 1 : (q) - 1)
#define RD(q)		(((q)->q_flag & QREADR) ? (q) : (q) - 1)
#define WR(q)		(((q)->q_flag & QREADR) ? (q) + 1 : (q))

/* SVR4 SAMESTR: is the queue after q on the same stream as q?  Not at the
 * end of a stream, and not where the write side of a pipe goes over into
 * the read side of its other end: there a write queue points at a read
 * queue.  The stream head walks its own modules and driver with it. */
#define SAMESTR(q) \
	((q)->q_next && \
	 (((q)->q_flag & QREADR) == ((q)->q_next->q_flag & QREADR)))

#endif
