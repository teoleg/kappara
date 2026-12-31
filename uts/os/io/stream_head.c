/*
 * uts/os/io/stream_head.c -- STREAMS stream head, modules, drivers
 * =============================================================
 *
 * What's in here
 * --------------
 *   * Stream-head qinit (sh_rinit / sh_winit): the top of every
 *     stream stack.  sh_rq_putp queues messages arriving from below
 *     so sys_read can pop them; sh_wq_putp forwards downstream.
 *
 *   * stream_fops: the single struct file_ops that every STREAMS
 *     chrdev inode hangs its VFS dispatch off.  stream_open uses
 *     the inode's dev_t to look up cdevsw[MAJOR(rdev)], finds the
 *     driver's streamtab there, and builds a head + driver queue
 *     stack -- pure SVR4 cdevsw, not Linux's "f_ops on every inode."
 *     The VFS (uts/os/fs/vfs.c) owns the fd table; this file owns the
 *     per-stream state under file->f_private.
 *
 *   * streams_head_init: at boot, register the demo modules/drivers
 *     and publish the drivers as character-special files under /dev.
 *
 *   * Three demo modules/drivers:
 *
 *       "loop"   driver:  wq.putp echoes each mblk back up via
 *                          putnext(OTHERQ(q), mp).  Bottom of stack.
 *       "upper"  module:  rq.putp uppercases data on its way up.
 *       "delay"  module:  putp queues + qenables; srvp drains.
 *
 * Layering picture
 * ----------------
 *
 *     user --syscall--> VFS dispatch (vfs.c)
 *                           |
 *                           v
 *                       stream_fops (this file)
 *                           |
 *                           v
 *                       struct stdata + queue stack
 *                           |
 *                           v
 *                       driver (loop / future PL011 / ...)
 *
 * A module or driver is put on a stream by qattach and taken off by
 * qdetach, as in System V.  The open, I_PUSH, I_POP and the close all go
 * through the two, and nothing else makes or frees a queue (ADR-0023).
 */

#include <stddef.h>
#include <stdint.h>

#include "kappara/abi/syscall.h"	/* why a call failed */
#include "kappara/io/cdevsw.h"
#include "kappara/io/fbcon.h"
#include "kappara/core/kallsyms.h"
#include "kappara/core/klog.h"
#include "kappara/core/kmem.h"
#include "kappara/io/modeldev.h"
#include "kappara/net/icmp.h"
#include "kappara/net/ip.h"
#include "kappara/net/pktfilter.h"
#include "kappara/net/slip.h"
#include "kappara/net/tcp.h"
#include "kappara/net/udp.h"
#include "kappara/core/printk.h"
#include "kappara/proc/sched.h"
#include "kappara/proc/signal.h"
#include "kappara/io/stream_head.h"
#include "kappara/io/streams.h"
#include "kappara/core/string.h"
#include "kappara/io/termios.h"
#include "kappara/net/sockio.h"
#include "kappara/io/tty.h"
#include "kappara/core/uaccess.h"
#include "kappara/arch/uart.h"
#include "kappara/fs/vfs.h"

/* Forward-declared in streams.h. */
extern void streams_init(void);

/* ---- Module / driver registry ----------------------------------------- */

struct stmod_entry {
	const char		*name;
	struct streamtab	*st;
	struct stmod_entry	*next;
};

static struct stmod_entry *registry;

/* Head of the singly linked list of every live stdata.  shalloc pushes
 * here; stream_destroy removes.  /proc/streams walks it to show what's
 * currently open. */
static struct stdata *all_open_streams;

/* Stream heads.  /proc/slabinfo counts them by it (ADR-0024). */
static struct kmem_cache stream_head_cache;

void streams_register(const char *name, struct streamtab *st)
{
	struct stmod_entry *e = kmalloc(sizeof(*e));
	if (!e) {
		kprintf("streams_register: kmalloc failed for '%s'\n", name);
		return;
	}
	e->name = name;
	e->st   = st;
	e->next = registry;
	registry = e;
}

struct streamtab *streams_lookup(const char *name)
{
	for (struct stmod_entry *e = registry; e; e = e->next)
		if (kstrcmp(e->name, name) == 0)
			return e->st;
	return NULL;
}

void streams_for_each(void (*cb)(const char *name, struct streamtab *st,
				 void *arg),
		      void *arg)
{
	for (struct stmod_entry *e = registry; e; e = e->next)
		cb(e->name, e->st, arg);
}

void streams_for_each_open(void (*cb)(struct stdata *sd, void *arg),
			   void *arg)
{
	for (struct stdata *sd = all_open_streams; sd; sd = sd->sd_all_next)
		cb(sd, arg);
}

/* ---- Stream-head queue procedures ------------------------------------- */

static int sh_rq_putp(queue_t *q, mblk_t *mp)
{
	struct stdata *sd = q->q_ptr;
	/* M_HANGUP from below means "no more data is coming" -- procfs
	 * and klog send it after their one-shot snapshot is queued.
	 * Set SD_EOF so the next sys_read returns 0 and any
	 * blocked reader wakes to see EOF.  This is the SVR4 stream
	 * head's job: M_HANGUP doesn't get queued for the reader, it
	 * mutates head state.
	 *
	 * Phase 7: SD_EOF mutation and the data putq below both happen
	 * under sd_readwait.sq_lock, the same lock stream_read holds
	 * across its (getq + EOF check + sleep_on) window.  Closes the
	 * lost-wakeup race where a reader could getq() == NULL, observe
	 * SD_EOF unset, then sleep AFTER a writer's putq + wake-all
	 * completed (with no waiters present yet). */
	/* M_IOCACK / M_IOCNAK -- response to an ioctl we started
	 * earlier via strioctl.  Stash the mblk on the stdata and wake
	 * the waiter; strioctl owns it from there.  Don't touch the
	 * data queue or sd_readwait. */
	if (sd && (mp->b_datap->db_type == M_IOCACK
	        || mp->b_datap->db_type == M_IOCNAK)) {
		unsigned long f = spin_lock_irq_save(&sd->sd_ioc_wq.sq_lock);
		if (sd->sd_ioc_response) {
			/* Spurious or duplicated ack -- drop the
			 * newer one rather than overwriting an
			 * unhandled response. */
			spin_unlock_irq_restore(&sd->sd_ioc_wq.sq_lock, f);
			freemsg(mp);
			return 0;
		}
		sd->sd_ioc_response = mp;
		spin_unlock_irq_restore(&sd->sd_ioc_wq.sq_lock, f);
		kthread_wake_all(&sd->sd_ioc_wq);
		return 0;
	}

	/* M_IOCTL -- an ioctl on the other end of a pipe.  No module or
	 * driver knew it, so refuse it, as the SVR4 stream head does;
	 * otherwise the caller would wait forever.  A program can ask
	 * this way whether its output is a terminal. */
	if (sd && mp->b_datap->db_type == M_IOCTL) {
		mp->b_datap->db_type = M_IOCNAK;
		if (sd->sd_wq->q_next) putnext(sd->sd_wq, mp);
		else freemsg(mp);
		return 0;
	}

	/* M_FLUSH -- nobody is to read what waits here. */
	if (sd && mp->b_datap->db_type == M_FLUSH) {
		unsigned long f = spin_lock_irq_save(&sd->sd_readwait.sq_lock);
		if (*mp->b_rptr & FLUSHR) flushq(q);
		spin_unlock_irq_restore(&sd->sd_readwait.sq_lock, f);
		freemsg(mp);
		return 0;
	}

	if (mp->b_datap->db_type == M_HANGUP) {
		freemsg(mp);
		if (sd) {
			unsigned long f =
				spin_lock_irq_save(&sd->sd_readwait.sq_lock);
			sd->sd_flags |= SD_EOF;
			spin_unlock_irq_restore(&sd->sd_readwait.sq_lock, f);
			kthread_wake_all(&sd->sd_readwait);
			pollwakeup(&sd->sd_pollist, POLLHUP);
		}
		return 0;
	}
	if (sd) {
		unsigned long f =
			spin_lock_irq_save(&sd->sd_readwait.sq_lock);
		putq(q, mp);
		spin_unlock_irq_restore(&sd->sd_readwait.sq_lock, f);
	} else {
		putq(q, mp);
	}
	/* Wake any reader parked on this stream head's read queue.
	 * q_ptr was wired to the owning stdata in stream_build so we
	 * can hop back from the queue to its waitq without a global
	 * lookup.  The wake-all takes sd_readwait.sq_lock internally;
	 * because we already released it above, the reader either
	 * sees our putq via its own subsequent sq_lock+getq, or it
	 * was already asleep and gets surgically removed by wake_all. */
	if (sd) {
		kthread_wake_all(&sd->sd_readwait);
		pollwakeup(&sd->sd_pollist, POLLIN | POLLRDNORM);
	}
	return 0;
}

static int sh_wq_putp(queue_t *q, mblk_t *mp)
{
	return putnext(q, mp);
}

/* There may be room below again: whoever waits to write looks again. */
static void wake_writers(struct stdata *sd)
{
	kthread_wake_all(&sd->sd_writewait);
	pollwakeup(&sd->sd_pollist, POLLOUT);
}

/* The queue that was full calls back (backenable). */
static int sh_wq_srvp(queue_t *q)
{
	struct stdata *sd = q->q_ptr;
	if (sd) wake_writers(sd);
	return 0;
}

static struct module_info sh_minfo = {
	.mi_idnum  = 0,
	.mi_idname = "strhead",
	.mi_minpsz = 0,
	.mi_maxpsz = 4096,
	.mi_hiwat  = 16384,
	.mi_lowat  = 8192,
};

static struct qinit sh_rinit = {
	.qi_putp = sh_rq_putp, .qi_minfo = &sh_minfo
};
static struct qinit sh_winit = {
	.qi_putp = sh_wq_putp, .qi_srvp = sh_wq_srvp, .qi_minfo = &sh_minfo
};

/* ---- The "console" driver -- real PL011 TX via STREAMS ---------------
 *
 * Bottom of stack; wq.putp walks the mblk chain and pushes every byte
 * out via uart_putc.  Bytes you `write` to /dev/console end up on the
 * serial port for real -- not echoed by ksh, not loopback'd.
 *
 * RX comes from the kernel thread uart_rx below, which putnext's mblks up.
 */

static int console_wq_putp(queue_t *q, mblk_t *mp)
{
	(void)q;
	/* Hold the UART lock for the whole mblk so a write() shows up
	 * as one uninterrupted run of bytes -- otherwise per-character
	 * uart_putc calls would interleave with kprintf output on other
	 * CPUs.  Shares the same lock with kprintf for ordering across
	 * both paths. */
	unsigned long f = uart_acquire();
	for (mblk_t *m = mp; m; m = m->b_cont) {
		for (unsigned char *p = m->b_rptr; p < m->b_wptr; p++) {
			uart_putc_unlocked((char)*p);
			fbcon_putc_tee((char)*p);
		}
	}
	fbcon_tee_flush();
	uart_release(f);
	freemsg(mp);
	return 0;
}

static int console_rq_putp(queue_t *q, mblk_t *mp)
{
	return putnext(q, mp);
}

static struct module_info console_minfo = {
	.mi_idnum  = 200,
	.mi_idname = "console",
	.mi_minpsz = 0,
	.mi_maxpsz = 4096,
	.mi_hiwat  = 16384,
	.mi_lowat  = 8192,
};

static struct qinit console_rinit = {
	.qi_putp = console_rq_putp, .qi_minfo = &console_minfo
};
static struct qinit console_winit = {
	.qi_putp = console_wq_putp, .qi_minfo = &console_minfo
};

static struct streamtab console_streamtab = {
	.st_rdinit = &console_rinit,
	.st_wrinit = &console_winit,
};

/*
 * uart_rx_main: PL011 RX -> the terminal in front, else /dev/console
 * ------------------------------------------------------------------
 * Without this, RX bytes only reach the kernel via direct
 * uart_getc_nonblock calls (what ksh used to do).  This kthread
 * threads them through STREAMS instead so sys_read on /dev/console
 * returns them and any module pushed on the stream sees them on
 * their way up.
 *
 * console_active is the first opened /dev/console stream; the
 * feeder targets it.  Subsequent opens become write-only -- they
 * can still putnext bytes down to uart_putc but get no RX, since
 * we don't fan out yet.
 */

static struct stdata *console_active;

/* Walk down the wq chain to the driver's wq, return its OTHERQ
 * (the driver's rq).  That's the bottom of the upstream chain
 * for pushing received bytes into. */
