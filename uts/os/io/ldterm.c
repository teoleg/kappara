/*
 * uts/os/io/ldterm.c -- SVR4 line discipline (ldterm STREAMS module)
 *
 * Pushed onto a tty stream stack via I_PUSH "ldterm".  Below the
 * stream head, above the tty driver.  Handles the four pieces of
 * "cooked mode" the SVR4 tty subsystem leaves to a module instead
 * of baking into the head or driver:
 *
 *   - Input signal generation (ISIG): map VINTR / VQUIT / VSUSP
 *     to SIGINT / SIGQUIT / SIGTSTP and consume the byte (don't
 *     pass it upstream).
 *   - Canonical input (ICANON): buffer bytes into a per-instance
 *     line buffer until VEOL/NL/VEOF; deliver a whole line as one
 *     mblk.  Within the buffer, VERASE drops the last char and
 *     VKILL drops the whole line.
 *   - Echo (ECHO/ECHOE/ECHOK): write each accepted byte back DOWN
 *     to the driver so the user sees what they typed.  VERASE
 *     does the classic BS-SP-BS dance.
 *   - Output processing (OPOST/ONLCR): on the way down, map NL ->
 *     CR-LF so user programs that emit Unix newlines get DOS-style
 *     line endings on the tty.
 *
 * Per-instance state (struct ldterm) lives in q_ptr of both the
 * read and write queues of the pair.  Allocated
 * at qi_qopen time, freed at qi_qclose.
 *
 * What's NOT here yet:
 *   - VMIN / VTIME (non-canonical mode timeouts).
 *   - IXON / IXOFF flow control.
 * A program in the background is stopped before it gets here: tty_access
 * in tty.c, which the stream head calls.
 */

#include <stdint.h>

#include "kappara/core/kmem.h"
#include "kappara/core/printk.h"
#include "kappara/proc/sched.h"
#include "kappara/proc/signal.h"
#include "kappara/io/streams.h"
#include "kappara/io/stream_head.h"
#include "kappara/core/string.h"
#include "kappara/io/termios.h"
#include "kappara/io/tty.h"

/* ---- per-instance state -------------------------------------------------- */

#define LDTERM_LINEBUF_MAX	512

struct ldterm {
	struct termios termios;
	char canon_buf[LDTERM_LINEBUF_MAX];
	int  canon_len;
};

static void ldterm_set_default_termios(struct termios *t)
{
	kmemset(t, 0, sizeof(*t));
	t->c_iflag = BRKINT | ICRNL;
	t->c_oflag = OPOST  | ONLCR;
	t->c_cflag = CS8    | CREAD | CLOCAL;
	/* Default to RAW + ISIG: signals on Ctrl-C / Ctrl-\, but no
	 * line buffering, no echo.  The kappara shell does its own
	 * per-byte read + arrow-key handling + echo, so canonical
	 * mode would double-cook.  The shell turns on ICANON+ECHO
	 * while a program runs: tty_for_program() in user/init.c. */
	t->c_lflag = ISIG;
	t->c_cc[VINTR]  = CTRL('C');	/* 0x03 -- ^C SIGINT  */
	t->c_cc[VQUIT]  = CTRL('\\');	/* 0x1c -- ^\ SIGQUIT */
	t->c_cc[VERASE] = 0x7f;		/* DEL (a.k.a. ^?)    */
	t->c_cc[VKILL]  = CTRL('U');	/* 0x15 -- ^U         */
	t->c_cc[VEOF]   = CTRL('D');	/* 0x04 -- ^D EOF     */
	t->c_cc[VEOL]   = 0;		/* unset              */
	t->c_cc[VSUSP]  = CTRL('Z');	/* 0x1a -- ^Z SIGTSTP */
}

/* ---- helpers ------------------------------------------------------------- */

/* Append one byte to a freshly-allocb'd mblk and send it DOWN the
 * stream (towards the driver) via the WRITE queue.  Used by echo
 * and by the OPOST output path. */
static void ldterm_putdown_byte(queue_t *rq, uint8_t b)
{
	queue_t *wq = WR(rq);
	mblk_t *mp = allocb(1, 0);
	if (!mp) return;
	*mp->b_wptr++ = b;
	/* The "down" direction from the read side's perspective is
	 * the write-side queue's NEXT.  wq->q_next points at the
	 * driver (or another module below).  putnext on wq lands us
	 * one step downstream. */
	if (wq->q_next)
		putnext(wq, mp);
	else
		freemsg(mp);
}

