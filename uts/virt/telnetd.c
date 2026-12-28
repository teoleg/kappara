/*
 * uts/virt/telnetd.c -- in-kernel telnet listener bridged to tty4..tty7
 *
 * One thread accepts connections and gives each to a free session.  There is
 * a session, a thread, for each remote tty.  It
 *   1. drops an output hook on its tty -- every byte the shell writes
 *      there (its stdout) gets pushed into the TCP socket;
 *   2. spins a read loop: TCP bytes -> tty_remote_feed_byte(tty, b), so
 *      the shell sees keystrokes exactly like ldterm + the head's putq
 *      would deliver them from UART;
 *   3. on EOF / orderly close, or when the shell hangs up (exit): ends what
 *      still runs there, clears the hook, ORDRELs the TCP side.
 *
 * The user-mode shells on these ttys are some of the NTTY user-inits
 * spawned at boot.  Each blocks in sys_read until its session starts
 * pumping bytes; when that ends, the shell goes back to sleep waiting
 * for the next one.  When all are taken, a caller is told so.
 */

#include <stdint.h>

#include "kappara/core/kmem.h"
#include "kappara/core/printk.h"
#include "kappara/core/string.h"
#include "kappara/io/streams.h"
#include "kappara/io/stream_head.h"
#include "kappara/io/termios.h"
#include "kappara/io/tty.h"
#include "kappara/net/ip.h"
#include "kappara/net/tcp.h"
#include "kappara/proc/sched.h"

#define TELNET_PORT		23
#define SESSIONS		(NTTY - NTTY_VISIBLE)

static const char telnet_banner[] =
	"\r\nWelcome to kappara via telnet.  Real shell on tty0.\r\n"
	"Type a command and press Enter -- ls, cat /proc/tcp, ps, etc.  exit leaves.\r\n\r\n";
static const char telnet_full[] =
	"\r\nAll terminals of kappara for other computers are in use."
	"  Close one and try again.\r\n";

static struct session {
	int               tty;
	struct stdata    *tcp;	/* its connection; NULL: free */
	struct wait_queue called;
} sessions[SESSIONS];

/* ---- TPI helpers ------------------------------------------------ */

static int put_prim(struct stdata *sd, const void *body, unsigned blen)
{
	mblk_t *mp = allocb(blen, 0);
	if (!mp) return -1;
	mp->b_datap->db_type = M_PROTO;
	kmemcpy(mp->b_wptr, body, blen);
	mp->b_wptr += blen;
	putnext(sd->sd_wq, mp);
	return 0;
}

static mblk_t *wait_next_mblk(struct stdata *sd)
{
	unsigned long flags =
	    spin_lock_irq_save(&sd->sd_readwait.sq_lock);
	uint64_t deadline = 0;
	if (sd->sd_rd_tmo_ms) {
		uint64_t freq, now;
		__asm__ volatile ("mrs %0, cntfrq_el0" : "=r"(freq));
		__asm__ volatile ("mrs %0, cntpct_el0" : "=r"(now));
		deadline = now + (freq / 1000ULL)
		               * (uint64_t)sd->sd_rd_tmo_ms;
	}
	for (;;) {
		mblk_t *mp = getq(sd->sd_rq);
		if (mp) {
			spin_unlock_irq_restore(&sd->sd_readwait.sq_lock,
			                        flags);
			return mp;
		}
		if (sd->sd_flags & SD_EOF) {
			spin_unlock_irq_restore(&sd->sd_readwait.sq_lock,
			                        flags);
			return 0;
		}
		if (deadline) {
			/* I_SRDTMO-style bounded wait: a half-open SYN
			 * scan must not park the accept loop forever
			 * while the listen backlog fills with real
			 * clients. */
			uint64_t now;
			__asm__ volatile ("mrs %0, cntpct_el0" : "=r"(now));
			if (now >= deadline) {
				spin_unlock_irq_restore(
					&sd->sd_readwait.sq_lock, flags);
				return 0;
			}
			spin_unlock_irq_restore(&sd->sd_readwait.sq_lock,
			                        flags);
			kthread_sleep_on(&sched_tick_wq);
			flags = spin_lock_irq_save(&sd->sd_readwait.sq_lock);
		} else {
			kthread_sleep_on_locked(&sd->sd_readwait, flags);
			flags = spin_lock_irq_save(&sd->sd_readwait.sq_lock);
		}
	}
}