static queue_t *bottom_driver_rq(struct stdata *sd)
{
	queue_t *wq = sd->sd_wq;
	while (wq->q_next)
		wq = wq->q_next;
	return RD(wq);
}

void uart_rx_main(void *arg)
{
	(void)arg;

	/*
	 * Phase 9 virtual-console switch keystroke: Ctrl-X N.  See
	 * the earlier note for why Ctrl-X rather than Ctrl-A (QEMU
	 * mon:stdio eats Ctrl-A).
	 */
	int vc_prefix_pending = 0;

	for (;;) {
		/*
		 * Always poll the UART FIFO.  Earlier versions waited
		 * until a sink (tty_drv_rq(active) or console_active)
		 * existed before reading, but that wedges the loop the
		 * moment you Ctrl-X to a tty nobody has opened: the
		 * follow-up Ctrl-X 0 (to come back) sits unread in the
		 * FIFO forever.  Cheap fix: read every iteration; drop
		 * non-switch bytes when there's nowhere to send them.
		 * Switch bytes (the Ctrl-X N escape) are always handled
		 * regardless of sink state.
		 */
		int c = uart_getc_nonblock();
		if (c < 0) {
			/* No data: park on the tick wq instead of yielding
			 * hot.  sched_tick wakes us at 100 Hz; that's plenty
			 * since PL011 has a 16-byte RX FIFO and we drain it
			 * in a tight loop once awake.  Tight kthread_yield
			 * here used to starve TS-class user threads (see
			 * the tcp_rtx fix for the same starvation pattern). */
			kthread_sleep_on(&sched_tick_wq);
			continue;
		}

		if (vc_prefix_pending) {
			vc_prefix_pending = 0;
			/* Only the visible (UART-backed) ttys are reachable
			 * via the keyboard switcher.  tty4+ are owned by
			 * remote bridges (telnetd) and shouldn't appear in
			 * the local rotation. */
			if (c >= '0' && c < '0' + NTTY_VISIBLE) {
				tty_switch(c - '0');
				continue;
			}
			/* Not a digit -- silently drop both the held
			 * Ctrl-X and the trailing byte.  The user typed
			 * a stale prefix; losing one byte beats injecting
			 * a Ctrl-X into the data stream. */
			continue;
		}

		if (c == 0x18) {	/* Ctrl-X */
			vc_prefix_pending = 1;
			continue;
		}

		/* Phase 6: prefer the currently-active tty's drv_rq;
		 * fall back to console_active if no /dev/tty<N> is
		 * open yet (early boot or pre-multi-tty user space). */
		queue_t *drq = tty_drv_rq(tty_active());
		if (!drq && console_active)
			drq = bottom_driver_rq(console_active);

		if (c == 0x03 && !tty_drv_rq(tty_active())) {
			/* Ctrl-C.  Above a /dev/tty<N> is ldterm, which
			 * makes a signal of it, as of Ctrl-Z.  Without a
			 * tty the last reader of the console gets it. */
			if (console_active) {
				struct stdata *sd = console_active;
				struct kthread *t = sd->sd_readwait.head;
				if (!t && sd->sd_last_reader)
					t = kthread_find(sd->sd_last_reader);
				if (t) kthread_signal(t, SIGINT);
			}
		} else if (drq) {
			mblk_t *mp = allocb(1, 0);
			if (mp) {
				*mp->b_wptr++ = (unsigned char)c;
				if (drq->q_next)
					putnext(drq, mp);
				else
					freemsg(mp);
			}
		}

		/* Loop back -- if more bytes are queued in the PL011 FIFO
		 * we drain them in one go (uart_getc_nonblock returns >=0).
		 * When the FIFO is empty the next iteration sleeps on the
		 * tick wq, so the reader thread gets the CPU. */
	}
}

/* ---- The "null" driver (writes go nowhere; reads return 0 bytes) ----- */

static int null_wq_putp(queue_t *q, mblk_t *mp)
{
	(void)q;
	freemsg(mp);
	return 0;
}

static int null_rq_putp(queue_t *q, mblk_t *mp)
{
	return putnext(q, mp);
}

static struct module_info null_minfo = {
	.mi_idnum  = 103,
	.mi_idname = "null",
	.mi_minpsz = 0,
	.mi_maxpsz = 4096,
	.mi_hiwat  = 16384,
	.mi_lowat  = 8192,
};

static struct qinit null_rinit = {
	.qi_putp = null_rq_putp, .qi_minfo = &null_minfo
};
static struct qinit null_winit = {
	.qi_putp = null_wq_putp, .qi_minfo = &null_minfo
};

static struct streamtab null_streamtab = {
	.st_rdinit = &null_rinit,
	.st_wrinit = &null_winit,
};

/* ---- The "loop" driver ------------------------------------------------ */

static int loop_wq_putp(queue_t *q, mblk_t *mp)
{
	queue_t *up = OTHERQ(q);
	if (!up || !up->q_next) {
		freemsg(mp);
		return -1;
	}
	return putnext(up, mp);
}

static int loop_rq_putp(queue_t *q, mblk_t *mp)
{
	return putnext(q, mp);
}

static struct module_info loop_minfo = {
	.mi_idnum  = 100,
	.mi_idname = "loop",
	.mi_minpsz = 0,
	.mi_maxpsz = 4096,
	.mi_hiwat  = 16384,
	.mi_lowat  = 8192,
};

static struct qinit loop_rinit = {
	.qi_putp = loop_rq_putp, .qi_minfo = &loop_minfo
};
static struct qinit loop_winit = {
	.qi_putp = loop_wq_putp, .qi_minfo = &loop_minfo
};

static struct streamtab loop_streamtab = {
	.st_rdinit = &loop_rinit,
	.st_wrinit = &loop_winit,
};

/* ---- The "delay" module ----------------------------------------------- */

/* It keeps what comes for its service routine, and as long as the next queue is full.  The
 * clock tick can run that routine while a program is in here, hence splstr. */
static int delay_putp(queue_t *q, mblk_t *mp)
{
	const unsigned long s = splstr();
	putq(q, mp);
	splx(s);
	qenable(q);
	return 0;
}

/* As srv(9E) has it: no room, so the message goes back, and the next queue calls when there
 * is some.  Only data waits. */
static int delay_srvp(queue_t *q)
{
	for (;;) {
		const unsigned long s = splstr();
		mblk_t *mp = getq(q);
		const int waits = mp && (mp->b_datap->db_type == M_DATA || mp->b_datap->db_type == M_PROTO)
		               && !canputnext(q);
		if (waits) putbq(q, mp);
		splx(s);
		if (!mp || waits)
			return 0;
		putnext(q, mp);
	}
}

static struct module_info delay_minfo = {
	.mi_idnum  = 102,
	.mi_idname = "delay",
	.mi_minpsz = 0,
	.mi_maxpsz = 4096,
	.mi_hiwat  = 16384,
	.mi_lowat  = 8192,
};

static struct qinit delay_rinit = {
	.qi_putp = delay_putp, .qi_srvp = delay_srvp, .qi_minfo = &delay_minfo
};
static struct qinit delay_winit = {
	.qi_putp = delay_putp, .qi_srvp = delay_srvp, .qi_minfo = &delay_minfo
};

static struct streamtab delay_streamtab = {
	.st_rdinit = &delay_rinit,
	.st_wrinit = &delay_winit,
};

/* ---- The "upper" module ----------------------------------------------- */

/*
 * Uppercases data in both directions.  In real SVR4 put procedures are
 * usually direction-specific (e.g. ldterm cooks input but lets output
 * through), but for a demo it's friendlier if "push upper" affects
 * everything you write/read.
 */
static void uppercase_mblk_chain(mblk_t *mp)
{
	for (mblk_t *m = mp; m; m = m->b_cont) {
		for (unsigned char *p = m->b_rptr; p < m->b_wptr; p++) {
			if (*p >= 'a' && *p <= 'z')
				*p = (unsigned char)(*p - 32);
		}
	}
}

static int upper_rq_putp(queue_t *q, mblk_t *mp)
{
	uppercase_mblk_chain(mp);
	return putnext(q, mp);
}

static int upper_wq_putp(queue_t *q, mblk_t *mp)
{
	uppercase_mblk_chain(mp);
	return putnext(q, mp);
}

static struct module_info upper_minfo = {
	.mi_idnum  = 101,
	.mi_idname = "upper",
	.mi_minpsz = 0,
	.mi_maxpsz = 4096,
	.mi_hiwat  = 16384,
	.mi_lowat  = 8192,
};

static struct qinit upper_rinit = {
	.qi_putp = upper_rq_putp, .qi_minfo = &upper_minfo
};
static struct qinit upper_winit = {
	.qi_putp = upper_wq_putp, .qi_minfo = &upper_minfo
};

static struct streamtab upper_streamtab = {
	.st_rdinit = &upper_rinit,
	.st_wrinit = &upper_winit,
};

/* ---- qattach / qdetach: a module or driver goes on a stream and off ---- */

/*
 * System V puts a module or driver on a stream with one function, qattach,
 * and takes it off with one other, qdetach.  Here the open, I_PUSH, I_POP
 * and the close all go through the two, and nothing else makes or frees a
 * queue (ADR-0023).  Before, four places did it by hand and each left
 * something out:
 *
 *   - close and I_POP freed a queue that was still on the list of service
 *     procedures.  The next clock tick read it, wrote into it and called a
 *     function through it, when its memory was somebody else's already.
 *   - I_POP called no close routine and left the module's messages.
 *   - I_PUSH did not look at what the module's open routine answered.
 *   - the other end of a pipe went on pointing at the queues of an end
 *     that was closed, and the next write called a function through them.
 */

/* What System V does at splstr: no interrupt comes between while a pair of
 * queues goes away.  An interrupt that brings a packet calls put routines,
 * and the clock tick calls service procedures. */
static spinlock_t str_lock = SPINLOCK_INIT;

/* Free every message that waits on `q`.  Safe on NULL. */
static void drain_q(queue_t *q)
{
	if (!q) return;
	mblk_t *mp;
	while ((mp = getq(q)) != NULL)
		freemsg(mp);
}

/*
 * qdetach - take a module or driver off its stream.  rq is its read queue.
 * clmode 1: it was opened, so its close routine is called.  clmode 0: its
 * open was refused or never happened, and the close routine is not called.
 * The head's own pair goes the same way, with clmode 0.
 *
 * In this order:
 *   1. the close routine;
 *   2. both queues leave the list of service procedures;
 *   3. the messages that still wait on them are freed, and who waited for
 *      room is called: he finds the next queue then;
 *   4. the two neighbours are pointed at each other, and the pair is freed.
 *
 * From the first line on, no service procedure of the pair is called any
 * more (QWCLOSE, the flag Solaris has for it).  A clock tick can come while
 * the close routine runs, and what the service procedure works with may be
 * gone by then.  Steps 2 to 4 are one piece for interrupts: nothing puts a
 * queue back on the list, or a message on a queue, between the moment it is
 * emptied and the moment it is freed.
 *
 * The neighbours: backq(rq) is the read queue below, or for a head the write
 * queue of a pipe's other end; backq(wq) is the write queue above.  One is
 * changed only when it does point at this pair.  The top read queue of a
 * stream that is linked under a multiplexor points at the multiplexor, and
 * backq then names a queue of the multiplexor.
 */
static void qdetach(queue_t *rq, int clmode)
{
	queue_t *wq = WR(rq), *q;
	unsigned long f;

	f = spin_lock_irq_save(&str_lock);
	rq->q_flag |= QWCLOSE;
	wq->q_flag |= QWCLOSE;
	spin_unlock_irq_restore(&str_lock, f);

	/* SVR4 convention: the close routine is on the READ-side qinit. */
	if (clmode && rq->q_qinfo && rq->q_qinfo->qi_qclose)
		rq->q_qinfo->qi_qclose(rq);

	f = spin_lock_irq_save(&str_lock);
	remove_runlist(rq);
	remove_runlist(wq);
	drain_q(rq);
	drain_q(wq);
	if (rq->q_flag & QWANTW) backenable(rq);
	if (wq->q_flag & QWANTW) backenable(wq);
	if ((q = backq(rq)) != NULL && q->q_next == rq)
		q->q_next = rq->q_next;
	if ((q = backq(wq)) != NULL && q->q_next == wq)
		q->q_next = wq->q_next;
	freeq(rq);		/* both queues: the pair is one object */
	spin_unlock_irq_restore(&str_lock, f);
}