static void ldterm_echo(queue_t *rq, struct ldterm *ld, uint8_t b)
{
	if ((ld->termios.c_lflag & (ECHO | EXTPROC)) != ECHO)
		return;
	/* ECHOCTL would render control chars as "^X"; we keep it
	 * simple -- the common case is just NL and printable bytes. */
	if (b == '\n' && (ld->termios.c_oflag & ONLCR)) {
		/* When ONLCR fires on the write side it adds the CR;
		 * but the echo of a literal NL goes through THIS path,
		 * not OPOST -- so we put the CR first here too.  ECHONL
		 * would force echo even when ECHO is off; we don't
		 * model it. */
		ldterm_putdown_byte(rq, '\r');
	}
	ldterm_putdown_byte(rq, b);
}

static void ldterm_echo_erase(queue_t *rq, struct ldterm *ld)
{
	if ((ld->termios.c_lflag & (ECHO | EXTPROC)) != ECHO)
		return;
	if (ld->termios.c_lflag & ECHOE) {
		/* Visually erase: backspace, space (overwrites the
		 * char), backspace. */
		ldterm_putdown_byte(rq, '\b');
		ldterm_putdown_byte(rq, ' ');
		ldterm_putdown_byte(rq, '\b');
	} else {
		ldterm_putdown_byte(rq, '\b');
	}
}

/* Send the current canon_buf upstream as one mblk + reset.
 * include_terminator controls whether the line-terminator
 * (typically NL) is appended; VEOF on an empty buffer should
 * deliver zero bytes (the "EOF mblk"). */
static void ldterm_deliver_line(queue_t *rq, struct ldterm *ld,
				int append_terminator)
{
	int total = ld->canon_len + (append_terminator ? 1 : 0);
	mblk_t *mp = allocb(total > 0 ? (size_t)total : 1, 0);
	if (!mp) {
		ld->canon_len = 0;
		return;
	}
	for (int i = 0; i < ld->canon_len; i++)
		*mp->b_wptr++ = (uint8_t)ld->canon_buf[i];
	if (append_terminator)
		*mp->b_wptr++ = '\n';
	ld->canon_len = 0;
	putnext(rq, mp);
}

static void ldterm_signal_reader(queue_t *rq, struct ldterm *ld, uint8_t key, unsigned sig)
{
	/* What was typed of a line is gone, unless NOFLSH.  Where keys are
	 * shown, this one is too, as ^C.  System V Release 4 does it with
	 * ECHOCTL and leaves the cursor there; here the next output, of the
	 * program or the shell, begins on a line of its own. */
	if (!(ld->termios.c_lflag & NOFLSH))
		ld->canon_len = 0;
	ldterm_echo(rq, ld, '^');
	ldterm_echo(rq, ld, key ^ 0x40);
	ldterm_echo(rq, ld, '\n');

	/* SVR4: signal goes to the controlling tty's foreground
	 * process group.  Phase 5 wires it via tty_signal_fg_pgrp,
	 * which itself falls back to sd_last_reader when no fg_pgrp
	 * has been set (the pre-session-model behaviour kept around
	 * so the existing shell still receives Ctrl-C before user
	 * code calls tcsetpgrp).
	 *
	 * ldterm assumes its stream's sd_minor is a tty minor since
	 * the only auto-push path puts it on /dev/tty<N>.  If
	 * someone hand-pushes ldterm onto /dev/loop or similar,
	 * tty_signal_fg_pgrp() with the unrelated minor would
	 * misroute -- not worth a guard for since that pattern
	 * never occurs in practice. */
	queue_t *up = rq->q_next;
	if (!up || !up->q_ptr) return;
	struct stdata *sd = (struct stdata *)up->q_ptr;
	tty_signal_fg_pgrp((int)sd->sd_minor, sig);
}

/* ---- read side: bytes from driver coming UP ------------------------------ */