static int wait_prim(struct stdata *sd, uint8_t want)
{
	for (;;) {
		mblk_t *mp = wait_next_mblk(sd);
		if (!mp) return -1;
		uint8_t prim = (mp->b_wptr - mp->b_rptr) >= 1
		             ? mp->b_rptr[0] : 0;
		if (prim == want) { freemsg(mp); return 0; }
		if (prim == T_TCP_DISCON_IND) { freemsg(mp); return -1; }
		freemsg(mp);
	}
}

/* Wait for T_TCP_DATA_IND and give the whole message, however long: a line
 * can be longer than any buffer here.  Without data *why is 0 if the peer
 * ORDREL'd (graceful close), -1 if discon. */
static mblk_t *wait_data(struct stdata *sd, int *why)
{
	for (;;) {
		mblk_t *mp = wait_next_mblk(sd);
		*why = -1;
		if (!mp) return 0;
		uint8_t prim = (mp->b_wptr - mp->b_rptr) >= 1
		             ? mp->b_rptr[0] : 0;
		if (prim == T_TCP_DATA_IND && mp->b_cont) return mp;
		freemsg(mp);
		if (prim == T_TCP_ORDREL_IND) { *why = 0; return 0; }
		if (prim == T_TCP_DISCON_IND) return 0;
	}
}

static int send_data(struct stdata *sd, const char *buf, unsigned blen)
{
	mblk_t *ctl = allocb(sizeof(struct t_tcp_data_req), 0);
	if (!ctl) return -1;
	ctl->b_datap->db_type = M_PROTO;
	struct t_tcp_data_req *r = (struct t_tcp_data_req *)ctl->b_wptr;
	r->prim    = T_TCP_DATA_REQ;
	r->_pad[0] = r->_pad[1] = r->_pad[2] = 0;
	ctl->b_wptr += sizeof(*r);

	mblk_t *data = allocb(blen, 0);
	if (!data) { freemsg(ctl); return -1; }
	kmemcpy(data->b_wptr, buf, blen);
	data->b_wptr += blen;
	ctl->b_cont = data;

	putnext(sd->sd_wq, ctl);
	return 0;
}

/* ---- tty -> TCP output hook ------------------------------------ */

/* Called from tty_drv_wq_putp, in the thread of whoever writes to the tty: the
 * shell with its prompt, a program, or our own session thread with the echo of
 * ldterm.  When TCP has more than it can send, wait here, as a slow terminal
 * would make them wait: TCP breaks the connection of a sender that goes on. */
static void tty_to_tcp(int minor, const void *buf, unsigned len, void *arg)
{
	(void)minor;
	struct session *s = arg;
	struct stdata *tcp = s->tcp;
	if (!tcp || len == 0) return;
	while (tcp_kroom(tcp) < (int)len) {
		if (tcp_kroom(tcp) < 0) return;
		kthread_sleep_on(&sched_tick_wq);
		if (s->tcp != tcp) return;	/* closed in the meantime */
	}
	send_data(tcp, buf, len);
}

/* A program hangs up.  The session ends as it does when the caller closes the connection. */
static int tty_hang_up(void *arg)
{
	struct session *s = arg;
	struct t_tcp_ordrel_ind closed = { .prim = T_TCP_ORDREL_IND };
	mblk_t *mp = s->tcp ? allocb(sizeof(closed), 0) : 0;
	if (!mp) return -1;
	mp->b_datap->db_type = M_PROTO;
	kmemcpy(mp->b_wptr, &closed, sizeof(closed));
	mp->b_wptr += sizeof(closed);
	s->tcp->sd_rq->q_qinfo->qi_putp(s->tcp->sd_rq, mp);
	return 0;
}