/*
 * qattach - put a module or driver on a stream.  qp is the read queue of the
 * stream head.  The new pair goes in right below the head: the new read
 * queue passes on to qp, and qp's write queue to the new write queue.  Then
 * the open routine is called.  When it answers below zero, or memory is
 * missing, the pair is taken off again without a call of the close routine,
 * nothing that was taken is kept, and -1 comes back.
 *
 * drv is the stream when this is its driver, and NULL for a module.  A
 * driver's open routine finds the stream in q_ptr and reads its device
 * number there (tty, dl); it then puts its own state in q_ptr.  System V
 * hands the device number to the open routine itself.
 */
static int qattach(queue_t *qp, struct streamtab *st, struct stdata *drv)
{
	queue_t *rq = allocq(st->st_rdinit, st->st_wrinit);
	queue_t *wq, *below;

	if (!rq)
		return -1;
	wq = WR(rq);
	if (drv) {
		rq->q_ptr = drv;
		wq->q_ptr = drv;
		drv->sd_drv_rq = rq;
		drv->sd_drv_wq = wq;
	}

	/* The pair's own two pointers first, then its two neighbours: a
	 * message that an interrupt brings meanwhile finds a whole chain.
	 * What lay below the head is another pair's write queue, or for a
	 * pipe the read queue of its other end; OTHERQ is right for both. */
	below = WR(qp)->q_next;
	rq->q_next = qp;
	wq->q_next = below;
	if (below)
		OTHERQ(below)->q_next = rq;
	WR(qp)->q_next = wq;

	/* SVR4: the open routine is on the read side.  ldterm makes its
	 * state there, tcp its connection block, klog and the /proc files
	 * their text.  A no counts: the terminal driver has no terminal 9,
	 * dl no such interface, a module no memory (ADR-0018, ADR-0023). */
	if (st->st_rdinit && st->st_rdinit->qi_qopen
	    && st->st_rdinit->qi_qopen(rq) < 0) {
		if (drv) {
			drv->sd_drv_rq = NULL;
			drv->sd_drv_wq = NULL;
		}
		qdetach(rq, 0);
		return -1;
	}
	return 0;
}

/*
 * Take off the pair right below the head: the module on top, or the driver
 * when no module is left.  The caller has seen that there is one
 * (SAMESTR).
 *
 * I_LINK points the top read queue of the lower stream at the multiplexor
 * (stream_ilink below).  qdetach finds a pair's neighbours through the
 * queues' own pointers, as System V's does, so that one pointer is put back
 * to the stream's own head first.  What becomes of the link when its lower
 * stream is popped or closed is not settled here.
 */
static void detach_top(struct stdata *sd)
{
	queue_t *rq = RD(sd->sd_wq->q_next);

	rq->q_next = sd->sd_rq;
	if (rq == sd->sd_drv_rq) {
		sd->sd_drv_rq = NULL;
		sd->sd_drv_wq = NULL;
	}
	qdetach(rq, 1);
}

/* ---- I_PUSH / I_POP ---------------------------------------------------- */

/* Who waits for room waits for a queue that the new module now stands in front of, so he looks
 * again.  On a pipe that is the other end too: the module takes what comes from there. */
static int do_ipush(struct stdata *sd, const char *modname)
{
	struct streamtab *st = streams_lookup(modname);
	if (!st || qattach(sd->sd_rq, st, NULL) < 0)
		return -1;
	wake_writers(sd);
	if (sd->sd_peer)
		wake_writers(sd->sd_peer);
	return 0;
}

/* The module on top goes.  Never the driver.  And on a pipe never what
 * the other end pushed: that comes after this end's own modules, and
 * SAMESTR says no there. */
static int do_ipop(struct stdata *sd)
{
	if (!SAMESTR(sd->sd_wq) || sd->sd_wq->q_next == sd->sd_drv_wq)
		return -1;
	detach_top(sd);
	return 0;
}

/*
 * Take a whole stream apart: the modules from the top, as I_POP takes them,
 * then the driver, then the head's own pair and the stream itself.  The
 * close of the last file, the end of a stream that the kernel made for
 * itself, and an open that failed half-way all come here.
 */
static void stream_destroy(struct stdata *sd)
{
	/* Don't leave uart_rx pointing at a stream that goes.  In practice
	 * init never closes /dev/console. */
	if (console_active == sd)
		console_active = NULL;

	/* Off the list of open streams first, so that /proc/streams never
	 * walks a stream that is half apart. */
	struct stdata **link = &all_open_streams;
	while (*link && *link != sd) link = &(*link)->sd_all_next;
	if (*link == sd) *link = sd->sd_all_next;

	/* System V's strclose: as long as something of this stream lies
	 * below the head, the top of it goes.  The driver is the last.  A
	 * pipe has no driver, and what follows its own modules belongs to
	 * its other end. */
	while (SAMESTR(sd->sd_wq))
		detach_top(sd);

	/* The head has no open or close routine.  For a pipe this is where
	 * the other end stops pointing at us: its next write answers -1. */
	qdetach(sd->sd_rq, 0);
	kmem_cache_free(&stream_head_cache, sd);
}

/* ---- I_LINK / I_UNLINK -- STREAMS multiplexor linking ------------------ */
/*
 * SVR4 ioctl(upper_fd, I_LINK, lower_fd) joins two open streams: the
 * upper stream's driver (a multiplexor like /dev/ip) gains a "lower
 * link" handle pointing at the lower stream, and messages going UP
 * from the lower driver are diverted into the upper driver's read
 * queue instead of the lower stream head.  This is how IP gets
 * multiple netifs (lo0, slip0, eth0) underneath it: each is opened
 * as its own stream, then I_LINKed under /dev/ip.
 *
 * Mechanics:
 *   1. Allocate a muxid (small integer; user gets this back).
 *   2. Build an M_IOCTL{I_LINK} with a linkblk payload carrying
 *      the lower stream's queue handles.
 *   3. putnext down the upper stream's write side.  The upper
 *      driver's wput recognises I_LINK, records the lower's
 *      handles in its per-instance mux state, flips db_type to
 *      M_IOCACK and putnexts back up.
 *   4. Stream head receives the ACK via the existing sd_ioc_wq
 *      rendezvous (same machinery as TCGETA/TCSETA).
 *   5. On success the head rewires the lower stream's READ chain:
 *      the queue whose q_next was the lower stream head now points
 *      at the upper driver's drv_rq.  Lower-driver-side rput's
 *      putnext now lands in the upper driver, which can demux on
 *      proto byte (for IP) or whatever it tracks.
 *
 * I_UNLINK reverses the rewire and tells the upper driver to forget
 * the link.  The lower stream is otherwise unchanged and can be
 * closed normally afterwards (or another I_LINK can re-join it).
 */

#define MUX_MAX	16

static struct muxlink {
	int             muxid;        /* 0 = slot free; else 1..MUX_MAX */
	struct stdata  *upper;
	struct stdata  *lower;
	queue_t        *rewired_q;    /* queue whose q_next we mutated */
	queue_t        *saved_qnext;  /* original q_next; restored on UNLINK */
} muxtab[MUX_MAX];

static int alloc_muxid(void)
{
	for (int i = 0; i < MUX_MAX; i++) {
		if (muxtab[i].muxid == 0)
			return i + 1;
	}
	return -1;
}

static struct muxlink *find_mux(int muxid, struct stdata *upper)
{
	if (muxid < 1 || muxid > MUX_MAX) return NULL;
	struct muxlink *m = &muxtab[muxid - 1];
	if (m->muxid != muxid)      return NULL;
	if (upper && m->upper != upper) return NULL;
	return m;
}

/* Synchronously send an M_IOCTL down the upper stream's write side
 * and block on the existing sd_ioc_wq rendezvous until sh_rq_putp
 * catches the M_IOCACK / M_IOCNAK.  Returns the response mblk on
 * success (caller frees it), NULL on alloc failure. */
static mblk_t *send_iolink_ioctl(struct stdata *upper, int cmd,
                                 const struct linkblk *lk)
{
	mblk_t *iocmp = allocb(sizeof(struct iocblk), 0);
	if (!iocmp) return NULL;
	iocmp->b_datap->db_type = M_IOCTL;
	struct iocblk *ic = (struct iocblk *)iocmp->b_wptr;
	ic->ic_cmd   = cmd;
	ic->ic_count = (int)sizeof(struct linkblk);
	ic->ic_error = 0;
	ic->ic_tid   = curthread ? (int)curthread->tid : -1;
	iocmp->b_wptr += sizeof(*ic);

	mblk_t *data = allocb(sizeof(struct linkblk), 0);
	if (!data) { freemsg(iocmp); return NULL; }
	*(struct linkblk *)data->b_wptr = *lk;
	data->b_wptr += sizeof(*lk);
	iocmp->b_cont = data;

	putnext(upper->sd_wq, iocmp);

	unsigned long flags = spin_lock_irq_save(&upper->sd_ioc_wq.sq_lock);
	while (upper->sd_ioc_response == NULL) {
		kthread_sleep_on_locked(&upper->sd_ioc_wq, flags);
		flags = spin_lock_irq_save(&upper->sd_ioc_wq.sq_lock);
	}
	mblk_t *resp = upper->sd_ioc_response;
	upper->sd_ioc_response = NULL;
	spin_unlock_irq_restore(&upper->sd_ioc_wq.sq_lock, flags);
	return resp;
}

/* Find the queue just below the head on the lower stream's READ
 * side -- the one whose q_next is lower->sd_rq.  That's the queue
 * we rewire so data going UP enters the upper driver instead. */
static queue_t *lower_top_rq(struct stdata *lower)
{
	queue_t *q = lower->sd_drv_rq;
	while (q && q->q_next && q->q_next != lower->sd_rq)
		q = q->q_next;
	return (q && q->q_next == lower->sd_rq) ? q : NULL;
}

/* In-kernel I_LINK entry point used by both the user ioctl path
 * (do_ilink) and the boot self-test.  Takes the upper and lower
 * stdata directly. */
long stream_ilink(struct stdata *upper, struct stdata *lower)
{
	if (!upper || !lower || !upper->sd_drv_rq || !lower->sd_drv_rq)
		return -1;
	if (upper == lower)
		return -1;

	int muxid = alloc_muxid();
	if (muxid < 0) return -1;

	struct linkblk lk = {
		.l_qtop  = upper->sd_drv_wq,
		.l_qbot  = lower->sd_wq,	/* head wq; putnext sends INTO */
		.l_index = muxid,
	};
	mblk_t *resp = send_iolink_ioctl(upper, I_LINK, &lk);
	if (!resp) return -1;

	int ok = (resp->b_datap->db_type == M_IOCACK)
	      && ((struct iocblk *)resp->b_rptr)->ic_error == 0;
	freemsg(resp);
	if (!ok) return -1;

	queue_t *toprq = lower_top_rq(lower);
	if (!toprq) return -1;

	muxtab[muxid - 1].muxid       = muxid;
	muxtab[muxid - 1].upper       = upper;
	muxtab[muxid - 1].lower       = lower;
	muxtab[muxid - 1].rewired_q   = toprq;
	muxtab[muxid - 1].saved_qnext = toprq->q_next;
	toprq->q_next = upper->sd_drv_rq;

	return muxid;
}

long stream_iunlink(struct stdata *upper, int muxid)
{
	struct muxlink *m = find_mux(muxid, upper);
	if (!m) return -1;

	struct linkblk lk = {
		.l_qtop  = upper->sd_drv_wq,
		.l_qbot  = m->lower->sd_wq,
		.l_index = muxid,
	};
	mblk_t *resp = send_iolink_ioctl(upper, I_UNLINK, &lk);
	if (!resp) return -1;
	int ok = resp->b_datap->db_type == M_IOCACK;
	freemsg(resp);
	if (!ok) return -1;

	m->rewired_q->q_next = m->saved_qnext;
	m->muxid = 0;
	m->upper = m->lower = NULL;
	m->rewired_q = m->saved_qnext = NULL;
	return 0;
}

/* The stream that `lower` is linked under, or NULL.  The table of links
 * says it, however many modules the lower stream has (/proc/streams). */
struct stdata *stream_linked_under(const struct stdata *lower)
{
	for (int i = 0; i < MUX_MAX; i++)
		if (muxtab[i].muxid && muxtab[i].lower == lower)
			return muxtab[i].upper;
	return NULL;
}