static int ldterm_rq_putp(queue_t *q, mblk_t *mp)
{
	struct ldterm *ld = q->q_ptr;
	if (!ld) {
		/* Pre-qopen mblks shouldn't happen, but if they do, just
		 * pass them through to the head. */
		putnext(q, mp);
		return 0;
	}

	if (mp->b_datap->db_type == M_CTL && mp->b_wptr - mp->b_rptr == 2
	    && mp->b_rptr[0] == TTY_CTL_EXTPROC) {
		if (mp->b_rptr[1]) ld->termios.c_lflag |= EXTPROC;
		else               ld->termios.c_lflag &= ~(uint32_t)EXTPROC;
		freemsg(mp);
		return 0;
	}

	if (mp->b_datap->db_type == M_FLUSH && (*mp->b_rptr & FLUSHR))
		ld->canon_len = 0;

	/* Non-M_DATA control messages (M_HANGUP, M_FLUSH, ...) are
	 * forwarded unchanged.  Only M_DATA is cooked. */
	if (mp->b_datap->db_type != M_DATA) {
		putnext(q, mp);
		return 0;
	}

	int iflag = ld->termios.c_iflag;
	int lflag = ld->termios.c_lflag;

	while (mp->b_rptr < mp->b_wptr) {
		uint8_t b = *mp->b_rptr++;

		/* ICRNL / INLCR / IGNCR -- CR/NL massaging on input. */
		if (b == '\r') {
			if (iflag & IGNCR)         continue;
			if (iflag & ICRNL)         b = '\n';
		} else if (b == '\n' && (iflag & INLCR)) {
			b = '\r';
		}

		/* ISIG: VINTR / VQUIT / VSUSP generate signals and consume
		 * the byte.  Do this BEFORE ICANON so they fire even when
		 * the line buffer has pending data. */
		if ((lflag & ISIG) && b) {
			const uint8_t *cc = ld->termios.c_cc;
			unsigned sig = b == cc[VINTR] ? SIGINT  :
				       b == cc[VQUIT] ? SIGQUIT :
				       b == cc[VSUSP] ? SIGTSTP : 0;
			if (sig) {
				ldterm_signal_reader(q, ld, b, sig);
				continue;
			}
		}

		if (!(lflag & ICANON)) {
			/* Raw mode: echo if enabled, deliver one byte at
			 * a time straight up.  No buffering, no line
			 * editing. */
			if (lflag & ECHO) ldterm_echo(q, ld, b);
			mblk_t *up = allocb(1, 0);
			if (up) {
				*up->b_wptr++ = b;
				putnext(q, up);
			}
			continue;
		}

		/* ---- canonical mode ---- */

		if (b == ld->termios.c_cc[VERASE]) {
			if (ld->canon_len > 0) {
				ld->canon_len--;
				ldterm_echo_erase(q, ld);
			}
			continue;
		}
		if (b == ld->termios.c_cc[VKILL]) {
			while (ld->canon_len > 0) {
				ld->canon_len--;
				ldterm_echo_erase(q, ld);
			}
			if (lflag & ECHOK) ldterm_echo(q, ld, '\n');
			continue;
		}
		if (b == ld->termios.c_cc[VEOF]) {
			/* VEOF: deliver whatever is buffered immediately
			 * (no terminator); on an empty buffer this is a
			 * 0-byte mblk = EOF marker for the reader. */
			ldterm_deliver_line(q, ld, 0);
			continue;
		}
		if (b == '\n' ||
		    (ld->termios.c_cc[VEOL] != 0 &&
		     b == ld->termios.c_cc[VEOL])) {
			ldterm_echo(q, ld, b);
			ldterm_deliver_line(q, ld, 1);
			continue;
		}

		/* Plain byte -- echo + append to line buf.  If the buffer
		 * is full, silently drop (real ldterm beeps; we don't have
		 * a BEL output path yet). */
		ldterm_echo(q, ld, b);
		if (ld->canon_len < LDTERM_LINEBUF_MAX)
			ld->canon_buf[ld->canon_len++] = (char)b;
	}

	freemsg(mp);
	return 0;
}

/* ---- M_IOCTL: TCGETA / TCSETA / TCFLSH ---------------------------------- */

/* Return an ACK to the head with optional payload data in b_cont.
 * Walks the splice in reverse: we own the original M_IOCTL mblk, so
 * we replace its b_cont with our response payload (freeing whatever
 * the caller put there), flip db_type, and putnext upstream via the
 * read-side queue. */