/* ---- Telnet option negotiation (RFC 854 / 855 / 857 / 858) -------
 *
 * The Unix `telnet` client local-echoes by default; if the server
 * doesn't speak the option-negotiation handshake to claim ECHO,
 * every typed character shows twice (once from the client's local
 * echo, once from the kappara shell's ldterm ECHO).  Send the
 * standard three-message "I'll handle echo, no Go-Ahead nonsense"
 * sequence right after the banner so plain `telnet host 2323`
 * Just Works without the user having to type `mode character`.
 *
 * We don't bother responding to the client's reciprocal WILL/DO
 * volleys; the client-side state machine accepts our offers and
 * the connection runs in char-at-a-time + no-echo mode. */
#define TIAC	0xFF	/* "Interpret As Command" lead byte */
#define TWILL	0xFB
#define TWONT	0xFC
#define TDO	0xFD
#define TDONT	0xFE
#define TSB	0xFA	/* subnegotiation begin */
#define TSE	0xF0	/* subnegotiation end   */
#define TOPT_ECHO	0x01
#define TOPT_SUPPGA	0x03	/* suppress go-ahead */

/* nc does not know these bytes and prints them as odd characters.  So they
 * come first, and after them the code of a VT100 that clears the line. */
static const uint8_t telnet_iac_init[] = {
	TIAC, TWILL, TOPT_ECHO,		/* "I'll echo for you, client" */
	TIAC, TWILL, TOPT_SUPPGA,	/* "Suppress Go-Ahead from me" */
	TIAC, TDO,   TOPT_SUPPGA,	/* "Please don't send GA" */
	'\r', 0x1b, '[', 'K',
};

/* Strip telnet IAC sequences from the incoming byte stream so the
 * shell only sees real characters.  We don't honour any negotiation
 * the client returns; we just skip the bytes so `IAC DO ECHO` etc.
 * aren't typed into the shell as garbage.
 *
 * Returns number of payload bytes filled into out[]; reads len bytes
 * out of in[].  iac_state carries across calls so a multi-call
 * sequence like  IAC | DO | ECHO  doesn't get mishandled when split
 * across two TCP segments. */
struct iac_filter {
	enum { IAC_NORMAL, IAC_SAW_IAC, IAC_SAW_VERB, IAC_IN_SB } state;
	uint8_t verb;		/* which verb led into IAC_SAW_VERB */
	/* RFC 854 requires refusing options we don't implement --
	 * staying silent leaves real clients (netkit telnet) parked in
	 * local-echo linemode waiting for an answer to WILL NAWS /
	 * TTYPE / LINEMODE, so keystrokes never reach us: exactly
	 * "prompt reprints but commands do nothing".  Refusals are
	 * queued here and flushed by the session loop. */
	uint8_t reply[30];
	int     nreply;
	int     telnet;		/* the client speaks telnet: IAC was seen */
	int     keys;		/* each key comes at once: a telnet client, or a raw nc */
	int     asked;		/* its terminal was asked for its size and has not answered */
	int     last_cr;	/* NVT: a NUL right after CR is padding
				 * ("CR NUL" == bare carriage return) and
				 * must be dropped -- stored into the
				 * shell's line buffer it silently
				 * empty-strings every following command. */
};