/* User-side wrappers: resolve fds and call the stdata-level API. */
static long do_ilink(struct stdata *upper, int lower_fd)
{
	struct file *fl = fd_get(lower_fd);
	if (!fl || fl->f_ops != &stream_fops || !fl->f_private)
		return -1;
	return stream_ilink(upper, (struct stdata *)fl->f_private);
}

static long do_iunlink(struct stdata *upper, int muxid)
{
	return stream_iunlink(upper, muxid);
}

/* ---- stream_fops -- the file_ops the VFS dispatches through ----------- */

struct stdata *stream_build_kernel(struct streamtab *drv_st,
                                    const char *name, unsigned minor);

/*
 * A new stream head with its pair of queues: a stream without a driver, one
 * reference to it, on the list of open streams.  Solaris has the name.  The
 * cache hands out memory that was used before, so what is not set here is
 * cleared.  NULL when memory is missing, and then nothing is kept.
 */
static struct stdata *shalloc(const char *name, unsigned minor)
{
	struct stdata *sd = kmem_cache_alloc(&stream_head_cache);
	queue_t *rq = allocq(&sh_rinit, &sh_winit);
	if (!sd || !rq) {
		if (sd) kmem_cache_free(&stream_head_cache, sd);
		if (rq) qdetach(rq, 0);
		return NULL;
	}

	kmemset(sd, 0, sizeof(*sd));
	sd->sd_rq    = rq;
	sd->sd_wq    = WR(rq);
	sd->sd_refs  = 1;
	sd->sd_name  = name;
	sd->sd_minor = minor;
	sd->sd_readwait = (struct wait_queue)WAIT_QUEUE_INIT;
	sd->sd_writewait = (struct wait_queue)WAIT_QUEUE_INIT;
	sd->sd_ioc_wq   = (struct wait_queue)WAIT_QUEUE_INIT;

	/* Backref so sh_rq_putp can wake readers without a global
	 * queue->stdata lookup. */
	sd->sd_rq->q_ptr = sd;
	sd->sd_wq->q_ptr = sd;

	sd->sd_all_next = all_open_streams;
	all_open_streams = sd;
	return sd;
}

static struct stdata *stream_build(struct streamtab *drv_st, const char *name,
				   unsigned minor)
{
	/* The driver's pair comes below with qattach, as in System V's
	 * stropen.  stream_open stamps the resolved major. */
	struct stdata *sd = shalloc(name, minor);
	if (!sd)
		return NULL;

	/* First open of /dev/console captures the RX feed.  Subsequent
	 * opens become write-only (uart_rx_main only feeds one stream). */
	if (drv_st == &console_streamtab && !console_active)
		console_active = sd;

	/* The driver goes on: writes go down from the head to it, reads
	 * come up from it to the head.  qattach hands the stream to the
	 * driver's open routine in q_ptr.  Multi-minor drivers (tty) look
	 * up sd_minor there; the open routine typically overwrites q_ptr
	 * with its own per-instance state right after, so single-minor
	 * drivers that don't read q_ptr (klog, proc-*) are unaffected.
	 *
	 * SVR4 streams call the driver's qi_qopen on the read side at
	 * open time.  klog uses this to prime the queue with the ring
	 * buffer contents; most drivers leave it NULL.
	 *
	 * A driver that answers below zero refuses the open, and then
	 * there is no stream (ADR-0018).  The terminal driver refuses a
	 * terminal that it does not have, dl an interface.  Before, the
	 * open went on with q_ptr still pointing at `sd`, which the
	 * driver then took for its own state: a write and a close on
	 * /dev/tty9 stopped the kernel.  The driver's close routine is not
	 * called, since its open did not happen. */
	if (qattach(sd->sd_rq, drv_st, sd) < 0) {
		stream_destroy(sd);
		return NULL;
	}

	return sd;
}

static int stream_open(struct file *f)
{
	/* SVR4 cdev open: dev_t -> major -> cdevsw[] -> streamtab.
	 *
	 * Clone devices (SVR4 clone(7)): a node whose major is
	 * CDEV_MAJ_CLONE names its target driver in the MINOR.  Every
	 * open of such a node allocates a fresh minor on the target and
	 * builds a fresh stream -- /dev/tcp, /dev/udp and the one-shot
	 * /proc snapshots work this way.  (Divergence from SVR4: the
	 * framework allocates the minor rather than the driver's qopen,
	 * which keeps qi_qopen a one-arg function.)
	 *
	 * Non-clone devices get the SVR4 default: opens of the same
	 * (major, minor) share ONE stream, refcounted -- this is what
	 * makes init's three opens of /dev/ttyN one stream, generalized
	 * from the old tty-only special case.  CDEV_OPEN_EXCL opts a
	 * driver out (dl: the node names the device, so per-open fresh
	 * streams stand in for DL_ATTACH).
	 *
	 * A device file can have any numbers, since mknod makes it
	 * (ADR-0018).  So the open fails when no driver has the number,
	 * when a clone file names a driver that does not take clone
	 * opens (CDEV_CLONE), and when the driver refuses the device. */
	unsigned major = MAJOR(f->f_inode->i_rdev);
	unsigned minor = MINOR(f->f_inode->i_rdev);
	int      cloned = 0;

	if (major == CDEV_MAJ_CLONE) {
		major  = minor;
		cloned = 1;
	}

	struct cdev_entry *cdev = cdev_lookup(major);
	if (!cdev || !cdev->streamtab) {
		kprintf("stream_open: no driver at major %u\n", major);
		return -1;
	}
	if (cloned && !(cdev->flags & CDEV_CLONE)) {
		kprintf("stream_open: %s takes no clone opens\n", cdev->name);
		return -1;
	}

	if (cloned) {
		int m = cdev_minor_alloc(major);
		if (m < 0) {
			kprintf("stream_open: clone minors exhausted (%s)\n",
				cdev->name);
			return -1;
		}
		minor = (unsigned)m;
	} else if (!(cdev->flags & CDEV_OPEN_EXCL)) {
		/* Share an already-open stream on the same device. */
		for (struct stdata *sd = all_open_streams; sd;
		     sd = sd->sd_all_next) {
			if (sd->sd_major == major && sd->sd_minor == minor
			    && sd->sd_refs > 0) {
				sd->sd_refs++;
				f->f_private = sd;
				return 0;
			}
		}
	}

	struct stdata *sd = stream_build(cdev->streamtab, cdev->name, minor);
	if (!sd) {
		if (cloned) cdev_minor_free(major, minor);
		kprintf("stream_open: %s does not open device %u\n",
			cdev->name, minor);
		return -1;
	}
	sd->sd_major  = major;
	sd->sd_cloned = cloned;

	/* Auto-push per resolved driver -- kappara's hardcoded stand-in
	 * for the Solaris autopush database (sad(7D)).  When the module
	 * cannot be put on, there is no stream and the open fails
	 * (ADR-0023).  Before, the open went on without the module: a
	 * /dev/tcp without tcp, a terminal without its line discipline. */
	const char *mod = major == CDEV_MAJ_TTY   ? "ldterm"
			: major == CDEV_MAJ_ICMP  ? "icmp"
			: major == CDEV_MAJ_UDP   ? "udp"
			: major == CDEV_MAJ_TCP   ? "tcp"
			: major == CDEV_MAJ_MODEL ? "model" : NULL;
	if (mod && do_ipush(sd, mod) < 0) {
		kprintf("stream_open: %s cannot be put on %s\n", mod, cdev->name);
		stream_destroy(sd);
		if (cloned) cdev_minor_free(major, minor);
		return -1;
	}

	f->f_private = sd;
	return 0;
}

static int stream_close(struct file *f)
{
	struct stdata *sd = f->f_private;
	if (!sd) return 0;

	/* If this is one end of a pipe, the peer's reader sees EOF
	 * now that no more writers can reach it.  Wake any reader
	 * parked in stream_read so they observe SD_EOF and return 0
	 * instead of sleeping forever.  Both sides null their sd_peer
	 * so the peer's later close doesn't chase a freed pointer. */
	if (sd->sd_peer) {
		struct stdata *peer = sd->sd_peer;
		/* Same Phase-7 sq_lock interlock as sh_rq_putp's M_HANGUP
		 * branch: peer's reader checks sd_flags & SD_EOF under
		 * sd_readwait.sq_lock, so set the bit under the same lock
		 * so the reader can't miss the EOF + sleep forever. */
		unsigned long f =
			spin_lock_irq_save(&peer->sd_readwait.sq_lock);
		peer->sd_flags |= SD_EOF;
		spin_unlock_irq_restore(&peer->sd_readwait.sq_lock, f);
		peer->sd_peer   = NULL;
		sd->sd_peer     = NULL;
		kthread_wake_all(&peer->sd_readwait);
		kthread_wake_all(&peer->sd_writewait);	/* nobody will read */
		pollwakeup(&peer->sd_pollist, POLLHUP);
	}

	f->f_private = NULL;
	if (--sd->sd_refs > 0)
		return 0;

	/* Clone opens hand their minor back for reuse. */
	if (sd->sd_cloned)
		cdev_minor_free(sd->sd_major, sd->sd_minor);

	/* Last reference: the modules, the driver and the head go, and the
	 * stream with them. */
	stream_destroy(sd);
	return 0;
}

/*
 * SVR4 read vs getmsg
 * -------------------
 * Both consume from the stream head's read queue, but they have
 * different semantics on purpose:
 *
 *   read   -- byte-stream view.  Splits an mblk mid-buffer if `len`
 *             is smaller than the mblk, putbq()s the remainder, and
 *             chains across multiple b_cont mblks to fill `len`.
 *             Message boundaries are invisible to the caller.
 *
 *   getmsg -- message-oriented view.  Returns one whole logical
 *             message (the b_cont chain rooted at one getq) and
 *             splits its ctl (M_PROTO) and data (M_DATA) pieces
 *             into separate strbufs so the caller sees protocol
 *             metadata next to the payload it accompanies.
 *
 * read is therefore NOT a thin wrapper over getmsg -- they really
 * are separate read paths.  write, on the other hand, IS just a
 * putmsg with ctl=NULL/data=buf -- see stream_write below.
 */
/* Is the driver at the end of this stream a terminal, with job control? */
static int is_tty(const struct stdata *sd)
{
	return sd->sd_major == CDEV_MAJ_TTY;
}