static void ldterm_ioc_ack(queue_t *wq, mblk_t *mp, int err,
                           const void *data, int len)
{
	mp->b_datap->db_type = err ? M_IOCNAK : M_IOCACK;
	struct iocblk *ic = (struct iocblk *)mp->b_rptr;
	ic->ic_error = err;
	ic->ic_count = len;

	if (mp->b_cont) {
		freemsg(mp->b_cont);
		mp->b_cont = NULL;
	}
	if (len > 0 && data) {
		mblk_t *rd = allocb((size_t)len, 0);
		if (rd) {
			kmemcpy(rd->b_wptr, data, (size_t)len);
			rd->b_wptr += len;
			mp->b_cont = rd;
		}
	}

	/* Send back UP via the read-side queue paired with this wq. */
	putnext(RD(wq), mp);
}

static int ldterm_handle_ioctl(queue_t *q, struct ldterm *ld, mblk_t *mp)
{
	if ((size_t)(mp->b_wptr - mp->b_rptr) < sizeof(struct iocblk)) {
		ldterm_ioc_ack(q, mp, -1, NULL, 0);
		return 1;
	}
	struct iocblk *ic = (struct iocblk *)mp->b_rptr;
	switch (ic->ic_cmd) {
	case TCGETA:
		/* Copy our current termios into the response payload. */
		ldterm_ioc_ack(q, mp, 0, &ld->termios, sizeof(ld->termios));
		return 1;
	case TCSETA:
	case TCSETAW:
	case TCSETAF:
		if (mp->b_cont
		    && (size_t)(mp->b_cont->b_wptr - mp->b_cont->b_rptr)
		           >= sizeof(struct termios)) {
			/* EXTPROC belongs to the driver, not to programs. */
			uint32_t ext = ld->termios.c_lflag & EXTPROC;
			kmemcpy(&ld->termios, mp->b_cont->b_rptr,
			        sizeof(ld->termios));
			ld->termios.c_lflag &= ~(uint32_t)EXTPROC;
			ld->termios.c_lflag |= ext;
			/* Leaving canonical mode: a line that was begun goes
			 * up as it is, so that no key gets lost. */
			if (!(ld->termios.c_lflag & ICANON) && ld->canon_len > 0)
				ldterm_deliver_line(RD(q), ld, 0);
			ldterm_ioc_ack(q, mp, 0, NULL, 0);
		} else {
			ldterm_ioc_ack(q, mp, -1, NULL, 0);
		}
		return 1;
	case TCFLSH:
		/* No queue depth to flush at the ldterm level today --
		 * the canon line buffer gets a courtesy reset though. */
		ld->canon_len = 0;
		ldterm_ioc_ack(q, mp, 0, NULL, 0);
		return 1;
	default:
		/* Unknown command -- pass through downstream so the
		 * driver gets a shot.  If nothing handles it, the
		 * driver should NAK; for now we NAK at the bottom. */
		return 0;
	}
}

/* ---- write side: bytes from head going DOWN ----------------------------- */

static int ldterm_wq_putp(queue_t *q, mblk_t *mp)
{
	struct ldterm *ld = q->q_ptr;
	if (ld && mp->b_datap->db_type == M_IOCTL) {
		if (ldterm_handle_ioctl(q, ld, mp))
			return 0;
		/* Fall through: not ours, push it down. */
	}
	if (!ld || mp->b_datap->db_type != M_DATA) {
		putnext(q, mp);
		return 0;
	}

	if (!(ld->termios.c_oflag & OPOST)) {
		/* No output processing -- pass through. */
		putnext(q, mp);
		return 0;
	}

	/* OPOST: walk the mblk, expand NL -> CR-LF when ONLCR is set,
	 * map CR -> NL when OCRNL is set.  Build a new mblk so we
	 * don't have to grow the original in place.  This is the
	 * straight-line implementation; a production ldterm would
	 * avoid the copy when no translation is needed. */
	size_t need = 0;
	for (uint8_t *p = mp->b_rptr; p < mp->b_wptr; p++) {
		if (*p == '\n' && (ld->termios.c_oflag & ONLCR))
			need += 2;
		else
			need += 1;
	}
	mblk_t *out = allocb(need ? need : 1, 0);
	if (!out) {
		freemsg(mp);
		return 0;
	}
	for (uint8_t *p = mp->b_rptr; p < mp->b_wptr; p++) {
		uint8_t b = *p;
		if (b == '\n' && (ld->termios.c_oflag & ONLCR)) {
			*out->b_wptr++ = '\r';
			*out->b_wptr++ = '\n';
		} else if (b == '\r' && (ld->termios.c_oflag & OCRNL)) {
			*out->b_wptr++ = '\n';
		} else {
			*out->b_wptr++ = b;
		}
	}
	freemsg(mp);
	putnext(q, out);
	return 0;
}