static int iac_strip(struct iac_filter *f, const char *in, int len,
                     char *out)
{
	int op = 0;
	for (int i = 0; i < len; i++) {
		uint8_t c = (uint8_t)in[i];
		switch (f->state) {
		case IAC_NORMAL:
			if (c == TIAC) {
				f->state = IAC_SAW_IAC;
				f->telnet = 1;
				break;
			}
			if (c == 0x00 && f->last_cr) {
				f->last_cr = 0;	/* swallow CR-NUL's NUL */
				break;
			}
			f->last_cr = (c == 0x0d);
			out[op++] = (char)c;
			break;
		case IAC_SAW_IAC:
			if (c == TIAC) {		/* IAC IAC -> literal 0xFF */
				out[op++] = (char)0xFF;
				f->state = IAC_NORMAL;
			} else if (c == TSB) {
				f->state = IAC_IN_SB;
			} else if (c == TWILL || c == TWONT
			        || c == TDO   || c == TDONT) {
				f->verb = c;
				f->state = IAC_SAW_VERB;
			} else {
				/* IAC <single-byte command>: just drop it. */
				f->state = IAC_NORMAL;
			}
			break;
		case IAC_SAW_VERB:
			/* Option byte after the verb: answer it.  We only
			 * implement ECHO + SUPPGA; refuse everything else so
			 * the client settles into char-at-a-time mode. */
			if (f->verb == TWILL && c != TOPT_SUPPGA
			    && f->nreply + 3 <= (int)sizeof(f->reply)) {
				f->reply[f->nreply++] = TIAC;
				f->reply[f->nreply++] = TDONT;
				f->reply[f->nreply++] = c;
			} else if (f->verb == TDO && c != TOPT_ECHO
			        && c != TOPT_SUPPGA
			        && f->nreply + 3 <= (int)sizeof(f->reply)) {
				f->reply[f->nreply++] = TIAC;
				f->reply[f->nreply++] = TWONT;
				f->reply[f->nreply++] = c;
			}
			f->state = IAC_NORMAL;
			break;
		case IAC_IN_SB:
			/* Inside a subnegotiation; eat bytes until IAC SE. */
			if (c == TIAC) f->state = IAC_SAW_IAC;
			break;
		}
	}
	return op;
}

/* Nothing in telnet or nc says how big the window over there is, but the terminal in it knows.  As
 * resize(1) of the X Window System does it: the cursor goes far to the lower right, stops in the
 * corner, and the terminal reports where it is, as the VT100 did.  Then the cursor goes back. */
static void ask_size(struct session *s, struct iac_filter *f)
{
	static const char ask[] = "\0337\033[999;999H\033[6n\0338";
	send_data(s->tcp, ask, sizeof(ask) - 1);
	f->asked = 1;
}

static int number(const char *keys, int n, int *at)
{
	int v = 0;
	while (*at < n && keys[*at] >= '0' && keys[*at] <= '9' && v < 1000)
		v = v * 10 + keys[(*at)++] - '0';
	return v;
}

/* The answer, ESC [ row ; column R, comes among the keys and in one piece.  Take it out, and give
 * how many keys are left.  (Row 1 would be the key F3 with Shift.) */
static int take_size(struct session *s, struct iac_filter *f, char *keys, int n)
{
	for (int i = 0; f->asked && i + 1 < n; i++) {
		if (keys[i] != '\033' || keys[i + 1] != '[') continue;
		int at = i + 2;
		const int row = number(keys, n, &at);
		if (at < n && keys[at] == ';') at++;
		const int column = number(keys, n, &at);
		if (at == n || keys[at++] != 'R' || row < 2 || column < 2) continue;
		if (row < 999 && column < 999)
			tty_set_winsize(s->tty, &(struct winsize){ .ws_row = (uint16_t)row,
			                                           .ws_col = (uint16_t)column });
		f->asked = 0;
		while (at < n) keys[i++] = keys[at++];
		return i;
	}
	return n;
}

/* Feed one message to the shell.
 *
 * nc runs in a terminal that edits and shows the line itself and sends it when
 * it is complete, with a bare LF.  A telnet client answers our options and then
 * sends each key, and Enter as CR.  So a message that ends with a bare LF, from
 * a client that never spoke telnet, means: the line is on their screen already.
 * A single key means the opposite, as with "stty raw -echo; nc ...". */