static long stream_read(struct file *f, void *buf, size_t len)
{
	struct stdata *sd = f->f_private;
	if (!sd)
		return -1;

	/* Record this thread as the latest reader so the console's
	 * Ctrl-C delivery (uart_rx_main below) can find a target even
	 * when we're between sleep-and-wake at the moment 0x03 arrives.
	 * For non-console streams this is harmless. */
	if (curthread) sd->sd_last_reader = curthread->tid;

	/* Block until something arrives on the head's read queue, or
	 * the peer closes (SD_EOF) and the backlog is drained.  The
	 * SD_EOF check after getq is what gives us proper Unix EOF
	 * semantics: drained data is still returned before the 0.
	 *
	 * Phase 7: take sd_readwait.sq_lock around the whole (getq +
	 * EOF check + sleep_on) window.  sh_rq_putp / pipe close take
	 * the same lock around their putq + SD_EOF mutations, so the
	 * check-then-sleep race that drops a writer's wake when it
	 * fires "too early" (before the reader is on the wq) is
	 * closed.  kthread_sleep_on_locked releases sq_lock via the
	 * phase-5 extra_release pathway -- the reader is on the wq
	 * before any new writer can acquire sq_lock and putq more
	 * data. */
	mblk_t *mp;
	uint64_t rd_deadline = 0;
	if (sd->sd_rd_tmo_ms) {
		uint64_t freq, now;
		__asm__ volatile ("mrs %0, cntfrq_el0" : "=r"(freq));
		__asm__ volatile ("mrs %0, cntpct_el0" : "=r"(now));
		rd_deadline = now + (freq / 1000ULL)
		                  * (uint64_t)sd->sd_rd_tmo_ms;
	}
	unsigned long flags = spin_lock_irq_save(&sd->sd_readwait.sq_lock);
	for (;;) {
		/* Each time, as System V Release 4 does it: a program that
		 * sleeps here may have been put into the background. */
		if (is_tty(sd) && tty_in_background((int)sd->sd_minor)) {
			spin_unlock_irq_restore(&sd->sd_readwait.sq_lock, flags);
			if (tty_access((int)sd->sd_minor, SIGTTIN) < 0) return -1;
			flags = spin_lock_irq_save(&sd->sd_readwait.sq_lock);
		}
		mp = getq(sd->sd_rq);
		if (mp) break;
		if (sd->sd_flags & SD_EOF) {
			spin_unlock_irq_restore(&sd->sd_readwait.sq_lock, flags);
			return 0;	/* EOF -- no more writers */
		}
		if (f->f_flags & O_NONBLOCK) {
			spin_unlock_irq_restore(&sd->sd_readwait.sq_lock, flags);
			return -EAGAIN;
		}
		/* A signal that ends the program or has a handler
		 * short-circuits the read, so that check_signals deals
		 * with it on the way back out of the syscall. */
		{ struct kthread *me = curthread;
		  if (me && signal_interrupts(me)) {
			spin_unlock_irq_restore(&sd->sd_readwait.sq_lock,
					        flags);
			return -EINTR;
		  }
		}
		if (rd_deadline) {
			/* I_SRDTMO mode: park on the global tick wq and
			 * re-check every tick instead of sleeping on
			 * sd_readwait indefinitely.  A writer's wake to
			 * sd_readwait is not lost -- the queue gets
			 * re-checked on the next 10 ms tick, which is fine
			 * for the retransmit-timer callers this exists
			 * for (dhcpagent). */
			uint64_t now;
			__asm__ volatile ("mrs %0, cntpct_el0" : "=r"(now));
			if (now >= rd_deadline) {
				spin_unlock_irq_restore(
					&sd->sd_readwait.sq_lock, flags);
				return -1;	/* timed out */
			}
			spin_unlock_irq_restore(&sd->sd_readwait.sq_lock,
			                        flags);
			kthread_sleep_sig_tick();
			flags = spin_lock_irq_save(&sd->sd_readwait.sq_lock);
		} else {
			kthread_sleep_sig(&sd->sd_readwait, flags);
			/* sleep_on_locked releases sq_lock as part of
			 * ctx_switch save and restores our caller's IRQ
			 * state at the tail.  Re-acquire for the next loop
			 * iteration's getq. */
			flags = spin_lock_irq_save(&sd->sd_readwait.sq_lock);
		}
		{ struct kthread *me = curthread;
		  if (me && signal_interrupts(me)) {
			spin_unlock_irq_restore(&sd->sd_readwait.sq_lock,
					        flags);
			return -EINTR;
		  }
		}
	}
	spin_unlock_irq_restore(&sd->sd_readwait.sq_lock, flags);

	/*
	 * Walk the b_cont chain copying out bytes, advancing each mblk's
	 * b_rptr as we go.  When we run out of room (copied == len):
	 *   - mp has leftover -> putbq(mp) so the next read gets it
	 *   - mp's b_cont has leftover -> disconnect the drained prefix,
	 *     freemsg it, putbq the tail
	 * Otherwise (we drained the whole chain) just freemsg(mp).
	 *
	 * `cur` tracks the mblk we're currently consuming.  After the
	 * loop, cur != NULL means there's leftover starting at cur.
	 */
	unsigned char *out = buf;
	size_t copied = 0;
	int bad = 0;
	mblk_t *cur = mp;
	while (cur && copied < len) {
		size_t avail = (size_t)(cur->b_wptr - cur->b_rptr);
		size_t room  = len - copied;
		size_t n     = (avail < room) ? avail : room;
		if (copy_to_caller(out + copied, cur->b_rptr, n) < 0) {
			if (!copied) bad = 1;	/* the message stays */
			break;
		}
		copied      += n;
		cur->b_rptr += n;
		if (cur->b_rptr == cur->b_wptr) {
			cur = cur->b_cont;	/* fully drained; advance */
		} else {
			break;			/* leftover within this mblk */
		}
	}

	/* putbq mutates sd_rq -- same queue sh_rq_putp's putq writes
	 * to.  Take sd_readwait.sq_lock for the leftover put-back so a
	 * concurrent putq/getq doesn't trip over a half-updated
	 * q_first/q_last pair.  Lock is released immediately; the
	 * caller already copied data to user above without holding it,
	 * which is what we want (no spinlock across uaccess). */
	if (cur && cur != mp) {
		/* Drained mp..(predecessor of cur); leftover starts at cur. */
		mblk_t *prev = mp;
		while (prev->b_cont != cur)
			prev = prev->b_cont;
		prev->b_cont = NULL;
		freemsg(mp);
		unsigned long f2 =
			spin_lock_irq_save(&sd->sd_readwait.sq_lock);
		putbq(sd->sd_rq, cur);
		spin_unlock_irq_restore(&sd->sd_readwait.sq_lock, f2);
	} else if (cur) {
		/* mp itself has leftover; put it back unchanged. */
		unsigned long f2 =
			spin_lock_irq_save(&sd->sd_readwait.sq_lock);
		putbq(sd->sd_rq, mp);
		spin_unlock_irq_restore(&sd->sd_readwait.sq_lock, f2);
	} else {
		/* Chain fully drained. */
		freemsg(mp);
	}
	/* Tell the upstream module that we consumed bytes.  TCP uses
	 * this to send a window-update ACK when the receive window
	 * has materially re-opened. */
	if (copied > 0 && sd->sd_on_drain)
		sd->sd_on_drain(sd, sd->sd_on_drain_arg);
	return bad ? -1 : (long)copied;
}

static long stream_putmsg(struct file *f, const struct strbuf *ctl,
			  const struct strbuf *data, int flags);

/*
 * SVR4 write is a documented special case of putmsg: ctl=NULL,
 * data={buf,len}, flags=0.  Same M_DATA mblk lands on the same
 * downstream queue.  We make the equivalence literal here so any
 * change to message-build semantics happens in one place.
 *
 * The single deviation: write() returns the byte count on success
 * (POSIX), putmsg() returns 0 (SVR4).  We translate on the boundary.
 *
 * Into a pipe go PIPE_BUF bytes at a time, and each piece needs room, or one long
 * write would fill the memory.  A piece stays whole between those of other writers.
 * When one cannot go, the answer is what went before it.  Nothing at all sends no
 * message and does not wait (write(2), ADR-0037).
 */
#define PIPE_BUF	4096

static long stream_write(struct file *f, const void *buf, size_t len)
{
	const struct stdata *sd = f->f_private;
	const int is_pipe = sd && !sd->sd_drv_wq;
	const size_t most = is_pipe ? PIPE_BUF : len;
	size_t done = 0;

	if (is_pipe && !len)
		return 0;
	do {
		const size_t n = len - done < most ? len - done : most;
		struct strbuf data = {
			.maxlen = 0,
			.len    = (int)n,
			.buf    = (char *)(uintptr_t)buf + done,
		};
		long r = stream_putmsg(f, NULL, &data, 0);
		if (r < 0)
			return done ? (long)done : r;
		done += n;
	} while (done < len);
	return (long)done;
}

/* ---- M_IOCTL strioctl glue --------------------------------------------- */

/* Per-cmd payload size table -- maps the ioctl command to the
 * number of bytes the user buffer holds.  Used by both the
 * "build M_IOCTL going down" and the "copy response back to user"
 * paths so the two stay symmetric.  Unknown commands get 0 and
 * stream_ioctl bails out before allocating a payload mblk. */
static int strioctl_payload_size(int cmd)
{
	switch (cmd) {
	case TCGETA:
	case TCSETA:
	case TCSETAW:
	case TCSETAF:
		return (int)sizeof(struct termios);
	case TIOCGWINSZ:
	case TIOCSWINSZ:
		return (int)sizeof(struct winsize);
	case TCFLSH:
	case TIOCCDTR:
		return 0;
	case SIOCSIFADDR:
	case SIOCGIFADDR:
	case SIOCSIFNETMASK:
	case SIOCGIFNETMASK:
	case SIOCSIFGW:
	case SIOCGIFGW:
	case SIOCSIFDNS:
	case SIOCGIFDNS:
	case SIOCGIFHWADDR:
		return (int)sizeof(struct kifreq);
	default:
		return -1;
	}
}

/* Does this command carry data from user INTO the kernel?  All the
 * interface ioctls do -- even the G variants send the ifr_name down
 * so IP knows which netif to answer for. */
static int strioctl_copies_in(int cmd)
{
	switch (cmd) {
	case TCSETA:
	case TCSETAW:
	case TCSETAF:
	case TIOCSWINSZ:
	case SIOCSIFADDR:
	case SIOCGIFADDR:
	case SIOCSIFNETMASK:
	case SIOCGIFNETMASK:
	case SIOCSIFGW:
	case SIOCGIFGW:
	case SIOCSIFDNS:
	case SIOCGIFDNS:
	case SIOCGIFHWADDR:
		return 1;
	default:
		return 0;
	}
}

/* Does the response payload get copied back OUT to the user? */
static int strioctl_copies_out(int cmd)
{
	switch (cmd) {
	case TCGETA:
	case TIOCGWINSZ:
	case SIOCGIFADDR:
	case SIOCGIFNETMASK:
	case SIOCGIFGW:
	case SIOCGIFDNS:
	case SIOCGIFHWADDR:
		return 1;
	default:
		return 0;
	}
}

static long strioctl(struct stdata *sd, int cmd, long arg)
{
	int payload = strioctl_payload_size(cmd);
	if (payload < 0)
		return -1;
	if (!sd->sd_wq->q_next)
		return -1;

	/* Build the M_IOCTL mblk: iocblk header in the first mblk, the
	 * payload (a struct termios for TCSETA, etc.) chained via
	 * b_cont.  TCSETA / TCFLSH copy data IN from user; TCGETA gets
	 * its payload filled by the module on the way back up. */
	mblk_t *iocmp = allocb(sizeof(struct iocblk), 0);
	if (!iocmp) return -1;
	iocmp->b_datap->db_type = M_IOCTL;
	struct iocblk *ic = (struct iocblk *)iocmp->b_wptr;
	ic->ic_cmd   = cmd;
	ic->ic_count = payload;
	ic->ic_error = 0;
	ic->ic_tid   = curthread ? (int)curthread->tid : -1;
	iocmp->b_wptr += sizeof(*ic);

	if (payload > 0) {
		mblk_t *data = allocb((size_t)payload, 0);
		if (!data) {
			freemsg(iocmp);
			return -1;
		}
		/* SET-flavoured commands (and the SIOC G variants, which
		 * still send ifr_name down) carry data IN -- copy from
		 * user space (or kernel, for in-kernel callers).
		 * Pure-OUT commands get their payload filled by the
		 * module on the way back. */
		if (strioctl_copies_in(cmd)) {
			if (copy_from_caller(data->b_wptr,
			                     (const void *)(uintptr_t)arg,
			                     (size_t)payload) < 0) {
				freemsg(iocmp);
				freemsg(data);
				return -1;
			}
		}
		data->b_wptr += payload;
		iocmp->b_cont = data;
	}

	/* Send the M_IOCTL down the write side.  Modules + driver get
	 * their crack at it via their qi_putp; whoever recognises
	 * ic_cmd flips db_type and putnexts back up. */
	putnext(sd->sd_wq, iocmp);

	/* Wait for sh_rq_putp to stash the response.  sd_ioc_wq is
	 * the rendezvous queue.  We hold sq_lock around the check +
	 * sleep to close the lost-wakeup window that phases 5c/6/7
	 * handled for the data path. */
	unsigned long flags = spin_lock_irq_save(&sd->sd_ioc_wq.sq_lock);
	while (sd->sd_ioc_response == NULL) {
		kthread_sleep_on_locked(&sd->sd_ioc_wq, flags);
		flags = spin_lock_irq_save(&sd->sd_ioc_wq.sq_lock);
	}
	mblk_t *resp = sd->sd_ioc_response;
	sd->sd_ioc_response = NULL;
	spin_unlock_irq_restore(&sd->sd_ioc_wq.sq_lock, flags);

	/* Decode the response.  iocblk in the head mblk, payload (if
	 * any) in b_cont.  ic_error == 0 + db_type == M_IOCACK means
	 * success; M_IOCNAK or non-zero ic_error means failure. */
	long ret = -1;
	struct iocblk *ric = (struct iocblk *)resp->b_rptr;
	if (resp->b_datap->db_type == M_IOCACK && ric->ic_error == 0) {
		ret = 0;
		if (strioctl_copies_out(cmd) && resp->b_cont) {
			mblk_t *rdata = resp->b_cont;
			size_t n = (size_t)(rdata->b_wptr - rdata->b_rptr);
			if (n > (size_t)payload) n = (size_t)payload;
			if (copy_to_caller((void *)(uintptr_t)arg, rdata->b_rptr, n) < 0)
				ret = -1;
		}
	}
	freemsg(resp);
	return ret;
}