/* ---- qopen / qclose ----------------------------------------------------- */

static int ldterm_qopen(queue_t *q)
{
	struct ldterm *ld = kmalloc(sizeof(*ld));
	if (!ld) {
		kprintf("ldterm: kmalloc failed at qopen\n");
		return -1;
	}
	kmemset(ld, 0, sizeof(*ld));
	ldterm_set_default_termios(&ld->termios);
	q->q_ptr = ld;
	WR(q)->q_ptr = ld;
	return 0;
}

static int ldterm_qclose(queue_t *q)
{
	if (q->q_ptr) {
		kfree(q->q_ptr);
		q->q_ptr = 0;
		WR(q)->q_ptr = 0;
	}
	return 0;
}

/* ---- registration ------------------------------------------------------- */

static struct module_info ldterm_minfo = {
	.mi_idnum  = 200,
	.mi_idname = "ldterm",
	.mi_minpsz = 0,
	.mi_maxpsz = 4096,
	.mi_hiwat  = 16384,
	.mi_lowat  = 8192,
};

static struct qinit ldterm_rinit = {
	.qi_putp   = ldterm_rq_putp,
	.qi_qopen  = ldterm_qopen,
	.qi_qclose = ldterm_qclose,
	.qi_minfo  = &ldterm_minfo,
};

static struct qinit ldterm_winit = {
	.qi_putp  = ldterm_wq_putp,
	.qi_minfo = &ldterm_minfo,
};

static struct streamtab ldterm_streamtab = {
	.st_rdinit = &ldterm_rinit,
	.st_wrinit = &ldterm_winit,
};

void ldterm_init(void)
{
	streams_register("ldterm", &ldterm_streamtab);
}

/* ---- self-test --------------------------------------------------------- */

/* Static accumulator -- bytes the synthetic "head" / "driver" see
 * during the selftest land here so we can assert on them without
 * round-tripping through real mblks.  Cleared between cases. */
struct ldterm_st_sink {
	uint8_t buf[256];
	int     len;
};
static struct ldterm_st_sink ldterm_st_up_sink;   /* what the head saw */
static struct ldterm_st_sink ldterm_st_down_sink; /* what the driver saw */

static int ldterm_st_putp_up(queue_t *q, mblk_t *mp)
{
	(void)q;
	for (uint8_t *p = mp->b_rptr; p < mp->b_wptr; p++)
		if (ldterm_st_up_sink.len < (int)sizeof(ldterm_st_up_sink.buf))
			ldterm_st_up_sink.buf[ldterm_st_up_sink.len++] = *p;
	freemsg(mp);
	return 0;
}

static int ldterm_st_putp_down(queue_t *q, mblk_t *mp)
{
	(void)q;
	for (uint8_t *p = mp->b_rptr; p < mp->b_wptr; p++)
		if (ldterm_st_down_sink.len < (int)sizeof(ldterm_st_down_sink.buf))
			ldterm_st_down_sink.buf[ldterm_st_down_sink.len++] = *p;
	freemsg(mp);
	return 0;
}

static struct module_info st_dummy_minfo = {
	.mi_idnum = 999, .mi_idname = "ldterm_st",
	.mi_minpsz = 0, .mi_maxpsz = 4096,
	.mi_hiwat = 16384, .mi_lowat = 8192,
};

static struct qinit st_up_qinit_r = {
	.qi_putp = ldterm_st_putp_up, .qi_minfo = &st_dummy_minfo,
};
static struct qinit st_up_qinit_w = {
	.qi_putp = ldterm_st_putp_up, .qi_minfo = &st_dummy_minfo,
};
static struct qinit st_down_qinit_r = {
	.qi_putp = ldterm_st_putp_down, .qi_minfo = &st_dummy_minfo,
};
static struct qinit st_down_qinit_w = {
	.qi_putp = ldterm_st_putp_down, .qi_minfo = &st_dummy_minfo,
};