static void feed_shell(struct session *s, struct iac_filter *f, mblk_t *mp)
{
	unsigned total = 0;
	uint8_t last = 0, before = 0;
	for (mblk_t *d = mp; d; d = d->b_cont)
		for (uint8_t *p = d->b_rptr; p < d->b_wptr; p++) {
			before = last;
			last = *p;
			total++;
		}
	if (!f->telnet && last == '\n' && before != '\r')
		tty_remote_extproc(s->tty, 1);
	else if (f->telnet || total == 1) {
		tty_remote_extproc(s->tty, 0);
		if (!f->keys) ask_size(s, f);
		f->keys = 1;
	}

	for (mblk_t *d = mp; d; d = d->b_cont)
		while (d->b_rptr < d->b_wptr) {
			char clean[64];
			int n = (int)(d->b_wptr - d->b_rptr);
			if (n > (int)sizeof(clean)) n = sizeof(clean);
			f->nreply = 0;
			int m = iac_strip(f, (const char *)d->b_rptr, n, clean);
			m = take_size(s, f, clean, m);
			d->b_rptr += n;
			if (f->nreply)
				send_data(s->tcp, (const char *)f->reply, f->nreply);
			for (int i = 0; i < m; i++)
				tty_remote_feed_byte(s->tty,
				                     (unsigned char)clean[i]);
		}
}

/* ---- Per-connection session ------------------------------------ */

/* Returns wait_data's final status: 0 = peer ORDREL'd (graceful),
 * -1 = peer reset / vanished. */
static int telnet_session(struct session *s)
{
	struct stdata *R = s->tcp;
	char hello[sizeof(telnet_banner)];
	kmemcpy(hello, telnet_banner, sizeof(hello));
	for (char *p = hello; *p; p++)
		if (*p == '0') *p = (char)('0' + s->tty);

	send_data(R, (const char *)telnet_iac_init, sizeof(telnet_iac_init));
	send_data(R, hello, kstrlen(hello));

	/* Install the output bridge.  From now until we clear the hook,
	 * every byte the tty writes lands in R's TCP send buffer. */
	tty_set_output_hook(s->tty, tty_to_tcp, tty_hang_up, s);
	tty_set_winsize(s->tty, &(struct winsize){ 0 });	/* it was the window of the last one */

	/* Nudge the shell so it re-prompts.  A single CR makes
	 * read_line return an empty line; the shell's dispatch is a
	 * no-op on empty input and it re-prints "kappara:/# ". */
	tty_remote_feed_byte(s->tty, '\r');

	struct iac_filter iacf = { .state = IAC_NORMAL };
	int why = -1;
	int dbg_chunks = 0;
	for (;;) {
		mblk_t *mp = wait_data(R, &why);
		if (!mp) break;
		/* Field diagnostic: hexdump the first few RX chunks per
		 * session to the serial console -- shows exactly which
		 * option volleys a real client sends. */
		mblk_t *d = mp->b_cont;
		if (dbg_chunks < 3) {
			dbg_chunks++;
			kprintf("telnetd: rx[%d]", (int)(d->b_wptr - d->b_rptr));
			for (int i = 0; i < d->b_wptr - d->b_rptr && i < 24; i++)
				kprintf(" %02x", d->b_rptr[i]);
			kprintf("\n");
		}
		feed_shell(s, &iacf, d);
		freemsg(mp);
	}

	tty_remote_extproc(s->tty, 0);
	tty_set_output_hook(s->tty, 0, 0, 0);
	/* Whoever comes next wants a prompt and not the program that was
	 * left running in front.  What runs in the background goes on. */
	tty_hangup(s->tty);
	return why;
}

/* Wait until the peer has confirmed the connection.  Ten seconds at most: it can
 * be gone, or a port scanner that never wanted one. */
static int wait_connected(struct stdata *R)
{
	R->sd_rd_tmo_ms = 10000;
	int con = wait_prim(R, T_TCP_CONN_CON);
	R->sd_rd_tmo_ms = 0;
	return con;
}