static long stream_ioctl(struct file *f, int cmd, long arg)
{
	struct stdata *sd = f->f_private;
	if (!sd)
		return -1;
	/* Whoever changes the terminal has to be in front (ADR-0030). */
	switch (cmd) {
	case TCSETA: case TCSETAW: case TCSETAF: case TCFLSH: case TIOCSWINSZ: case TIOCCDTR:
	case I_PUSH: case I_POP:
		if (is_tty(sd) && tty_access((int)sd->sd_minor, SIGTTOU) < 0)
			return -1;
	}
	switch (cmd) {
	case I_PUSH:
		return do_ipush(sd, (const char *)(uintptr_t)arg);
	case I_POP:
		return do_ipop(sd);
	case I_LINK:
		return do_ilink(sd, (int)arg);
	case I_UNLINK:
		return do_iunlink(sd, (int)arg);
	case I_SRDTMO:
		/* Kappara-local read timeout (ms); poll(2) stand-in for
		 * daemons like dhcpagent that must retransmit.  0 restores
		 * the default block-forever. */
		sd->sd_rd_tmo_ms = (unsigned)arg;
		return 0;
	default:
		/* Everything else flows down the stream as M_IOCTL.  The
		 * module or driver that owns the command (TCGETA on
		 * ldterm, future driver-private commands on a tty
		 * driver, ...) processes it and responds via M_IOCACK /
		 * M_IOCNAK. */
		return strioctl(sd, cmd, arg);
	}
}

/* Longer data goes in blocks of this size: one chain below its M_PROTO, or a
 * message each when there is none, as SVR4's write does it.  Half of what
 * allocb has at most, because ldterm makes two characters of a newline. */
#define STR_BLOCK	1024

/*
 * Room for what a program writes: at a pipe's other end, in a driver, or in a module that keeps
 * messages.  When there is none, the program has decided what happens (ADR-0037).  The call
 * waits until the full queue calls back (sh_wq_srvp), or with O_NONBLOCK it says -EAGAIN at
 * once.
 */
static int wait_for_room(const struct file *f, struct stdata *sd)
{
	int no = 0;

	/* Mostly there is room, and every write comes by here: one look, and no lock. */
	if ((sd->sd_drv_wq || sd->sd_peer) && canputnext(sd->sd_wq))
		return 0;

	unsigned long flags = spin_lock_irq_save(&sd->sd_writewait.sq_lock);
	for (;;) {
		if (!sd->sd_drv_wq && !sd->sd_peer)     no = -EPIPE;	/* a pipe that nobody reads */
		else if (canputnext(sd->sd_wq))         break;
		else if (f->f_flags & O_NONBLOCK)       no = -EAGAIN;
		else if (signal_interrupts(curthread))  no = -EINTR;
		if (no)
			break;
		kthread_sleep_sig(&sd->sd_writewait, flags);
		flags = spin_lock_irq_save(&sd->sd_writewait.sq_lock);
	}
	spin_unlock_irq_restore(&sd->sd_writewait.sq_lock, flags);

	/* A program that writes for nobody ends, unless it has said what else is to
	 * happen with SIGPIPE. */
	if (no == -EPIPE && curthread->t_proc)
		(void)kthread_signal(curthread, SIGPIPE);
	return no;
}

/* The same for the kernel's own writers: sleep once when there is no room.  0 when there is.
 * After a sleep the stream may be gone, so the caller looks first.  A service routine must
 * not sleep until another one wakes it; it looks again at the next clock tick. */
int stream_wait_room(struct stdata *sd)
{
	unsigned long flags = spin_lock_irq_save(&sd->sd_writewait.sq_lock);
	const int room = canputnext(sd->sd_wq);

	if (room || streams_in_service()) {
		spin_unlock_irq_restore(&sd->sd_writewait.sq_lock, flags);
		if (!room) kthread_sleep_on(&sched_tick_wq);
		return !room;
	}
	kthread_sleep_on_locked(&sd->sd_writewait, flags);
	return 1;
}

static long stream_putmsg(struct file *f, const struct strbuf *ctl,
			  const struct strbuf *data, int flags)
{
	struct stdata *sd = f->f_private;
	int no = 0;
	if (!sd)
		return -1;
	(void)flags;
	if (sd->sd_drv_wq && !sd->sd_wq->q_next)
		no = -1;
	else if (!sd->sd_drv_wq || (data && data->len > 0))
		no = wait_for_room(f, sd);
	if (no < 0)
		return no;

	mblk_t *ctlmp = NULL, *datamp = NULL;

	if (ctl && ctl->len > 0 && ctl->buf) {
		ctlmp = allocb((size_t)ctl->len, 0);
		if (!ctlmp)
			return -1;
		ctlmp->b_datap->db_type = M_PROTO;
		if (copy_from_caller(ctlmp->b_wptr, ctl->buf, (size_t)ctl->len) < 0) {
			freemsg(ctlmp);
			return -1;
		}
		ctlmp->b_wptr += ctl->len;
	}
	if (data && data->len > 0 && data->buf) {
		mblk_t **end = &datamp;
		for (int at = 0; at < data->len; end = &(*end)->b_cont) {
			int n = data->len - at < STR_BLOCK ? data->len - at : STR_BLOCK;
			if (!(*end = allocb((size_t)n, 0)) ||
			    copy_from_caller((*end)->b_wptr, (char *)data->buf + at, (size_t)n) < 0) {
				freemsg(datamp);
				freemsg(ctlmp);
				return -1;
			}
			(*end)->b_wptr += n;
			at += n;
		}
	}

	if (ctlmp) {
		ctlmp->b_cont = datamp;
		putnext(sd->sd_wq, ctlmp);
		return 0;
	}
	while (datamp) {
		mblk_t *next = datamp->b_cont;
		datamp->b_cont = NULL;
		putnext(sd->sd_wq, datamp);
		datamp = next;
	}
	return 0;
}

static long stream_getmsg(struct file *f, struct strbuf *ctl,
			  struct strbuf *data, int *flagsp)
{
	struct stdata *sd = f->f_private;
	if (!sd)
		return -1;

	/* Block until a message arrives.  Mirrors stream_read's wait
	 * shape: hold sd_readwait.sq_lock around the getq + EOF check
	 * + sleep_on so writers can't slip a message in between our
	 * empty-check and our sleep.  Without this an EL0 caller doing
	 * "putmsg request; getmsg response" races the kernel module's
	 * reply -- if our getmsg ran before the M_PROTO ack landed we
	 * used to return -1 and the caller would mistake it for a
	 * fatal error.  T_TCP_BIND_REQ from cmd/tcpconnect.c was the
	 * canonical victim. */
	mblk_t *mp;
	uint64_t gm_deadline = 0;
	if (sd->sd_rd_tmo_ms) {
		/* I_SRDTMO applies to getmsg too -- TPI clients (host's
		 * DNS lookup) block here, not in stream_read. */
		uint64_t freq, now;
		__asm__ volatile ("mrs %0, cntfrq_el0" : "=r"(freq));
		__asm__ volatile ("mrs %0, cntpct_el0" : "=r"(now));
		gm_deadline = now + (freq / 1000ULL)
		                  * (uint64_t)sd->sd_rd_tmo_ms;
	}
	unsigned long wflags = spin_lock_irq_save(&sd->sd_readwait.sq_lock);
	for (;;) {
		if (is_tty(sd) && tty_in_background((int)sd->sd_minor)) {
			spin_unlock_irq_restore(&sd->sd_readwait.sq_lock, wflags);
			if (tty_access((int)sd->sd_minor, SIGTTIN) < 0) return -1;
			wflags = spin_lock_irq_save(&sd->sd_readwait.sq_lock);
		}
		mp = getq(sd->sd_rq);
		if (mp) break;
		if (sd->sd_flags & SD_EOF) {
			spin_unlock_irq_restore(&sd->sd_readwait.sq_lock,
			                        wflags);
			return -1;
		}
		if (f->f_flags & O_NONBLOCK) {
			spin_unlock_irq_restore(&sd->sd_readwait.sq_lock,
			                        wflags);
			return -EAGAIN;
		}
		{ struct kthread *me = curthread;
		  if (me && (me->sig_pending & SIG_FATAL_MASK)) {
			spin_unlock_irq_restore(&sd->sd_readwait.sq_lock,
			                        wflags);
			return -1;
		  }
		}
		if (gm_deadline) {
			/* Same tick-parked timed wait as stream_read. */
			uint64_t now;
			__asm__ volatile ("mrs %0, cntpct_el0" : "=r"(now));
			if (now >= gm_deadline) {
				spin_unlock_irq_restore(
					&sd->sd_readwait.sq_lock, wflags);
				return -1;	/* timed out */
			}
			spin_unlock_irq_restore(&sd->sd_readwait.sq_lock,
			                        wflags);
			kthread_sleep_sig_tick();
			wflags = spin_lock_irq_save(&sd->sd_readwait.sq_lock);
		} else {
			kthread_sleep_sig(&sd->sd_readwait, wflags);
			wflags = spin_lock_irq_save(&sd->sd_readwait.sq_lock);
		}
	}
	spin_unlock_irq_restore(&sd->sd_readwait.sq_lock, wflags);

	mblk_t *cptr = NULL;
	mblk_t *dptr = NULL;
	if (mp->b_datap->db_type == M_PROTO) {
		cptr = mp;
		dptr = mp->b_cont;
	} else {
		dptr = mp;
	}

	if (ctl) {
		if (cptr) {
			size_t n = (size_t)(cptr->b_wptr - cptr->b_rptr);
			if ((int)n > ctl->maxlen) n = ctl->maxlen > 0 ? (size_t)ctl->maxlen : 0;
			if (copy_to_caller(ctl->buf, cptr->b_rptr, n) < 0) goto bad;
			ctl->len = (int)n;
		} else {
			ctl->len = -1;
		}
	}
	if (data) {
		if (dptr) {
			size_t n = (size_t)(dptr->b_wptr - dptr->b_rptr);
			if ((int)n > data->maxlen) n = data->maxlen > 0 ? (size_t)data->maxlen : 0;
			if (copy_to_caller(data->buf, dptr->b_rptr, n) < 0) goto bad;
			data->len  = (int)n;
			dptr->b_rptr += n;
		} else {
			data->len = -1;
		}
	}
	if (flagsp)
		*flagsp = 0;

	/* If the data mblk still has unconsumed bytes (caller's data->maxlen
	 * was smaller than the segment), put it back at the head of sd_rq
	 * so the next getmsg / read picks up the rest.  Without this we'd
	 * silently drop bytes -- the canonical victim was FTP STOR of an
	 * ELF where ftpd's recv buf was 512 but TCP MSS was 1460.
	 *
	 * Re-queue WITH the M_PROTO ctl head preserved so the next getmsg
	 * still sees the same primitive (T_TCP_DATA_IND for TCP) -- without
	 * it the user side would receive raw M_DATA and have no way to
	 * tell the leftover apart from a fresh segment.  Allocate a fresh
	 * copy of ctl because the upper module's putp may set up dptr's
	 * b_cont, and we mustn't tangle ourselves with the original mp's
	 * topology.  Take sd_readwait.sq_lock to keep the putbq atomic
	 * against concurrent sh_rq_putp pushers. */
	if (dptr && dptr->b_rptr < dptr->b_wptr) {
		mblk_t *leftover;
		if (cptr) {
			/* Clone the M_PROTO head so re-delivery looks
			 * exactly like the original message did. */
			size_t clen = (size_t)(cptr->b_wptr - cptr->b_rptr);
			mblk_t *ctl_copy = allocb(clen, 0);
			if (!ctl_copy) {
				/* Allocation failure: better to drop the
				 * leftover than to deadlock-loop the
				 * caller on a queue we can't put back. */
				freemsg(mp);
				return 0;
			}
			ctl_copy->b_datap->db_type = M_PROTO;
			kmemcpy(ctl_copy->b_wptr, cptr->b_rptr, clen);
			ctl_copy->b_wptr += clen;
			/* Detach the leftover data tail from mp and
			 * splice it onto the fresh ctl head. */
			cptr->b_cont = NULL;
			ctl_copy->b_cont = dptr;
			freemsg(cptr);
			leftover = ctl_copy;
		} else {
			/* No ctl on the original message; just re-queue
			 * the data tail by itself. */
			leftover = dptr;
			leftover->b_cont = NULL;
		}
		unsigned long lf =
		    spin_lock_irq_save(&sd->sd_readwait.sq_lock);
		putbq(sd->sd_rq, leftover);
		spin_unlock_irq_restore(&sd->sd_readwait.sq_lock, lf);
	} else {
		freemsg(mp);
	}
	/* Tell the upstream module that we consumed bytes.  See the
	 * matching stream_read hook for the canonical TCP use case. */
	if ((data && data->len > 0) || (ctl && ctl->len > 0)) {
		if (sd->sd_on_drain)
			sd->sd_on_drain(sd, sd->sd_on_drain_arg);
	}
	return 0;

bad:	/* the message stays, as if nobody had asked */
	wflags = spin_lock_irq_save(&sd->sd_readwait.sq_lock);
	putbq(sd->sd_rq, mp);
	spin_unlock_irq_restore(&sd->sd_readwait.sq_lock, wflags);
	return -1;
}