/* Feed `bytes` into the read side via an mblk; the result goes UP into
 * up_sink (deliver_line, raw passthrough) or DOWN into down_sink
 * (echo, OPOST). */
static void ldterm_st_feed(queue_t *ldterm_rq, const char *bytes, int n)
{
	mblk_t *mp = allocb((size_t)n, 0);
	if (!mp) return;
	for (int i = 0; i < n; i++) *mp->b_wptr++ = (uint8_t)bytes[i];
	ldterm_rq_putp(ldterm_rq, mp);
}

void ldterm_selftest(void)
{
	/* Build a tiny stream: synthetic head (up) --- ldterm --- synthetic
	 * driver (down).  ldterm's rq->q_next = head's rq; ldterm's
	 * wq->q_next = driver's wq.  Each pair is two queues side by side,
	 * the read queue first, as the queue cache hands them out. */
	queue_t head_q[2], ld_q[2], drv_q[2];
	queue_t *head_rq = &head_q[0];
	queue_t *ld_rq   = &ld_q[0],  *ld_wq  = &ld_q[1];
	queue_t *drv_wq  = &drv_q[1];
	queue_init_pair(head_q, &st_up_qinit_r,   &st_up_qinit_w);
	queue_init_pair(ld_q,   &ldterm_rinit,    &ldterm_winit);
	queue_init_pair(drv_q,  &st_down_qinit_r, &st_down_qinit_w);

	/* Wire neighbours: upstream of ldterm's rq is head_rq; upstream
	 * of ldterm's wq is drv_wq (the "down" direction from head's
	 * POV is going further away from the user). */
	ld_rq->q_next = head_rq;
	ld_wq->q_next = drv_wq;

	if (ldterm_qopen(ld_rq) != 0) {
		kprintf("ldterm: SELFTEST FAIL qopen\n");
		return;
	}

	/* The selftest exercises canonical-mode behaviour; override the
	 * (now raw-by-default) termios that qopen installed. */
	{
		struct ldterm *ld = ld_rq->q_ptr;
		ld->termios.c_lflag |= ICANON | ECHO | ECHOE | ECHOK;
	}

	int ok = 1;

	/* (1) Canonical mode: type "hi\n"; head should get "hi\n",
	 *     driver should see the echo of all three bytes (h, i,
	 *     and the NL with CR before it). */
	ldterm_st_up_sink.len = 0;
	ldterm_st_down_sink.len = 0;
	ldterm_st_feed(ld_rq, "hi\n", 3);
	if (ldterm_st_up_sink.len != 3
	    || ldterm_st_up_sink.buf[0] != 'h'
	    || ldterm_st_up_sink.buf[1] != 'i'
	    || ldterm_st_up_sink.buf[2] != '\n') {
		kprintf("ldterm: SELFTEST FAIL canon-line len=%d\n",
			ldterm_st_up_sink.len);
		ok = 0;
	}
	/* Echo: h, i, \r, \n (ECHO + ONLCR-on-echo). */
	if (ldterm_st_down_sink.len != 4
	    || ldterm_st_down_sink.buf[0] != 'h'
	    || ldterm_st_down_sink.buf[1] != 'i'
	    || ldterm_st_down_sink.buf[2] != '\r'
	    || ldterm_st_down_sink.buf[3] != '\n') {
		kprintf("ldterm: SELFTEST FAIL canon-echo len=%d\n",
			ldterm_st_down_sink.len);
		ok = 0;
	}

	/* (2) Erase: type "ax", DEL, "\n" -> head gets "a\n", driver
	 *     sees echo 'a','x', then BS-SP-BS for erase, then '\r','\n'. */
	ldterm_st_up_sink.len = 0;
	ldterm_st_down_sink.len = 0;
	ldterm_st_feed(ld_rq, "ax\x7f\n", 4);
	if (ldterm_st_up_sink.len != 2
	    || ldterm_st_up_sink.buf[0] != 'a'
	    || ldterm_st_up_sink.buf[1] != '\n') {
		kprintf("ldterm: SELFTEST FAIL erase-line len=%d\n",
			ldterm_st_up_sink.len);
		ok = 0;
	}

	/* (3) VINTR (^C) in ICANON: shouldn't propagate upstream,
	 *     and shouldn't deliver the partial line (NOFLSH off). */
	ldterm_st_up_sink.len = 0;
	ldterm_st_down_sink.len = 0;
	ldterm_st_feed(ld_rq, "partial\x03", 8);
	if (ldterm_st_up_sink.len != 0) {
		kprintf("ldterm: SELFTEST FAIL intr-consumed got=%d\n",
			ldterm_st_up_sink.len);
		ok = 0;
	}

	/* (4) OPOST + ONLCR on the write side: "hi\n" -> "hi\r\n"
	 *     down to the driver. */
	ldterm_st_up_sink.len = 0;
	ldterm_st_down_sink.len = 0;
	{
		mblk_t *out = allocb(3, 0);
		*out->b_wptr++ = 'h'; *out->b_wptr++ = 'i'; *out->b_wptr++ = '\n';
		ldterm_wq_putp(ld_wq, out);
	}
	if (ldterm_st_down_sink.len != 4
	    || ldterm_st_down_sink.buf[0] != 'h'
	    || ldterm_st_down_sink.buf[1] != 'i'
	    || ldterm_st_down_sink.buf[2] != '\r'
	    || ldterm_st_down_sink.buf[3] != '\n') {
		kprintf("ldterm: SELFTEST FAIL opost len=%d\n",
			ldterm_st_down_sink.len);
		ok = 0;
	}

	ldterm_qclose(ld_rq);

	if (ok)
		kprintf("ldterm: selftest PASS\n");
}