/* Finish our direction and give the last bytes and the final ACK ~200 ms to
 * land, so that the destroy tears down a CLOSED tcb instead of cutting the
 * connection with an RST.  Do not wait for the peer's ORDREL_IND: the session
 * may have ended with it, and there is no second one. */
static void finish(struct stdata *R)
{
	struct t_tcp_ordrel_req oq = { .prim = T_TCP_ORDREL_REQ };
	put_prim(R, &oq, sizeof(oq));
	for (int t = 0; t < 20; t++)
		kthread_sleep_on(&sched_tick_wq);
}

static void session_main(void *arg)
{
	struct session *s = arg;
	for (;;) {
		while (!s->tcp) kthread_sleep_on(&s->called);
		struct stdata *R = s->tcp;
		if (wait_connected(R) < 0) {
			kprintf("telnetd: caller is gone\n");
		} else {
			kprintf("telnetd: session on tty%d\n", s->tty);
			if (telnet_session(s) == 0) finish(R);
			kprintf("telnetd: session on tty%d ended\n", s->tty);
		}
		s->tcp = 0;	/* first, for tty_to_tcp may wait for it */
		stream_destroy_kernel(R);
	}
}

/* ---- Listener kthread ------------------------------------------ */

static void telnetd_main(void *arg)
{
	(void)arg;
	struct stdata *L =
	    stream_build_kernel(&ip_streamtab, "telnet_listen", 0);
	if (!L) { kprintf("telnetd: build listen failed\n"); return; }
	if (stream_push_kernel(L, "tcp") < 0) {
		kprintf("telnetd: push tcp failed\n");
		stream_destroy_kernel(L);
		return;
	}

	struct t_tcp_bind_req br = { .prim = T_TCP_BIND_REQ, .port = TELNET_PORT };
	if (put_prim(L, &br, sizeof(br)) < 0
	 || wait_prim(L, T_TCP_BIND_ACK) < 0) {
		kprintf("telnetd: bind port %d failed\n", TELNET_PORT);
		stream_destroy_kernel(L);
		return;
	}
	struct t_tcp_listen_req lr = { .prim = T_TCP_LISTEN_REQ };
	if (put_prim(L, &lr, sizeof(lr)) < 0) {
		kprintf("telnetd: listen failed\n");
		stream_destroy_kernel(L);
		return;
	}
	kprintf("telnetd: listening on TCP port %d -> shells on tty%d..%d\n",
		TELNET_PORT, NTTY_VISIBLE, NTTY - 1);

	for (;;) {
		if (wait_prim(L, T_TCP_CONN_IND) < 0) continue;
		kprintf("telnetd: incoming connection\n");

		struct stdata *R =
		    stream_build_kernel(&ip_streamtab, "telnet_resp", 0);
		if (!R || stream_push_kernel(R, "tcp") < 0) {
			kprintf("telnetd: failed to build responder\n");
			if (R) stream_destroy_kernel(R);
			continue;
		}

		if (tcp_kaccept(L, R) < 0) {	/* it has given up already */
			stream_destroy_kernel(R);
			continue;
		}

		struct session *s = 0;
		for (int i = 0; i < SESSIONS && !s; i++)
			if (!sessions[i].tcp) s = &sessions[i];
		if (s) {
			s->tcp = R;
			kthread_wake_all(&s->called);
			continue;
		}
		if (wait_connected(R) == 0) {
			send_data(R, telnet_full, sizeof(telnet_full) - 1);
			finish(R);
		}
		stream_destroy_kernel(R);
	}
}

void telnetd_init(void)
{
	for (int i = 0; i < SESSIONS; i++) {
		char name[] = "telnetd-0";
		sessions[i].tty = NTTY_VISIBLE + i;
		name[sizeof(name) - 2] = (char)('0' + sessions[i].tty);
		kthread_create(name, session_main, &sessions[i]);
	}
	kthread_create("telnetd", telnetd_main, 0);
}