/* For poll (kappara/io/poll.h).  A stream that has ended is not ready to be written to, as poll(2)
 * says; there a write fails at once.  When it is full, canputnext has noted that somebody waits. */
static int stream_poll(struct file *f, short events, int any, short *revents,
		       struct pollhead **php)
{
	struct stdata *sd = f->f_private;
	short now = 0;

	if (stream_linked_under(sd))	/* its messages go to the other stream */
		return -EINVAL;
	if (sd->sd_rq->q_first)
		now |= POLLIN | POLLRDNORM;
	if (sd->sd_flags & SD_EOF)
		now |= POLLHUP;
	else if ((events & POLLOUT) && canputnext(sd->sd_wq))
		now |= POLLOUT;
	*revents = now & (events | POLLHUP);
	if (!*revents && !any)
		*php = &sd->sd_pollist;
	return 0;
}

struct file_ops stream_fops = {
	.open   = stream_open,
	.close  = stream_close,
	.read   = stream_read,
	.write  = stream_write,
	.ioctl  = stream_ioctl,
	.putmsg = stream_putmsg,
	.getmsg = stream_getmsg,
	.poll   = stream_poll,
};

/* ---- sys_pipe: anonymous STREAMS pipe -------------------------------- */

/*
 * Build two stream heads (no driver, no inode) and wire each one's
 * write side to the other's read side.  Writing to A's wq -> putnext
 * -> B's rq.putp (sh_rq_putp) -> putq.  A's reader getq's its own rq,
 * which received whatever B has written.
 *
 *     +-----+      head_wq.q_next      +-----+
 *     |  A  | -----------------------> |  B  |
 *     |head | <----------------------- |head |
 *     +-----+      head_wq.q_next      +-----+
 *           (each direction is a head-to-peer-head edge)
 */
long sys_pipe_impl(int fds[2])
{
	struct stdata *a = shalloc("pipe-a", 0);
	struct stdata *b = shalloc("pipe-b", 0);
	struct file *fa = kmalloc(sizeof(*fa));
	struct file *fb = kmalloc(sizeof(*fb));
	const int memory = a && b && fa && fb;
	int rd = -1, wr = -1;

	if (memory) {
		kmemset(fa, 0, sizeof(*fa));
		fa->f_ops = &stream_fops;
		fa->f_private = a;
		fa->f_refs = 1;
		kmemset(fb, 0, sizeof(*fb));
		fb->f_ops = &stream_fops;
		fb->f_private = b;
		fb->f_refs = 1;
		rd = fd_alloc(fa);
		wr = rd < 0 ? -1 : fd_alloc(fb);
	}
	if (wr < 0) {		/* not both: nothing of it stays */
		if (rd >= 0) fd_free(rd);
		kfree(fa);
		kfree(fb);
		if (a) stream_destroy(a);
		if (b) stream_destroy(b);
		return memory ? -EMFILE : -1;
	}

	/* Cross-wire: writes on A land on B's rq, and vice versa. */
	a->sd_wq->q_next = b->sd_rq;
	b->sd_wq->q_next = a->sd_rq;

	/* Pipe-peer pointers: when one end closes, stream_close uses
	 * these to set SD_EOF on the OTHER end (since the closer's
	 * writes were the only thing feeding the peer's read queue). */
	a->sd_peer = b;
	b->sd_peer = a;

	fds[0] = rd;	/* convention: fds[0] = read end, fds[1] = write */
	fds[1] = wr;
	return 0;
}

/* ---- The "klog" driver: replay the kernel log ring ------------------- */

/*
 * Pure SVR4 STREAMS driver: no per-file open hook.  The priming-from-
 * ring step is the read-side qi_qopen, invoked by stream_build the
 * moment the queue pair is wired up.  After that, sys_read just
 * drains the queued mblks via getq.  Write side rejects everything;
 * klog is read-only.
 */
static int klog_rq_putp(queue_t *q, mblk_t *mp)
{
	return putnext(q, mp);
}

static int klog_wq_putp(queue_t *q, mblk_t *mp)
{
	(void)q;
	freemsg(mp);
	return -1;	/* read-only device */
}

#define KLOG_CHUNK	1024

/* SVR4 read-side qopen: prime the stream with the current klog ring
 * by putnext'ing one mblk per KLOG_CHUNK upstream (so it lands on
 * the head's read queue, where sys_read drains from).  One allocation
 * per chunk so we stay inside the slab size caches (allocb caps at
 * the kmalloc max). */
static int klog_rq_qopen(queue_t *q)
{
	size_t total = klog_size();
	for (size_t off = 0; off < total; off += KLOG_CHUNK) {
		size_t want = total - off;
		if (want > KLOG_CHUNK) want = KLOG_CHUNK;
		mblk_t *mp = allocb(want, 0);
		if (!mp) break;
		size_t got = klog_copy((char *)mp->b_wptr, off, want);
		mp->b_wptr += got;
		putnext(q, mp);
	}
	/* Snapshot is done -- no more data will be queued, so signal
	 * EOF to any reader.  M_HANGUP travels up like any other
	 * message and the stream head turns it into SD_EOF. */
	mblk_t *hup = allocb(1, 0);
	if (hup) {
		hup->b_datap->db_type = M_HANGUP;
		putnext(q, hup);
	}
	return 0;
}

static struct module_info klog_minfo = {
	.mi_idnum  = 201,
	.mi_idname = "klog",
	.mi_minpsz = 0,
	.mi_maxpsz = 4096,
	.mi_hiwat  = 16384,
	.mi_lowat  = 8192,
};

static struct qinit klog_rinit = {
	.qi_putp   = klog_rq_putp,
	.qi_qopen  = klog_rq_qopen,
	.qi_minfo  = &klog_minfo
};
static struct qinit klog_winit = {
	.qi_putp = klog_wq_putp, .qi_minfo = &klog_minfo
};

/* ---- /dev/ksyms -- kernel symbol table dump ---------------------------
 *
 * Solaris-shaped char device: read(2) returns the kernel symbol
 * table.  We emit nm(1)-compatible text rows rather than the full
 * Solaris ELF image -- text is what shells eat (`cat`, `grep`,
 * `awk`) and what the kappara cmd/nm tool already knows how to
 * parse.  The ELF semantics are a separate piece of work; the
 * data is identical, just wrapped differently.
 *
 * Each line:  "<16-hex addr> T <name>\n"
 * Only text symbols are exposed (the only kind kallsyms records),
 * so the type column is always 'T'.
 *
 * Like the /proc dump streams, this is snapshot-and-hangup: qopen formats
 * the whole table into the read queue, sends M_HANGUP, never sees
 * an event again.
 */

#define KSYMS_CHUNK	1024

struct ksyms_emit {
	queue_t *q;
	mblk_t  *cur;	/* in-flight buffer, NULL when empty */
};

static void ksyms_emit_byte(struct ksyms_emit *e, char c)
{
	if (!e->cur) {
		e->cur = allocb(KSYMS_CHUNK, 0);
		if (!e->cur) return;
	}
	if (e->cur->b_wptr >= e->cur->b_datap->db_lim) {
		putnext(e->q, e->cur);
		e->cur = allocb(KSYMS_CHUNK, 0);
		if (!e->cur) return;
	}
	*e->cur->b_wptr++ = (uint8_t)c;
}

static void ksyms_emit_str(struct ksyms_emit *e, const char *s)
{
	while (*s) ksyms_emit_byte(e, *s++);
}

static void ksyms_emit_hex16(struct ksyms_emit *e, uint64_t v)
{
	for (int i = 60; i >= 0; i -= 4) {
		unsigned d = (unsigned)(v >> i) & 0xfu;
		ksyms_emit_byte(e, (char)(d < 10 ? '0' + d : 'a' + d - 10));
	}
}

static int ksyms_row(uint64_t addr, const char *name, void *arg)
{
	struct ksyms_emit *e = arg;
	ksyms_emit_hex16(e, addr);
	ksyms_emit_str(e, " T ");
	ksyms_emit_str(e, name);
	ksyms_emit_byte(e, '\n');
	return 0;
}

static int ksyms_rq_qopen(queue_t *q)
{
	struct ksyms_emit e = { .q = q, .cur = NULL };
	ksym_for_each(ksyms_row, &e);
	if (e.cur) {
		if (e.cur->b_wptr > e.cur->b_rptr)
			putnext(q, e.cur);
		else
			freemsg(e.cur);
	}
	mblk_t *hup = allocb(1, 0);
	if (hup) {
		hup->b_datap->db_type = M_HANGUP;
		putnext(q, hup);
	}
	return 0;
}

static int ksyms_rq_putp(queue_t *q, mblk_t *mp)
{
	return putnext(q, mp);
}

static int ksyms_wq_putp(queue_t *q, mblk_t *mp)
{
	(void)q;
	freemsg(mp);	/* read-only device */
	return 0;
}

static struct module_info ksyms_minfo = {
	.mi_idnum  = 202,
	.mi_idname = "ksyms",
	.mi_minpsz = 0,
	.mi_maxpsz = 4096,
	.mi_hiwat  = 16384,
	.mi_lowat  = 8192,
};

static struct qinit ksyms_rinit = {
	.qi_putp   = ksyms_rq_putp,
	.qi_qopen  = ksyms_rq_qopen,
	.qi_minfo  = &ksyms_minfo,
};
static struct qinit ksyms_winit = {
	.qi_putp   = ksyms_wq_putp,
	.qi_minfo  = &ksyms_minfo,
};

static struct streamtab ksyms_streamtab = {
	.st_rdinit = &ksyms_rinit,
	.st_wrinit = &ksyms_winit,
};

static struct streamtab klog_streamtab = {
	.st_rdinit = &klog_rinit,
	.st_wrinit = &klog_winit,
};

/* ---- Boot-time registration ------------------------------------------ */

/* Defined in uts/virt/fbcon.c; not present on ARMv7 (no framebuffer yet).
 * Conditional on __aarch64__ so the ARMv7 build links cleanly. */
#ifdef __aarch64__
extern struct streamtab fbcon_streamtab;
#endif

/* ---- In-kernel stream build/destroy used by selftest + future
 *      built-in mux drivers (IP, etc.) that need to construct lower
 *      streams without going through sys_open. */

struct stdata *stream_build_kernel(struct streamtab *drv_st,
                                    const char *name, unsigned minor)
{
	return stream_build(drv_st, name, minor);
}

int stream_push_kernel(struct stdata *sd, const char *modname)
{
	if (!sd) return -1;
	return do_ipush(sd, modname);
}

void stream_destroy_kernel(struct stdata *sd)
{
	/* The same way as the close of a file's stream: the pushed modules
	 * (the icmp selftest pushes "icmp" on an ip_streamtab stream) get
	 * their close routine, so per-instance state like IP's upper
	 * bindings does not stay behind. */
	if (sd)
		stream_destroy(sd);
}

/* ---- mux_demo driver: a tiny upper-side multiplexor for mux_selftest.
 *
 * Lives only to prove I_LINK actually wires the queue chain end-to-end.
 * Recognises M_IOCTL{I_LINK} in its wput, records the linkblk's l_qbot
 * in per-instance state, and forwards M_DATA going down to the linked
 * lower stream's top via putnext.  On the read side it just forwards
 * up to the stream head; the rewired chain from the lower driver lands
 * us there.
 */

struct mux_demo_state {
	queue_t *lower_wq;	/* l_qbot from linkblk */
	int      linked;
	int      muxid;
};