/* ---- M_IOCTL round-trip selftest -- exercises strioctl on a real
 * open of /dev/tty0.  Runs at kmain time on main_thread (so the per-
 * thread fdt is curthread->fdt and we can issue sys_*_impl calls
 * straight through).  Verifies TCGETA returns the default termios,
 * TCSETA installs a flipped value, and a second TCGETA reads it back.
 */
#include "kappara/proc/sched.h"
#include "kappara/fs/vfs.h"

void ldterm_mioctl_selftest(void)
{
	int ok = 1;
	int fd = sys_open_impl("/dev/tty0", 0);
	if (fd < 0) {
		kprintf("ldterm-ioc: SELFTEST FAIL open(/dev/tty0)\n");
		return;
	}

	struct termios t0, t1, t2;
	long r = sys_ioctl_impl(fd, TCGETA, (long)(uintptr_t)&t0);
	if (r != 0) {
		kprintf("ldterm-ioc: SELFTEST FAIL TCGETA1 r=%ld\n", r);
		ok = 0; goto done;
	}
	/* Default termios from phase 6: c_lflag = ISIG only. */
	if ((t0.c_lflag & (ICANON | ECHO)) != 0
	    || (t0.c_lflag & ISIG) == 0) {
		kprintf("ldterm-ioc: SELFTEST FAIL TCGETA1 lflag=0x%x\n",
		        t0.c_lflag);
		ok = 0; goto done;
	}

	t1 = t0;
	t1.c_lflag |= ICANON | ECHO;
	r = sys_ioctl_impl(fd, TCSETA, (long)(uintptr_t)&t1);
	if (r != 0) {
		kprintf("ldterm-ioc: SELFTEST FAIL TCSETA r=%ld\n", r);
		ok = 0; goto done;
	}

	r = sys_ioctl_impl(fd, TCGETA, (long)(uintptr_t)&t2);
	if (r != 0) {
		kprintf("ldterm-ioc: SELFTEST FAIL TCGETA2 r=%ld\n", r);
		ok = 0; goto done;
	}
	if ((t2.c_lflag & ICANON) == 0 || (t2.c_lflag & ECHO) == 0) {
		kprintf("ldterm-ioc: SELFTEST FAIL TCGETA2 lflag=0x%x\n",
		        t2.c_lflag);
		ok = 0; goto done;
	}

	/* Restore defaults so the actual shell isn't double-cooked. */
	r = sys_ioctl_impl(fd, TCSETA, (long)(uintptr_t)&t0);
	if (r != 0) {
		kprintf("ldterm-ioc: SELFTEST FAIL TCSETA-restore r=%ld\n", r);
		ok = 0;
	}

done:
	sys_close_impl(fd);
	if (ok) kprintf("ldterm-ioc: selftest PASS\n");
}