static int mux_demo_open(queue_t *q)
{
	struct mux_demo_state *s = kmalloc(sizeof(*s));
	if (!s) return -1;
	kmemset(s, 0, sizeof(*s));
	q->q_ptr           = s;
	OTHERQ(q)->q_ptr   = s;	/* mirror so wq can see it too */
	return 0;
}

static int mux_demo_close(queue_t *q)
{
	struct mux_demo_state *s = q->q_ptr;
	if (s) {
		q->q_ptr = NULL;
		OTHERQ(q)->q_ptr = NULL;
		kfree(s);
	}
	return 0;
}

static int mux_demo_wq_putp(queue_t *q, mblk_t *mp)
{
	struct mux_demo_state *s = q->q_ptr;
	if (!mp) return 0;

	if (mp->b_datap->db_type == M_IOCTL) {
		struct iocblk *ic = (struct iocblk *)mp->b_rptr;
		if ((ic->ic_cmd == I_LINK || ic->ic_cmd == I_UNLINK)
		    && mp->b_cont) {
			struct linkblk *lk =
			    (struct linkblk *)mp->b_cont->b_rptr;
			if (ic->ic_cmd == I_LINK) {
				if (s) {
					s->lower_wq = lk->l_qbot;
					s->muxid    = lk->l_index;
					s->linked   = 1;
				}
			} else {	/* I_UNLINK */
				if (s) {
					s->lower_wq = NULL;
					s->muxid    = 0;
					s->linked   = 0;
				}
			}
			ic->ic_error = 0;
			mp->b_datap->db_type = M_IOCACK;
			putnext(OTHERQ(q), mp);
			return 0;
		}
		/* Unknown ioctl. */
		struct iocblk *icn = (struct iocblk *)mp->b_rptr;
		icn->ic_error = -1;
		mp->b_datap->db_type = M_IOCNAK;
		putnext(OTHERQ(q), mp);
		return 0;
	}

	if (mp->b_datap->db_type == M_DATA && s && s->linked && s->lower_wq) {
		/* Forward into the linked lower stream at its top. */
		return putnext(s->lower_wq, mp);
	}
	freemsg(mp);
	return 0;
}

static int mux_demo_rq_putp(queue_t *q, mblk_t *mp)
{
	/* Rewired lower stream is sending data up to us; pass straight
	 * to the stream head. */
	return putnext(q, mp);
}

static struct module_info mux_demo_minfo = {
	.mi_idnum  = 500,
	.mi_idname = "mux_demo",
	.mi_minpsz = 0,
	.mi_maxpsz = 4096,
	.mi_hiwat  = 16384,
	.mi_lowat  = 8192,
};

static struct qinit mux_demo_rinit = {
	.qi_putp  = mux_demo_rq_putp,
	.qi_qopen = mux_demo_open,
	.qi_qclose= mux_demo_close,
	.qi_minfo = &mux_demo_minfo,
};
static struct qinit mux_demo_winit = {
	.qi_putp  = mux_demo_wq_putp,
	.qi_minfo = &mux_demo_minfo,
};
static struct streamtab mux_demo_streamtab = {
	.st_rdinit = &mux_demo_rinit,
	.st_wrinit = &mux_demo_winit,
};

/* ---- mux_selftest: end-to-end I_LINK round trip ---------------------- */
/*
 *   user (write side) --> mux_demo head/wq
 *                         |
 *                         v  (mux_demo wq forwards M_DATA to lk->l_qbot)
 *                       loop head/wq
 *                         |
 *                         v
 *                       loop driver wq (echoes via putnext(OTHERQ(q), mp))
 *                         |
 *                         v  (loop drv_rq->q_next was rewired by I_LINK
 *                             from loop_head_rq to mux_demo drv_rq)
 *                       mux_demo drv_rq
 *                         |
 *                         v  (mux_demo rq forwards UP to its head)
 *                       mux_demo head/rq <-- user reads here
 */
void mux_selftest(void)
{
	struct stdata *upper = stream_build_kernel(&mux_demo_streamtab,
	                                            "mux_demo_test", 0);
	struct stdata *lower = stream_build_kernel(&loop_streamtab,
	                                            "loop_test", 0);
	int ok = 1;

	if (!upper || !lower) {
		kprintf("mux: SELFTEST FAIL build\n");
		ok = 0;
		goto out;
	}

	long muxid = stream_ilink(upper, lower);
	if (muxid <= 0) {
		kprintf("mux: SELFTEST FAIL ilink rc=%ld\n", muxid);
		ok = 0;
		goto out;
	}

	/* Send M_DATA "K" down upper.  Round-trip: mux_demo.wput -> loop
	 * via lk->l_qbot -> loop.wput echoes via OTHERQ -> rewired up
	 * to mux_demo.drv_rq -> head_rq queued. */
	mblk_t *mp = allocb(1, 0);
	if (!mp) { ok = 0; goto out; }
	*mp->b_wptr++ = 'K';
	putnext(upper->sd_wq, mp);

	mblk_t *got = getq(upper->sd_rq);
	if (!got) {
		kprintf("mux: SELFTEST FAIL no echo back\n");
		ok = 0;
	} else if ((got->b_wptr - got->b_rptr) != 1 || got->b_rptr[0] != 'K') {
		kprintf("mux: SELFTEST FAIL bad payload\n");
		ok = 0;
		freemsg(got);
	} else {
		freemsg(got);
	}

	if (ok && stream_iunlink(upper, (int)muxid) != 0) {
		kprintf("mux: SELFTEST FAIL iunlink\n");
		ok = 0;
	}

out:
	if (ok) kprintf("mux: selftest PASS\n");
	if (upper) stream_destroy_kernel(upper);
	if (lower) stream_destroy_kernel(lower);
}

void streams_head_init(void)
{
	/* Bring up the slab caches for messages, queues and stream heads.
	 * Must run before any allocb() call, which means before any stream
	 * is opened. */
	streams_init();
	kmem_cache_init(&stream_head_cache, "stream_head", sizeof(struct stdata));

	/* The by-name registry stays -- it backs I_PUSH module lookup,
	 * which is name-keyed in SVR4.  Modules with no chrdev (upper,
	 * delay) live here only. */
	streams_register("loop",    &loop_streamtab);
	streams_register("null",    &null_streamtab);
	streams_register("console", &console_streamtab);
	streams_register("klog",    &klog_streamtab);
	streams_register("upper",   &upper_streamtab);
	streams_register("delay",   &delay_streamtab);
#ifdef __aarch64__
	streams_register("fbcon",   &fbcon_streamtab);
#endif

	/* SVR4 line discipline -- registers "ldterm" so a tty stream
	 * can do I_PUSH "ldterm" and get cooked-mode + termios. */
	ldterm_init();

	/* SVR4 cdevsw: each openable STREAMS driver claims a major
	 * number.  Modules (upper, delay) are pushed onto an already-
	 * open stream and don't need a major; we register them here
	 * anyway, but there are no nodes for them in /dev. */
	/* The clone driver's slot exists so vfs_mknod_chrdev accepts
	 * clone nodes; its streamtab is never opened -- stream_open
	 * resolves the target major before touching it.  null's table
	 * is the placeholder.
	 *
	 * The last word says whether the driver takes clone opens
	 * (ADR-0018).  loop, klog and ksyms give every open a stream of
	 * its own; null, the console and the frame buffer are one device
	 * each, and a clone file for them is refused at the open. */
	cdev_register(CDEV_MAJ_CLONE,   "clone",   &null_streamtab,    0);
	cdev_register(CDEV_MAJ_LOOP,    "loop",    &loop_streamtab,    CDEV_CLONE);
	cdev_register(CDEV_MAJ_NULL,    "null",    &null_streamtab,    0);
	cdev_register(CDEV_MAJ_CONSOLE, "console", &console_streamtab, 0);
	cdev_register(CDEV_MAJ_KLOG,    "klog",    &klog_streamtab,    CDEV_CLONE);
	cdev_register(CDEV_MAJ_KSYMS,   "ksyms",   &ksyms_streamtab,   CDEV_CLONE);
	cdev_register(CDEV_MAJ_UPPER,   "upper",   &upper_streamtab,   0);
	cdev_register(CDEV_MAJ_DELAY,   "delay",   &delay_streamtab,   0);
#ifdef __aarch64__
	cdev_register(CDEV_MAJ_FBCON,   "fbcon",   &fbcon_streamtab,   0);
#endif

	/* Publish under /dev with their dev_t.  The VFS open path
	 * looks up cdevsw[MAJOR(rdev)] to find the streamtab; the
	 * inode no longer holds the driver pointer directly. */
	struct dentry *dev = vfs_mkdevdir();
	vfs_mknod_chrdev(dev, "loop",    MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_LOOP));
	vfs_mknod_chrdev(dev, "null",    MKDEV(CDEV_MAJ_NULL,    0));
	vfs_mknod_chrdev(dev, "console", MKDEV(CDEV_MAJ_CONSOLE, 0));
	vfs_mknod_chrdev(dev, "klog",    MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_KLOG));
	vfs_mknod_chrdev(dev, "ksyms",   MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_KSYMS));
#ifdef __aarch64__
	vfs_mknod_chrdev(dev, "fbcon",   MKDEV(CDEV_MAJ_FBCON,   0));
#endif

	/* Phase 3 virtual-console TTYs.  tty_init registers the cdev
	 * + streamtab; the /dev nodes go here so /dev lookup stays in
	 * one place. */
	tty_init();
	vfs_mknod_chrdev(dev, "tty0", MKDEV(CDEV_MAJ_TTY, 0));
	vfs_mknod_chrdev(dev, "tty1", MKDEV(CDEV_MAJ_TTY, 1));
	vfs_mknod_chrdev(dev, "tty2", MKDEV(CDEV_MAJ_TTY, 2));
	vfs_mknod_chrdev(dev, "tty3", MKDEV(CDEV_MAJ_TTY, 3));
	/* tty4..tty7: the remote consoles.  No keyboard switcher routes
	 * to them (Ctrl-X N is clamped to NTTY_VISIBLE), and uart_rx_main
	 * never feeds them; they are owned by telnetd, which installs an
	 * output_hook + tty_remote_feed_byte's bytes from the TCP
	 * peer to drive a per-connection user-mode shell. */
	vfs_mknod_chrdev(dev, "tty4", MKDEV(CDEV_MAJ_TTY, 4));
	vfs_mknod_chrdev(dev, "tty5", MKDEV(CDEV_MAJ_TTY, 5));
	vfs_mknod_chrdev(dev, "tty6", MKDEV(CDEV_MAJ_TTY, 6));
	vfs_mknod_chrdev(dev, "tty7", MKDEV(CDEV_MAJ_TTY, 7));

	/* Networking: register the icmp + udp STREAMS modules (so
	 * I_PUSH "icmp" / "udp" and the corresponding /dev autopush
	 * above can find them) and publish their /dev inodes.
	 * ip_init() itself runs later from main.c -- it does the
	 * I_LINK loop which needs curthread (post sched_init).
	 *
	 * /dev/icmp and /dev/udp both map to ip_streamtab (registered
	 * by their module_init helpers); stream_open autopushes the
	 * matching module on open. */
	icmp_module_init();
	udp_module_init();
	tcp_module_init();
	/* pktfilter is a pure I_PUSH'able demo filter -- no cdev, no
	 * autopush.  Users opt in by issuing ioctl(fd, I_PUSH,
	 * "pktfilter") on an open /dev/udp (or any TPI stream). */
	pktfilter_module_init();
	/* slip is the framing layer that bridges the mini-UART byte
	 * stream to IP.  slip_init (in main.c, after ip_init) builds
	 * the actual stream and I_LINKs it under IP. */
	slip_module_init();
	/* model is what a program may say to a machine that computes the
	 * language model.  stream_open pushes it on /dev/model, which the
	 * machine's driver makes when it finds its device (ADR-0019). */
	model_module_init();
	/* Clone nodes (SVR4 clone(7)): minor = target major; every
	 * open mints a fresh stream + minor on the target driver. */
	vfs_mknod_chrdev(dev, "icmp", MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_ICMP));
	vfs_mknod_chrdev(dev, "udp",  MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_UDP));
	vfs_mknod_chrdev(dev, "tcp",  MKDEV(CDEV_MAJ_CLONE, CDEV_MAJ_TCP));

	kprintf("stream_head: registered modules:");
	for (struct stmod_entry *e = registry; e; e = e->next)
		kprintf(" %s", e->name);
	kprintf("\n");
}
