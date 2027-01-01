/*
 * uts/os/net/tcp.c -- TCP as a STREAMS module above IP.
 *
 * Phase T1a: skeleton with bind/unbind through IP.
 * Phase T1b: 3-way handshake.  Active open (T_CONN_REQ -> SYN ->
 *            SYN-ACK -> ACK -> ESTABLISHED + T_CONN_CON), plus the
 *            symmetric passive path (BOUND -> SYN_RECEIVED ->
 *            ESTABLISHED) so we can self-test the full handshake
 *            against ourselves over lo0.  A
 *            "bound" tcb serves one connection and becomes it on
 *            the first SYN.  A server uses LISTEN instead (T1d),
 *            which queues up to 8 connections to be accepted.
 * Phase T1c: data send/recv (T_TCP_DATA_REQ / _IND) with in-order
 *            sequence/ack tracking.  Out-of-order segments are
 *            dropped; T1f's reorder buffer + retransmit lights up
 *            once a peer that actually drops things is in scope.
 *            A segment with the next data is ACK'd inline (no delayed
 *            ACK), one that was seen before is not ACK'd again; the piggyback path is exercised when both sides
 *            send data simultaneously.
 *
 * Inbound segment flow (ADR-0022):
 *   ip_demux -> tcp_rq_putp of the one stream that TCP holds to IP for
 *   what comes in (tcp_input_start) -> tcp_input
 *     tcp_lookup: the connection whose four numbers fit (our address
 *     and port, the other side's address and port); else the listener
 *     on the port; else nobody, and a SYN is answered with a RST.
 *     dispatch by s->state:
 *       SYN_SENT     + SYN+ACK  -> send ACK, ESTABLISHED, T_CONN_CON
 *       BOUND        + SYN      -> learn (remote_ip,port), send SYN+ACK,
 *                                  SYN_RECEIVED
 *       SYN_RECEIVED + ACK      -> ESTABLISHED, T_CONN_CON
 *       ESTABLISHED  + ACK      -> advance snd_una if seg_ack newer
 *       ESTABLISHED  + data     -> if seg_seq==rcv_nxt and remote
 *                                  matches: copy bytes, advance
 *                                  rcv_nxt, send ACK, T_DATA_IND up
 *
 * All connections and listeners are in one list (tcp_tcbs), as in
 * 4.2BSD, and a port has one owner.  IP does not know TCP's ports: it
 * hands every TCP packet over once.
 *
 * Per-flow checksums use the standard TCP/UDP pseudo-header
 * (src_ip, dst_ip, 0, proto, tcp_len) prepended to the segment.
 * Source IP is whatever IP would put on the wire to reach dst --
 * `ip_route_src(dst)` answers that.
 */

#include <stdint.h>

#include "kappara/core/kmem.h"
#include "kappara/core/printk.h"
#include "kappara/core/spinlock.h"
#include "kappara/core/string.h"
#include "kappara/fs/vfs.h"
#include "kappara/io/cdevsw.h"
#include "kappara/io/stream_head.h"
#include "kappara/io/streams.h"
#include "kappara/net/ip.h"
#include "kappara/net/netif.h"
#include "kappara/net/tcp.h"
#include "kappara/proc/sched.h"

/* ---- Per-connection state (TCB) ---------------------------------- */

#define TCP_LISTEN_BACKLOG	8	/* pending-SYN ring depth on a LISTEN */

enum tcp_state {
	TCPS_CLOSED        = 0,
	TCPS_BOUND         = 1,	/* local addr/port assigned; drops a SYN */
	TCPS_LISTEN        = 2,	/* T1d split LISTEN from BOUND */
	TCPS_SYN_SENT      = 3,
	TCPS_SYN_RECEIVED  = 4,
	TCPS_ESTABLISHED   = 5,
	TCPS_FIN_WAIT_1    = 6,	/* T1e */
	TCPS_FIN_WAIT_2    = 7,
	TCPS_CLOSE_WAIT    = 8,
	TCPS_LAST_ACK      = 9,
	TCPS_CLOSING       = 10,	/* T1i: simultaneous close */
	TCPS_TIME_WAIT     = 11,	/* T1i: active-closer 2*MSL wait */
};

struct tcp_tcb {
	enum tcp_state  state;

	/* All of them are in one list, tcp_tcbs (ADR-0022). */
	struct tcp_tcb *next;

	/* Local endpoint (T_BIND_REQ).  local_ip is our address in this
	 * connection: the one that the peer's SYN came to, or the one that
	 * IP sends from to reach the peer.  0: not known, and every address
	 * fits. */
	uint16_t   local_port;
	uint32_t   local_ip;
	int        bound;	/* this stream has bound local_port and owns it */

	/* Remote endpoint (T_CONN_REQ or learned from inbound SYN). */
	uint32_t   remote_ip;
	uint16_t   remote_port;

	/* Sequence-number bookkeeping (RFC 793 section 3.2). */
	uint32_t   snd_una;	/* oldest unacknowledged seq */
	uint32_t   snd_nxt;	/* next seq to send          */
	uint32_t   snd_iss;	/* our initial seq           */
	uint32_t   rcv_nxt;	/* next seq we expect to recv */
	uint32_t   rcv_irs;	/* peer's initial seq        */

	/* T1d.5 multi-accept backlog.  Each arriving SYN on a LISTEN
	 * TCB enqueues here + fires T_CONN_IND; each T_CONN_RES pops
	 * the head, moves it into the user-supplied responding fd's
	 * TCB, and sends SYN-ACK from THAT TCB.  The listener stays in
	 * LISTEN; the segments of a child TCB find it by its four numbers
	 * (tcp_lookup). */
	struct {
		uint32_t remote_ip;
		uint32_t local_ip;	/* the address that the SYN came to */
		uint16_t remote_port;
		uint16_t peer_mss;	/* T1l: stashed from SYN option, 0 if absent */
		uint32_t irs;	/* peer's initial seq */
		uint8_t  peer_wscale;	/* T1m: WS option value if has_wscale */
		uint8_t  has_wscale;
		uint16_t _pad;
	}          pending_q[TCP_LISTEN_BACKLOG];
	uint8_t    pending_head;
	uint8_t    pending_count;

	/* T1f retransmit + RTT.  RTO is in 10ms ticks (sched_tick is
	 * at 100Hz).  pending_flags is what we'll re-send on RTO --
	 * SYN, SYN|ACK, or ACK|FIN; data retransmit needs a send queue
	 * which T1g adds.  rto_expires=0 means timer inactive.
	 *
	 * RTT estimate (RFC 6298): srtt + 4*rttvar gives RTO, clamped
	 * to [TCP_RTO_MIN, TCP_RTO_MAX].  send_tick records when the
	 * pending segment went out so the ACK can compute the round-
	 * trip.  Updated only for non-retransmitted samples (Karn's
	 * algorithm). */
	uint32_t   rto_expires;
	uint32_t   rto_ticks;
	uint32_t   send_tick;
	uint8_t    pending_flags;
	uint8_t    retransmit_count;
	int        rtt_valid;	/* srtt/rttvar primed */
	uint32_t   srtt_ticks;
	uint32_t   rttvar_ticks;

	/* T1g send queue.  snd_buf holds unACK'd outbound bytes;
	 * snd_buf_seq is the seq number of the first byte in the
	 * buffer.  Each T_DATA_REQ appends, each ACK trims from the
	 * front.  putmsg waits above TCP_SND_HIWAT (tcp_flow); a kernel
	 * caller that goes past TCP_SND_BUF_MAX gets a T_DISCON_IND. */
	mblk_t    *snd_buf;
	uint32_t   snd_buf_seq;

	/* Queue pointers stashed for the timer kthread (which doesn't
	 * have a queue parameter).  upper_rq = where to deliver
	 * T_DISCON_IND when we give up retransmitting. */
	queue_t   *upper_rq;

	/* Peer's last advertised receive window, in bytes.  Updated on
	 * every inbound segment (including the SYN that opens the
	 * connection).  handle_data_req honours it: we never let more
	 * than min(TCP_SND_BUF_MAX, snd_wnd) bytes be outstanding.
	 * T1m: this is the SCALED value (h->window << snd_wnd_shift),
	 * which is why it's 32 bits -- 0xffff << 14 = 1 GiB. */
	uint32_t   snd_wnd;
	uint8_t    snd_wnd_shift;	/* peer's WS option value */
	uint8_t    ws_active;		/* both ends agreed to use WS */

	/* T1i TIME_WAIT 2*MSL deadline (in 10ms ticks).  Set when we
	 * enter TIME_WAIT; the retransmit kthread polls and transitions
	 * to CLOSED once tcp_tick_counter passes this.  0 when not in
	 * TIME_WAIT. */
	uint32_t   time_wait_expires;

	/* T1j RFC 5681 congestion control.  cwnd caps in-flight bytes
	 * (alongside snd_wnd).  Below ssthresh we're in slow start
	 * (cwnd += mss per ACK); above we do congestion avoidance
	 * (cwnd += mss*mss/cwnd per ACK).  On RTO we halve ssthresh
	 * and reset cwnd to mss.  Segmentation happens in
	 * tcp_try_send_pending: snd_buf may hold more bytes than
	 * snd_nxt has sent so far, and we shovel out MSS-sized
	 * chunks as ACKs open both windows. */
	uint32_t   cwnd;
	uint32_t   ssthresh;
	uint16_t   mss;
	uint8_t    fin_wanted;	/* T_ORDREL_REQ came while snd_buf still had
				 * bytes to send; the FIN goes after them */
	uint8_t    in_send;	/* re-entry guard for tcp_try_send_pending --
				 * lo0's synchronous loopback can drive
				 * an ACK -> trim -> try_send chain back
				 * into us inside an emit call.  The outer
				 * loop picks up the freed cwnd room after
				 * the recursion unwinds. */
	/* T1k fast retransmit / fast recovery (RFC 5681 sec 3.2).
	 * Counter of duplicate ACKs received in a row.  At 3 we treat
	 * the head-of-snd_buf segment as lost: shrink ssthresh, inflate
	 * cwnd by 3*MSS (each dup ACK signals a segment that LEFT the
	 * network), retransmit.  Each further dup grows cwnd by MSS so
	 * we can keep the pipe full.  Any new ACK exits fast recovery
	 * via cwnd = ssthresh (deflation). */
	uint8_t    dup_ack_count;
	/* From a loss until the peer confirms what had been sent by then
	 * (NewReno, RFC 6582).  An ACK of only a part of it means that the next
	 * segment is missing too: it goes out at once, without a timer. */
	uint8_t    recovering;
	uint32_t   recover;
	/* There is data to send, nothing on the way, and the peer has no room.  The
	 * timer asks with one byte whether there is room again (ADR-0012).  snd_nxt does
	 * not count that byte until the peer confirms it. */
	uint8_t    probing;
};

#define TCP_RTO_MIN	100	/* 1.0 s in 10ms ticks (RFC 6298) */
#define TCP_RTO_MAX	6000	/* 60.0 s                       */
#define TCP_RTO_INITIAL	100	/* 1.0 s before first RTT sample */
#define TCP_MAX_RETRANSMITS	5
/* Outbound user-data buffer cap.  A program waits in putmsg long
 * before this (TCP_SND_HIWAT); past it handle_data_req aborts the
 * connection with TCP_DISCON_REASON_PROTOERR.  Matching the receive
 * window (TCP_RCV_WND_MAX = 65535) keeps a single FTP RETR's
 * userland buffer from getting NAK'd: ftpd reads BUF_SZ chunks and
 * dumps them into putmsg one after another, so any per-segment cap
 * less than the file size truncates the download. */
#define TCP_SND_BUF_MAX	65535

/* Above the first a program that sends more waits in putmsg, until it is down to
 * the second (QFULL on our write queue, tcp_flow). */
#define TCP_SND_HIWAT	32768
#define TCP_SND_LOWAT	16384
/* Max bytes we advertise as receive window.  Caps at 65535 because
 * TCP_LOCAL_WSCALE is 0 (we don't scale the wire window).  8 KB was
 * what we shipped first; 8 KB plus an FTP STOR worth of data hits
 * the receive window cliff hard.  64 KB matches what real BSD/Linux
 * advertised before window scale became standard; combined with the
 * drain-callback ACK in tcp_on_user_drain it pushes the FTP STOR
 * cliff out past the kfs per-file cap. */
#define TCP_RCV_WND_MAX	65535
/* T1i 2*MSL.  RFC 793 picks 2 minutes; real Solaris defaults to 60s.
 * For kappara everything is local (lo0 or a short SLIP wire), so 1
 * second is plenty to absorb peer FIN retransmits without making
 * tests wait forever for TIME_WAIT->CLOSED.  Bump if you ever wire
 * up a network where stray segments can actually loiter. */
#define TCP_TIME_WAIT_TICKS	100	/* 1.0 s */
/* T1j congestion control (RFC 5681 + RFC 6928).  MSS is negotiated
 * via the SYN option (tcp_negotiate_mss): until then we use the
 * conservative RFC 879 default of 536 and a 2-segment IW.  Once
 * the handshake settles, the IW grows to RFC 6928's
 * min(10*MSS, max(2*MSS, 14600)) -- a single round-trip is enough
 * to send ~14 KB on Ethernet links, so most HTTP-style transfers
 * finish in 1 RTT instead of 3.  Initial ssthresh is large
 * enough that we stay in slow start until the first loss event. */
#define TCP_MSS_DEFAULT		536
#define TCP_INITIAL_CWND	(2 * TCP_MSS_DEFAULT)
#define TCP_INITIAL_SSTHRESH	65535

/* RFC 6928 IW = min(10*MSS, max(2*MSS, 14600)).  Used by
 * tcp_negotiate_mss when the handshake completes; before that
 * we hold at TCP_INITIAL_CWND. */
static inline uint32_t tcp_rfc6928_iw(uint16_t mss)
{
	uint32_t ten = 10u * (uint32_t)mss;
	uint32_t two = 2u  * (uint32_t)mss;
	uint32_t lo  = two > 14600u ? two : 14600u;
	return ten < lo ? ten : lo;
}

/* ---- Tick --------------------------------------------------------- */

static volatile uint32_t tcp_tick_counter;

/* Called from sched_tick, which says how many ticks of 10 ms are over.
 * Cheap counter bump; the retransmit kthread polls this and does the
 * actual work. */
void tcp_tick(unsigned over)
{
	tcp_tick_counter += over;
}

/* ---- All connections and listeners, in one list (ADR-0022) --------
 *
 * 4.2BSD keeps every TCP connection and listener in one list, and its
 * in_pcblookup finds for an arriving segment the entry whose four numbers
 * fit: our address and port, the other side's address and port.  An
 * accepted connection is an entry of its own there, and it lives on when
 * its listener is closed.  This is that list.  It has no fixed length: a
 * stream comes in at its open and goes out at its close.  Before, a table
 * had 32 places, and a 33rd stream was not in it.
 *
 * Who uses it: system calls (open, close, bind, connect, accept), the
 * timer thread, /proc/tcp, and tcp_input, which also runs in an
 * interrupt.  A thread in the kernel is not interrupted by another thread
 * (ADR-0006), so only the interrupt has to be kept out, and only while
 * the list is changed: tcp_list_lock.  Nothing that walks the list
 * sleeps.
 */
static struct tcp_tcb *tcp_tcbs;
static spinlock_t      tcp_list_lock = SPINLOCK_INIT;

/* The entries come from here.  /proc/slabinfo counts them by it (ADR-0024). */
static struct kmem_cache tcp_tcb_cache;

/* See tcp.h.  A segment is also taken in, and answered, in an interrupt, and
 * that one must not come between the reading and the writing of a count. */
struct tcp_segs tcp_seg_counts;

static void tcp_count(unsigned long *n)
{
	unsigned long f;
	__asm__ volatile ("mrs %0, daif\n msr daifset, #2" : "=r"(f) :: "memory");
	(*n)++;
	__asm__ volatile ("msr daif, %0" :: "r"(f) : "memory");
}

/* Every segment leaves through here. */
static int tcp_ip_send(uint32_t dst, mblk_t *mp)
{
	tcp_count(&tcp_seg_counts.out);
	return ip_send(dst, IPPROTO_TCP, mp);
}

/* At the end, so that /proc/tcp shows the streams in the order of their
 * opening. */
static void tcp_tcb_register(struct tcp_tcb *s)
{
	unsigned long f = spin_lock_irq_save(&tcp_list_lock);
	struct tcp_tcb **pp = &tcp_tcbs;
	while (*pp)
		pp = &(*pp)->next;
	s->next = NULL;
	*pp = s;
	spin_unlock_irq_restore(&tcp_list_lock, f);
}

static void tcp_tcb_unregister(struct tcp_tcb *s)
{
	unsigned long f = spin_lock_irq_save(&tcp_list_lock);
	for (struct tcp_tcb **pp = &tcp_tcbs; *pp; pp = &(*pp)->next) {
		if (*pp == s) {
			*pp = s->next;
			break;
		}
	}
	spin_unlock_irq_restore(&tcp_list_lock, f);
}

/* The stream that an arriving segment is for: the connection whose four
 * numbers fit; else the listener on the port; else nobody.  A stream
 * that is closed, or bound and nothing more, is nobody (tcp_input says
 * what nobody answers). */
static struct tcp_tcb *tcp_lookup(uint32_t laddr, uint16_t lport,
				  uint32_t faddr, uint16_t fport)
{
	struct tcp_tcb *listener = NULL;

	for (struct tcp_tcb *s = tcp_tcbs; s; s = s->next) {
		if (s->local_port != lport)
			continue;
		if (s->state == TCPS_LISTEN) {
			listener = s;
		} else if (s->state != TCPS_CLOSED && s->state != TCPS_BOUND
			   && s->remote_ip == faddr && s->remote_port == fport
			   && (!s->local_ip || s->local_ip == laddr)) {
			return s;
		}
	}
	return listener;
}

/* The stream that has bound `port`, if one has: a port has one owner. */
static struct tcp_tcb *tcp_port_owner(uint16_t port)
{
	for (struct tcp_tcb *s = tcp_tcbs; s; s = s->next)
		if (s->bound && s->local_port == port)
			return s;
	return NULL;
}

/* Does any stream have `port`: the one that has bound it, or a connection
 * that was accepted at it and still lives? */
static int tcp_port_in_use(uint16_t port)
{
	for (struct tcp_tcb *s = tcp_tcbs; s; s = s->next)
		if (s->local_port == port
		    && (s->bound || s->state != TCPS_CLOSED))
			return 1;
	return 0;
}

/* The place in the listener's queue of a SYN from this peer, counted from the
 * head; -1 if there is none. */
static int tcp_find_pending(const struct tcp_tcb *s, uint32_t rip, uint16_t rport)
{
	for (int n = 0; n < s->pending_count; n++) {
		int i = (s->pending_head + n) % TCP_LISTEN_BACKLOG;
		if (s->pending_q[i].remote_ip == rip
		 && s->pending_q[i].remote_port == rport)
			return n;
	}
	return -1;
}

/* Resolve a user-passed file descriptor to its TCP TCB.  Used by
 * T_CONN_RES to attach the accepted connection to a fresh /dev/tcp
 * endpoint the user opened separately.  Returns NULL on any
 * mismatch -- bad fd, non-TCP fd, or fd points at a TCB that isn't
 * in our list.
 *
 * The TCB lives behind the topmost pushed module's q_ptr, which is
 * sd_wq->q_next (sd_wq itself is the stream HEAD's queue; the pushed
 * tcp module hangs off head.q_next per do_ipush). */
static struct tcp_tcb *tcp_tcb_from_fd(int fd)
{
	if (fd < 0 || fd >= KT_FD_MAX) return NULL;
	struct kthread *t = curthread;
	if (!t) return NULL;
	struct file *f = t->fdt[fd];
	if (!f) return NULL;
	struct stdata *sd = (struct stdata *)f->f_private;
	if (!sd || !sd->sd_wq || !sd->sd_wq->q_next) return NULL;
	struct tcp_tcb *s = sd->sd_wq->q_next->q_ptr;
	if (!s) return NULL;
	for (struct tcp_tcb *t = tcp_tcbs; t; t = t->next)
		if (t == s) return s;
	return NULL;
}

static uint16_t tcp_checksum(uint32_t src_ip, uint32_t dst_ip,
			     const void *seg, unsigned seg_len);

/* RFC 793 §3.4: reset a segment aimed at a closed port.  No TCB is
 * involved -- we craft the RST straight from the incoming header's
 * addressing.  Rules: if the segment carried an ACK, our RST takes
 * SEQ = seg.ACK and no ACK flag; otherwise SEQ = 0 with the ACK flag
 * set and ACK = seg.SEQ + segment_length (SYN and FIN each count 1).
 * This is what turns a scan of a closed port into an immediate
 * "connection refused" instead of a silent black-hole timeout. */
static void tcp_rst_closed(uint32_t src_ip, uint32_t dst_ip,
			   const struct tcp_hdr *ih, unsigned iseg_len)
{
	/* Never reset a reset -- RFC 793, avoids RST ping-pong. */
	if (ih->flags & TCP_FLAG_RST) return;

	unsigned ihl = (unsigned)((ih->data_off >> 4) * 4);
	unsigned dlen = (iseg_len > ihl) ? (iseg_len - ihl) : 0;
	uint32_t iseq = ntohl32(ih->seq);
	uint32_t iack = ntohl32(ih->ack);
	uint32_t ctl  = ((ih->flags & TCP_FLAG_SYN) ? 1u : 0u)
	              + ((ih->flags & TCP_FLAG_FIN) ? 1u : 0u);

	mblk_t *mp = allocb(IP_HDR_LEN + TCP_HDR_LEN_MIN, 0);
	if (!mp) return;
	mp->b_rptr += IP_HDR_LEN;
	mp->b_wptr  = mp->b_rptr;

	struct tcp_hdr *h = (struct tcp_hdr *)mp->b_wptr;
	h->src_port = ih->dst_port;	/* swap: reply from the dst port */
	h->dst_port = ih->src_port;
	if (ih->flags & TCP_FLAG_ACK) {
		h->seq   = htonl32(iack);
		h->ack   = 0;
		h->flags = TCP_FLAG_RST;
	} else {
		h->seq   = 0;
		h->ack   = htonl32(iseq + dlen + ctl);
		h->flags = TCP_FLAG_RST | TCP_FLAG_ACK;
	}
	h->data_off = (TCP_HDR_LEN_MIN / 4) << 4;
	h->window   = 0;
	h->checksum = 0;
	h->urg_ptr  = 0;
	mp->b_wptr += TCP_HDR_LEN_MIN;

	/* Our source is the segment's destination (us); peer is src_ip. */
	uint16_t cs = tcp_checksum(dst_ip, src_ip, h, TCP_HDR_LEN_MIN);
	h->checksum = htons16(cs);

	(void)tcp_ip_send(src_ip, mp);
}

/* Arm / cancel the retransmit timer.  Arming records `pending_flags`
 * so the kthread knows what to re-send.  Cancelling sets
 * rto_expires=0; called when an ACK covers our outstanding seq. */
static void tcp_arm_rto(struct tcp_tcb *s, uint8_t flags)
{
	if (s->rto_ticks == 0) s->rto_ticks = TCP_RTO_INITIAL;
	s->rto_expires      = tcp_tick_counter + s->rto_ticks;
	s->send_tick        = tcp_tick_counter;
	s->pending_flags    = flags;
	s->retransmit_count = 0;
	s->probing          = 0;
}

static void tcp_cancel_rto(struct tcp_tcb *s)
{
	s->rto_expires = 0;
	s->probing     = 0;
}

/* T1i: transition into TIME_WAIT.  Arms the 2*MSL deadline; the
 * retransmit kthread polls it and flips to CLOSED on expiry.  Cancels
 * any pending RTO -- we're done sending, just absorbing any FIN
 * retransmits the peer might send. */
static void tcp_enter_time_wait(struct tcp_tcb *s)
{
	s->state             = TCPS_TIME_WAIT;
	s->time_wait_expires = tcp_tick_counter + TCP_TIME_WAIT_TICKS;
	tcp_cancel_rto(s);
}

/* The time to wait for an ACK, without the doubling after a loss. */
static void tcp_reset_rto(struct tcp_tcb *s)
{
	uint32_t rto = s->rtt_valid ? s->srtt_ticks + 4 * s->rttvar_ticks : TCP_RTO_INITIAL;
	if (rto < TCP_RTO_MIN) rto = TCP_RTO_MIN;
	if (rto > TCP_RTO_MAX) rto = TCP_RTO_MAX;
	s->rto_ticks = rto;
}

/* RFC 6298 RTT estimator.  Karn's algorithm: don't sample on
 * retransmits (sample[retransmit_count==0] is safe). */
static void tcp_update_rtt(struct tcp_tcb *s, uint32_t sample_ticks)
{
	if (!s->rtt_valid) {
		s->srtt_ticks   = sample_ticks;
		s->rttvar_ticks = sample_ticks / 2;
		s->rtt_valid    = 1;
	} else {
		uint32_t srtt = s->srtt_ticks;
		uint32_t var  = s->rttvar_ticks;
		int32_t  d    = (int32_t)sample_ticks - (int32_t)srtt;
		uint32_t ad   = d < 0 ? (uint32_t)-d : (uint32_t)d;
		var  = (3 * var + ad) >> 2;	/* var = 0.75*var + 0.25*|err| */
		srtt = (7 * srtt + sample_ticks) >> 3;	/* srtt = 7/8 + 1/8 */
		s->srtt_ticks   = srtt;
		s->rttvar_ticks = var;
	}
	tcp_reset_rto(s);
}

/* Global ISS counter.  Real TCP picks ISS via a clock-keyed random
 * function (RFC 6528) to avoid sequence-number prediction.  We just
 * monotonically increment; trivial to predict but the network is a
 * tiny local segment of point-to-point links and lo0. */
static uint32_t tcp_iss_next = 0x12345;

static uint32_t alloc_iss(void)
{
	uint32_t v = tcp_iss_next;
	tcp_iss_next += 0x10000;
	return v;
}

static uint16_t tcp_ephemeral_next = 49152;

/* A port for a stream that asks for any: the next of the counter, 49152 to
 * 65535, that no stream has (ADR-0022).  The counter alone gave a port
 * out again after 16384 others, also when a living connection still had
 * it.  0: every one of them is taken. */
static uint16_t alloc_ephemeral_port(void)
{
	for (unsigned tries = 0; tries < 65536u - 49152u; tries++) {
		uint16_t p = tcp_ephemeral_next;
		tcp_ephemeral_next = p == 65535 ? 49152 : (uint16_t)(p + 1);
		if (!tcp_port_in_use(p))
			return p;
	}
	return 0;
}

/* ---- TCP pseudo-header checksum --------------------------------- */
/*
 * RFC 793: checksum covers a 12-byte pseudo-header (src_ip, dst_ip,
 * zero, proto, length) plus the TCP segment.  Pad the segment to
 * an even number of bytes for the one's-complement sum.
 *
 * We reuse ip_checksum's RFC 1071 algorithm by serialising the
 * pseudo-header into a stack buffer and running ip_checksum across
 * pseudo-header + segment via a small "sum two ranges" loop.
 */
static uint16_t tcp_checksum(uint32_t src_ip, uint32_t dst_ip,
                             const void *seg, unsigned seg_len)
{
	uint8_t ph[12];
	ph[0]  = (src_ip >> 24) & 0xff;
	ph[1]  = (src_ip >> 16) & 0xff;
	ph[2]  = (src_ip >>  8) & 0xff;
	ph[3]  = (src_ip      ) & 0xff;
	ph[4]  = (dst_ip >> 24) & 0xff;
	ph[5]  = (dst_ip >> 16) & 0xff;
	ph[6]  = (dst_ip >>  8) & 0xff;
	ph[7]  = (dst_ip      ) & 0xff;
	ph[8]  = 0;
	ph[9]  = IPPROTO_TCP;
	ph[10] = (seg_len >> 8) & 0xff;
	ph[11] =  seg_len       & 0xff;

	/* One's-complement sum over ph + segment.  Pad the segment
	 * with a trailing zero byte if odd-length. */
	uint32_t sum = 0;
	const uint8_t *p = ph;
	for (unsigned i = 0; i < 12; i += 2)
		sum += (uint16_t)((p[i] << 8) | p[i+1]);

	p = (const uint8_t *)seg;
	unsigned i = 0;
	for (; i + 1 < seg_len; i += 2)
		sum += (uint16_t)((p[i] << 8) | p[i+1]);
	if (i < seg_len)
		sum += (uint32_t)(p[i] << 8);

	while (sum >> 16)
		sum = (sum & 0xffff) + (sum >> 16);
	return (uint16_t)~sum;
}

/* ---- IP bind helpers --------------------------------------------- */

static void send_ip_bind(queue_t *rq, uint8_t prim, uint32_t key)
{
	mblk_t *mp = allocb(sizeof(struct ip_bind_meta), 0);
	if (!mp) return;
	mp->b_datap->db_type = M_PROTO;
	struct ip_bind_meta *m = (struct ip_bind_meta *)mp->b_wptr;
	m->prim   = prim;
	m->proto  = IPPROTO_TCP;
	m->_pad[0] = m->_pad[1] = 0;
	m->key    = key;
	mp->b_wptr += sizeof(*m);
	putnext(WR(rq), mp);
}

/* ---- TPI replies up the stream ----------------------------------- */

static void reply_bind_ack(queue_t *rq, uint16_t port)
{
	mblk_t *mp = allocb(sizeof(struct t_tcp_bind_ack), 0);
	if (!mp) return;
	mp->b_datap->db_type = M_PROTO;
	struct t_tcp_bind_ack *a = (struct t_tcp_bind_ack *)mp->b_wptr;
	a->prim    = T_TCP_BIND_ACK;
	a->_pad[0] = 0;
	a->port    = port;
	mp->b_wptr += sizeof(*a);
	putnext(rq, mp);
}

static void reply_bind_nak(queue_t *rq, uint8_t reason)
{
	mblk_t *mp = allocb(sizeof(struct t_tcp_bind_nak), 0);
	if (!mp) return;
	mp->b_datap->db_type = M_PROTO;
	struct t_tcp_bind_nak *n = (struct t_tcp_bind_nak *)mp->b_wptr;
	n->prim    = T_TCP_BIND_NAK;
	n->reason  = reason;
	n->_pad[0] = n->_pad[1] = 0;
	mp->b_wptr += sizeof(*n);
	putnext(rq, mp);
}

static void reply_discon_ind(queue_t *rq, uint8_t reason)
{
	mblk_t *mp = allocb(sizeof(struct t_tcp_discon_ind), 0);
	if (!mp) return;
	mp->b_datap->db_type = M_PROTO;
	struct t_tcp_discon_ind *d = (struct t_tcp_discon_ind *)mp->b_wptr;
	d->prim    = T_TCP_DISCON_IND;
	d->reason  = reason;
	d->_pad[0] = d->_pad[1] = 0;
	mp->b_wptr += sizeof(*d);
	putnext(rq, mp);
}

static void reply_conn_con(queue_t *rq, uint32_t dst_ip, uint16_t dst_port)
{
	mblk_t *mp = allocb(sizeof(struct t_tcp_conn_con), 0);
	if (!mp) return;
	mp->b_datap->db_type = M_PROTO;
	struct t_tcp_conn_con *c = (struct t_tcp_conn_con *)mp->b_wptr;
	c->prim     = T_TCP_CONN_CON;
	c->_pad[0]  = c->_pad[1] = c->_pad[2] = 0;
	c->dst_ip   = dst_ip;
	c->dst_port = dst_port;
	c->_pad2    = 0;
	mp->b_wptr += sizeof(*c);
	putnext(rq, mp);
}

/* Build T_ORDREL_IND ("peer has done its half of the close; you
 * can read remaining buffered bytes but no more will arrive") and
 * deliver UP. */
static void reply_ordrel_ind(queue_t *rq)
{
	mblk_t *mp = allocb(sizeof(struct t_tcp_ordrel_ind), 0);
	if (!mp) return;
	mp->b_datap->db_type = M_PROTO;
	struct t_tcp_ordrel_ind *o =
	    (struct t_tcp_ordrel_ind *)mp->b_wptr;
	o->prim    = T_TCP_ORDREL_IND;
	o->_pad[0] = o->_pad[1] = o->_pad[2] = 0;
	mp->b_wptr += sizeof(*o);
	putnext(rq, mp);
}

/* Build T_CONN_IND ("an inbound connection is pending; send
 * T_CONN_RES to accept it") and deliver UP.  Carries the peer's
 * (src_ip, src_port) so the listener's user can inspect before
 * accepting. */
static void reply_conn_ind(queue_t *rq, uint32_t src_ip, uint16_t src_port)
{
	mblk_t *mp = allocb(sizeof(struct t_tcp_conn_ind), 0);
	if (!mp) return;
	mp->b_datap->db_type = M_PROTO;
	struct t_tcp_conn_ind *i = (struct t_tcp_conn_ind *)mp->b_wptr;
	i->prim     = T_TCP_CONN_IND;
	i->_pad[0]  = i->_pad[1] = i->_pad[2] = 0;
	i->src_ip   = src_ip;
	i->src_port = src_port;
	i->_pad2    = 0;
	mp->b_wptr += sizeof(*i);
	putnext(rq, mp);
}

/* Build T_DATA_IND M_PROTO + M_DATA(payload) and deliver UP to the
 * stream head so the user's getmsg can return both.  -1 without memory:
 * then the segment must not be confirmed, and the peer sends it again. */
static int reply_data_ind(queue_t *rq, const uint8_t *data, unsigned len)
{
	mblk_t *ind     = allocb(sizeof(struct t_tcp_data_ind), 0);
	mblk_t *payload = allocb(len, 0);
	if (!ind || !payload) {
		if (ind)     freeb(ind);
		if (payload) freeb(payload);
		return -1;
	}
	kmemcpy(payload->b_wptr, data, len);
	payload->b_wptr += len;
	ind->b_datap->db_type = M_PROTO;
	struct t_tcp_data_ind *d = (struct t_tcp_data_ind *)ind->b_wptr;
	d->prim    = T_TCP_DATA_IND;
	d->_pad[0] = d->_pad[1] = d->_pad[2] = 0;
	ind->b_wptr += sizeof(*d);
	ind->b_cont  = payload;
	putnext(rq, ind);
	return 0;
}

/* ---- Segment send ------------------------------------------------ */
/*
 * Build a TCP segment (header + optional payload), wrap in M_DATA
 * with IP headroom reserved, and hand off to ip_send.  Payload, if
 * any, is taken from `payload` -- we walk its b_cont chain copying
 * bytes into the contiguous segment buffer (good enough at our
 * scale; zero-copy chains would need ip_wput to handle them).
 * Caller relinquishes ownership of `payload`.
 *
 * SYN and FIN each consume one sequence-number slot (RFC 793 3.2);
 * data consumes its byte count.  All three advance snd_nxt before
 * the segment goes out so the loopback recursion observes the
 * post-send state.
 */
/* T1l: local MSS for a given destination = outgoing netif's MTU
 * minus the IP + minimum-TCP overhead.  Falls back to RFC 879's
 * conservative 536 when we don't know the route yet (e.g. before
 * IP fan-out has linked any netif).  Header options on SYN occupy
 * extra bytes on the SYN segment itself, but the MSS we advertise
 * is the receive-side payload cap on POST-handshake segments
 * (which carry no options), so MTU - IP - TCP_HDR_LEN_MIN is the
 * right denominator. */
static uint16_t tcp_local_mss(uint32_t dst_ip)
{
	struct netif *n = netif_route(dst_ip);
	if (!n) return TCP_MSS_DEFAULT;
	if (n->mtu <= IP_HDR_LEN + TCP_HDR_LEN_MIN) return TCP_MSS_DEFAULT;
	uint32_t mss = (uint32_t)n->mtu - IP_HDR_LEN - TCP_HDR_LEN_MIN;
	if (mss > 0xffffu) mss = 0xffffu;
	return (uint16_t)mss;
}

/* Parsed SYN options the rest of the input path cares about.
 * Holds enough to drive T1l (MSS) and T1m (window scale)
 * negotiation; growth to PAWS / SACK options would extend this
 * struct rather than re-walk. */
struct tcp_syn_options {
	uint16_t mss;		/* 0 = absent or malformed */
	uint8_t  wscale;	/* 0..14, clamped */
	uint8_t  has_wscale;
};

/* Walk the options block of a SYN-bearing segment.  END (kind=0)
 * terminates; NOP (kind=1) is a 1-byte padder; anything else uses
 * the length byte to skip past unknown options.  Caller takes
 * "absent" as "peer didn't advertise" and falls back to defaults. */
static void tcp_parse_syn_options(const uint8_t *opts, unsigned olen,
                                  struct tcp_syn_options *o)
{
	o->mss        = 0;
	o->wscale     = 0;
	o->has_wscale = 0;
	unsigned i = 0;
	while (i < olen) {
		uint8_t kind = opts[i];
		if (kind == TCP_OPT_END) break;
		if (kind == TCP_OPT_NOP) { i++; continue; }
		if (i + 1 >= olen) break;
		uint8_t len = opts[i + 1];
		if (len < 2 || i + len > olen) break;
		if (kind == TCP_OPT_MSS && len == TCP_OPT_MSS_LEN) {
			o->mss = ((uint16_t)opts[i + 2] << 8) | opts[i + 3];
		} else if (kind == TCP_OPT_WSCALE
		        && len == TCP_OPT_WSCALE_LEN) {
			uint8_t shift = opts[i + 2];
			if (shift > TCP_WSCALE_MAX) shift = TCP_WSCALE_MAX;
			o->wscale     = shift;
			o->has_wscale = 1;
		}
		i += len;
	}
}

/* Negotiate effective MSS once both ends have spoken: min of the
 * peer's advertised value and what our outgoing netif can carry.
 * Called once per connection at handshake completion; resizes the
 * congestion window to RFC 6928's IW10 -- min(10*MSS, max(2*MSS,
 * 14600)) -- now that we know the route's real MSS rather than the
 * conservative 536 we started with.  IW10 lets ~14 KB go out in
 * one RTT after handshake, the modern Linux/BSD default. */
static void tcp_negotiate_mss(struct tcp_tcb *s, uint16_t peer_mss)
{
	uint16_t local = tcp_local_mss(s->remote_ip);
	uint16_t eff   = local;
	if (peer_mss && peer_mss < eff) eff = peer_mss;
	if (eff < TCP_MSS_DEFAULT) eff = TCP_MSS_DEFAULT;
	s->mss  = eff;
	s->cwnd = tcp_rfc6928_iw(eff);
}

/* Compute the receive window we should advertise: TCP_RCV_WND_MAX
 * minus whatever bytes are still queued upstream of us (head's
 * sd_rq), since those are bytes the user hasn't read yet.  When the
 * user drains the head, the window naturally re-opens on our next
 * outbound segment.  upper_rq is the TCP module's read queue;
 * upper_rq->q_next is the head's sd_rq (TCP sits at the top of the
 * pushed stack). */
static uint16_t tcp_rcv_window(const struct tcp_tcb *s)
{
	queue_t *uq = s->upper_rq ? s->upper_rq->q_next : NULL;
	size_t used = uq ? uq->q_count : 0;
	if (used >= TCP_RCV_WND_MAX) return 0;
	return (uint16_t)(TCP_RCV_WND_MAX - used);
}

/* Pure emit: build a segment with the given seq + flags + body and
 * push it through ip_send.  No state mutation -- snd_nxt is NOT
 * advanced, RTO is NOT armed.  Used by both the regular send wrapper
 * (which does state updates around it) and the retransmit kthread
 * (which re-sends snd_buf bytes with seq = snd_buf_seq). */
static int tcp_emit_segment(struct tcp_tcb *s, uint32_t seq, uint8_t flags,
                            const void *body, unsigned blen)
{
	uint32_t src_ip = ip_route_src(s->remote_ip);
	if (src_ip == 0) {
		kprintf("tcp: no route to %u.%u.%u.%u\n",
			(s->remote_ip >> 24) & 0xff,
			(s->remote_ip >> 16) & 0xff,
			(s->remote_ip >>  8) & 0xff,
			 s->remote_ip        & 0xff);
		return -1;
	}

	/* T1l/T1m: SYN-bearing segments carry the MSS option; if
	 * window scaling was negotiated, append NOP + WSCALE for a
	 * total of 8 option bytes (4-aligned).  Everything else is
	 * plain (no options). */
	unsigned opt_len = 0;
	if (flags & TCP_FLAG_SYN) {
		opt_len = TCP_OPT_MSS_LEN;
		if (s->ws_active) opt_len += 4;	/* NOP + WSCALE TLV */
	}

	mblk_t *mp = allocb(IP_HDR_LEN + TCP_HDR_LEN_MIN + opt_len + blen, 0);
	if (!mp) return -1;
	mp->b_rptr += IP_HDR_LEN;
	mp->b_wptr  = mp->b_rptr;

	struct tcp_hdr *h = (struct tcp_hdr *)mp->b_wptr;
	h->src_port = htons16(s->local_port);
	h->dst_port = htons16(s->remote_port);
	h->seq      = htonl32(seq);
	h->ack      = htonl32(s->rcv_nxt);
	h->data_off = ((TCP_HDR_LEN_MIN + opt_len) / 4) << 4;
	h->flags    = flags;
	h->window   = htons16(tcp_rcv_window(s));
	h->checksum = 0;
	h->urg_ptr  = 0;
	mp->b_wptr += TCP_HDR_LEN_MIN;

	if (opt_len) {
		uint16_t mss_val = tcp_local_mss(s->remote_ip);
		uint8_t *o = mp->b_wptr;
		o[0] = TCP_OPT_MSS;
		o[1] = TCP_OPT_MSS_LEN;
		o[2] = (mss_val >> 8) & 0xff;
		o[3] =  mss_val       & 0xff;
		o += TCP_OPT_MSS_LEN;
		if (s->ws_active) {
			o[0] = TCP_OPT_NOP;
			o[1] = TCP_OPT_WSCALE;
			o[2] = TCP_OPT_WSCALE_LEN;
			o[3] = TCP_LOCAL_WSCALE;
			o += 4;
		}
		mp->b_wptr += opt_len;
	}

	if (blen > 0 && body) {
		kmemcpy(mp->b_wptr, body, blen);
		mp->b_wptr += blen;
	}

	unsigned seg_len = TCP_HDR_LEN_MIN + opt_len + blen;
	uint16_t cs = tcp_checksum(src_ip, s->remote_ip, h, seg_len);
	h->checksum = htons16(cs);

	return tcp_ip_send(s->remote_ip, mp);
}

/* Regular send wrapper: build segment from mblk payload + advance
 * snd_nxt + arm RTO when the segment carries SYN, FIN, or data.
 * Frees the payload mblk (canonical bytes for data live in snd_buf;
 * the caller passes a fresh copy of just the bytes being newly
 * sent). */
static int tcp_send_segment(struct tcp_tcb *s, uint8_t flags,
                            mblk_t *payload)
{
	unsigned plen = payload ? (unsigned)msgdsize(payload) : 0;
	uint32_t src_ip = ip_route_src(s->remote_ip);
	if (src_ip == 0) {
		if (payload) freemsg(payload);
		kprintf("tcp: no route to %u.%u.%u.%u\n",
			(s->remote_ip >> 24) & 0xff,
			(s->remote_ip >> 16) & 0xff,
			(s->remote_ip >>  8) & 0xff,
			 s->remote_ip        & 0xff);
		return -1;
	}

	/* T1l/T1m: SYN-bearing segments carry MSS (+ WSCALE if active). */
	unsigned opt_len = 0;
	if (flags & TCP_FLAG_SYN) {
		opt_len = TCP_OPT_MSS_LEN;
		if (s->ws_active) opt_len += 4;
	}

	mblk_t *mp = allocb(IP_HDR_LEN + TCP_HDR_LEN_MIN + opt_len + plen, 0);
	if (!mp) {
		if (payload) freemsg(payload);
		return -1;
	}
	mp->b_rptr += IP_HDR_LEN;
	mp->b_wptr  = mp->b_rptr;

	struct tcp_hdr *h = (struct tcp_hdr *)mp->b_wptr;
	h->src_port = htons16(s->local_port);
	h->dst_port = htons16(s->remote_port);
	h->seq      = htonl32(s->snd_nxt);
	h->ack      = htonl32(s->rcv_nxt);
	h->data_off = ((TCP_HDR_LEN_MIN + opt_len) / 4) << 4;
	h->flags    = flags;
	h->window   = htons16(tcp_rcv_window(s));
	h->checksum = 0;
	h->urg_ptr  = 0;
	mp->b_wptr += TCP_HDR_LEN_MIN;

	if (opt_len) {
		uint16_t mss_val = tcp_local_mss(s->remote_ip);
		uint8_t *o = mp->b_wptr;
		o[0] = TCP_OPT_MSS;
		o[1] = TCP_OPT_MSS_LEN;
		o[2] = (mss_val >> 8) & 0xff;
		o[3] =  mss_val       & 0xff;
		o += TCP_OPT_MSS_LEN;
		if (s->ws_active) {
			o[0] = TCP_OPT_NOP;
			o[1] = TCP_OPT_WSCALE;
			o[2] = TCP_OPT_WSCALE_LEN;
			o[3] = TCP_LOCAL_WSCALE;
			o += 4;
		}
		mp->b_wptr += opt_len;
	}

	if (payload) {
		for (mblk_t *m = payload; m; m = m->b_cont) {
			unsigned n = (unsigned)(m->b_wptr - m->b_rptr);
			if (n == 0) continue;
			kmemcpy(mp->b_wptr, m->b_rptr, n);
			mp->b_wptr += n;
		}
		freemsg(payload);
	}

	unsigned seg_len = TCP_HDR_LEN_MIN + opt_len + plen;
	uint16_t cs = tcp_checksum(src_ip, s->remote_ip, h, seg_len);
	h->checksum = htons16(cs);

	if (flags & TCP_FLAG_SYN) s->snd_nxt += 1;
	if (flags & TCP_FLAG_FIN) s->snd_nxt += 1;
	s->snd_nxt += plen;

	/* Arm RTO whenever the segment occupies sequence space: SYN, FIN,
	 * or data.  Pure ACKs don't need retransmit -- if the peer didn't
	 * see our ACK, they'll re-send their data, and tcp_input
	 * answers that. */
	if ((flags & (TCP_FLAG_SYN | TCP_FLAG_FIN)) || plen > 0)
		tcp_arm_rto(s, flags);

	return tcp_ip_send(s->remote_ip, mp);
}

/* ---- Congestion control + segmentation -------------------------- */

/* RFC 5681 cwnd update on every ACK that advances snd_una.  Slow
 * start below ssthresh (cwnd += MSS per ACK -> doubles per RTT),
 * congestion avoidance above (cwnd += MSS*MSS/cwnd per ACK -> +1 MSS
 * per RTT).  The CA form is rounded to avoid losing fractional MSS
 * over long flows. */
static void tcp_cwnd_on_ack(struct tcp_tcb *s, uint32_t acked)
{
	(void)acked;	/* RFC 5681 increments per ACK, not per byte */
	if (s->cwnd < s->ssthresh) {
		s->cwnd += s->mss;
	} else {
		uint32_t incr = ((uint32_t)s->mss * s->mss + s->cwnd / 2)
		              / s->cwnd;
		if (incr == 0) incr = 1;
		s->cwnd += incr;
	}
}

/* RFC 5681 sec 3.1: RTO-driven multiplicative decrease. */
static void tcp_cwnd_on_rto(struct tcp_tcb *s)
{
	uint32_t flight = s->snd_nxt - s->snd_una;
	uint32_t half   = flight / 2;
	if (half < 2u * s->mss) half = 2u * s->mss;
	s->ssthresh = half;
	s->cwnd     = s->mss;
}

static uint32_t tcp_buffered(const struct tcp_tcb *s)
{
	uint32_t n = 0;
	for (const mblk_t *m = s->snd_buf; m; m = m->b_cont)
		n += (uint32_t)(m->b_wptr - m->b_rptr);
	return n;
}

/* The bytes of snd_buf that have not been sent once. */
static uint32_t tcp_unsent(const struct tcp_tcb *s)
{
	return s->snd_buf ? tcp_buffered(s) - (s->snd_nxt - s->snd_buf_seq) : 0;
}

/* Send `len` bytes of snd_buf, from the byte `from` on. */
static __attribute__((noinline))
int tcp_send_from_buf(struct tcp_tcb *s, uint32_t from, uint32_t len)
{
	unsigned char seg_data[1500];
	uint32_t seq = s->snd_buf_seq + from;
	unsigned gathered = 0;
	if (len > sizeof(seg_data)) len = sizeof(seg_data);
	for (mblk_t *m = s->snd_buf; m && gathered < len; m = m->b_cont) {
		unsigned n = (unsigned)(m->b_wptr - m->b_rptr);
		if (from >= n) { from -= n; continue; }
		unsigned take = n - from < len - gathered ? n - from : len - gathered;
		kmemcpy(seg_data + gathered, m->b_rptr + from, take);
		gathered += take;
		from = 0;
	}
	if (tcp_emit_segment(s, seq, TCP_FLAG_ACK | TCP_FLAG_PSH, seg_data, gathered) < 0)
		return -1;
	return (int)gathered;
}

/* Send the oldest thing again that the peer has not confirmed: data, or a SYN or
 * FIN when there is no data before it.  snd_nxt stays.  IRQs masked. */
static void tcp_resend(struct tcp_tcb *s)
{
	if (s->snd_buf) {
		/* Not more than was sent, or the peer confirms what we do not
		 * know of. */
		uint32_t len = s->snd_nxt - s->snd_buf_seq;
		if (len > s->mss) len = s->mss;
		if (len) {
			tcp_count(&tcp_seg_counts.again);
			(void)tcp_send_from_buf(s, 0, len);
		}
	} else if (s->pending_flags & (TCP_FLAG_SYN | TCP_FLAG_FIN)) {
		tcp_count(&tcp_seg_counts.again);
		(void)tcp_emit_segment(s, s->snd_una, s->pending_flags, NULL, 0);
	}
}

/* Flow control towards the program: after a send, an ACK, and every tick, so
 * that nobody waits for a connection that has gone.  IRQs masked. */
static void tcp_flow(struct tcp_tcb *s)
{
	if (!s->upper_rq) return;
	queue_t *wq = WR(s->upper_rq);
	uint32_t n = s->state == TCPS_ESTABLISHED || s->state == TCPS_CLOSE_WAIT
	           ? tcp_buffered(s) : 0;
	if (n > TCP_SND_HIWAT)       wq->q_flag |= QFULL;
	else if (n <= TCP_SND_LOWAT && (wq->q_flag & QFULL)) {
		wq->q_flag &= ~QFULL;
		if (wq->q_flag & QWANTW) backenable(wq);
	}
}

/* Our side has finished: the FIN, behind everything there is to send. */
static void tcp_send_fin(struct tcp_tcb *s)
{
	s->fin_wanted = 0;
	s->state = s->state == TCPS_CLOSE_WAIT ? TCPS_LAST_ACK : TCPS_FIN_WAIT_1;
	(void)tcp_send_segment(s, TCP_FLAG_ACK | TCP_FLAG_FIN, NULL);
}

/* Try to ship snd_buf bytes that are queued past snd_nxt, in
 * MSS-sized chunks, until cwnd or snd_wnd run out.  Called from
 * handle_data_req (after appending) and the ACK trim path (after
 * inflight shrinks / cwnd grows).
 *
 * Re-entry: the very first emit triggers lo0's synchronous loopback
 * -> peer ACK -> our ACK path -> tcp_try_send_pending again.  We
 * guard with s->in_send so the recursive call is a no-op; the outer
 * loop sees the freed cwnd room once the recursion unwinds. */
static void tcp_try_send_pending(struct tcp_tcb *s)
{
	if (s->in_send) return;
	if (s->state != TCPS_ESTABLISHED
	 && s->state != TCPS_CLOSE_WAIT) return;
	s->in_send = 1;
	for (;;) {
		if (!s->snd_buf) break;
		/* Count total bytes across the snd_buf chain. */
		uint32_t buf_used = tcp_buffered(s);
		uint32_t sent = s->snd_nxt - s->snd_buf_seq;
		if (sent >= buf_used) break;	/* nothing new to send */
		uint32_t unsent = buf_used - sent;

		uint32_t inflight = s->snd_nxt - s->snd_una;
		uint32_t cwnd_room = s->cwnd > inflight
		                     ? (s->cwnd - inflight) : 0;
		uint32_t wnd_room  = s->snd_wnd > inflight
		                     ? ((uint32_t)s->snd_wnd - inflight) : 0;
		uint32_t room = cwnd_room < wnd_room ? cwnd_room : wnd_room;
		if (room == 0) {
			if (inflight == 0 && s->rto_expires == 0) {
				tcp_arm_rto(s, TCP_FLAG_ACK | TCP_FLAG_PSH);
				s->probing = 1;
			}
			break;
		}

		uint32_t chunk = unsent < room ? unsent : room;
		if (chunk > s->mss) chunk = s->mss;

		/* Counted as sent, and the timer started, before the segment
		 * goes to IP, as for a SYN and a FIN (ADR-0026; 4.2BSD's
		 * tcp_output has this order).  On lo0 the peer's confirmation
		 * is here before the send returns.  Counted after, it confirmed
		 * bytes that were not counted yet, and the timer ran on with
		 * nothing on the way.  When the send fails the bytes stay in
		 * snd_buf, and the timer sends them. */
		s->snd_nxt += chunk;
		if (s->rto_expires == 0)
			tcp_arm_rto(s, TCP_FLAG_ACK | TCP_FLAG_PSH);
		if (tcp_send_from_buf(s, sent, chunk) < 0) break;
	}
	s->in_send = 0;
	if (s->fin_wanted && !tcp_unsent(s))
		tcp_send_fin(s);
	tcp_flow(s);
}

/* ---- Inbound segment processing --------------------------------- */

static void tcp_input(uint32_t src_ip, uint32_t dst_ip, mblk_t *body)
{
	tcp_count(&tcp_seg_counts.in);
	unsigned len = (unsigned)(body->b_wptr - body->b_rptr);
	if (len < TCP_HDR_LEN_MIN) {
		freemsg(body);
		return;
	}
	struct tcp_hdr *h = (struct tcp_hdr *)body->b_rptr;
	unsigned hl = (unsigned)((h->data_off >> 4) * 4);
	if (hl < TCP_HDR_LEN_MIN || hl > len) {
		freemsg(body);
		return;
	}

	/* Verify checksum -- if peer set it.  Our outgoing always sets;
	 * we accept zero as "checksum not computed" for robustness. */
	uint16_t pkt_cs = h->checksum;
	if (pkt_cs != 0) {
		uint16_t saved = h->checksum;
		h->checksum = 0;
		uint16_t want = tcp_checksum(src_ip, dst_ip, h, len);
		h->checksum = saved;
		if (want != ntohs16(saved)) {
			net_drop_counts.tcp_badcsum++;
			freemsg(body);
			return;
		}
	}

	uint16_t sport = ntohs16(h->src_port);
	uint16_t dport = ntohs16(h->dst_port);
	uint32_t seg_seq = ntohl32(h->seq);
	uint32_t seg_ack = ntohl32(h->ack);
	uint8_t  flags   = h->flags;

	/* Whose the segment is (ADR-0022).  IP hands every TCP packet over
	 * once, and the four numbers say which stream it is for.  Before,
	 * IP gave a copy to every stream that had bound a port, each looked
	 * whether the port was its own, and a listener passed on what was
	 * for a connection that it had accepted. */
	struct tcp_tcb *s = tcp_lookup(dst_ip, dport, src_ip, sport);
	if (!s) {
		/* Nobody.  RFC 793 says answer a connection attempt with a
		 * RST ("connection refused") instead of the silent black
		 * hole that leaves scanners (and legit clients) hanging.
		 * One caller gets no answer, as before and as in 4.3BSD:
		 * the caller of a port that a stream has bound and does
		 * nothing with yet.  That stream will listen or connect
		 * soon, and the caller's next SYN finds it. */
		struct tcp_tcb *owner = tcp_port_owner(dport);
		if ((flags & TCP_FLAG_SYN) && !(flags & TCP_FLAG_RST)
		    && !(owner && owner->state == TCPS_BOUND))
			tcp_rst_closed(src_ip, dst_ip, h, len);
		freemsg(body);
		return;
	}
	queue_t *q = s->upper_rq;

	/* A listener gets what belongs to no connection, and only a SYN
	 * is for it.  A RST from a peer in its queue says that the peer
	 * has given up: forget it. */
	if (s->state == TCPS_LISTEN && !(flags & TCP_FLAG_SYN)) {
		int n = flags & TCP_FLAG_RST
		      ? tcp_find_pending(s, src_ip, sport) : -1;
		if (n >= 0) {
			for (; n + 1 < s->pending_count; n++)
				s->pending_q[(s->pending_head + n) % TCP_LISTEN_BACKLOG] =
				    s->pending_q[(s->pending_head + n + 1) % TCP_LISTEN_BACKLOG];
			s->pending_count--;
		}
		freemsg(body);
		return;
	}

	/* Track the peer's advertised receive window on every segment
	 * destined for this TCB.  handle_data_req honours it as the
	 * upper bound on outstanding bytes.  Skip on LISTEN (the
	 * listener never sends data; the child reads the window from
	 * the ACK that completes its handshake).  T1m: scale by the
	 * peer's WS shift -- on a SYN there's no scaling yet
	 * (snd_wnd_shift = 0 for the initial SYN-ACK), but every
	 * post-handshake segment is interpreted scaled. */
	uint32_t old_wnd = s->snd_wnd;
	if (s->state == TCPS_SYN_SENT
	 || (s->state != TCPS_LISTEN && !(flags & TCP_FLAG_SYN))) {
		uint32_t w = (uint32_t)ntohs16(h->window);
		if (!(flags & TCP_FLAG_SYN))
			w <<= s->snd_wnd_shift;
		s->snd_wnd = w;
	}

	switch (s->state) {
	case TCPS_SYN_SENT:
		/* Refused.  Only with a confirmation of our SYN, or an old RST
		 * could end the attempt (RFC 793 p. 66). */
		if (flags & TCP_FLAG_RST) {
			if ((flags & TCP_FLAG_ACK) && seg_ack == s->snd_nxt
			 && src_ip == s->remote_ip && sport == s->remote_port) {
				tcp_cancel_rto(s);
				s->state = TCPS_CLOSED;
				reply_discon_ind(q, TCP_DISCON_REASON_REFUSED);
			}
			break;
		}
		/* Expecting SYN+ACK (passive simultaneous-open simplified).
		 *
		 * State transitions are updated BEFORE tcp_send_segment so
		 * that lo0's synchronous loopback (which re-enters
		 * tcp_rq_putp inside the send call) sees the post-transition
		 * state.  Otherwise the recursive callback observes stale
		 * state and drops the response that would've completed the
		 * handshake. */
		if ((flags & (TCP_FLAG_SYN | TCP_FLAG_ACK))
		      == (TCP_FLAG_SYN | TCP_FLAG_ACK)
		 && seg_ack == s->snd_nxt
		 && src_ip == s->remote_ip
		 && sport  == s->remote_port) {
			/* SYN got ACK'd: cancel RTO, sample RTT, learn IRS. */
			if (s->retransmit_count == 0)
				tcp_update_rtt(s,
				    tcp_tick_counter - s->send_tick);
			tcp_cancel_rto(s);
			/* T1l/T1m: parse peer's SYN-ACK options.  WSCALE
			 * stays in effect only if peer echoed it; we'd
			 * already offered ws_active=1 at handle_conn_req
			 * time but if peer's SYN-ACK is silent we MUST
			 * clear (RFC 7323 sec 2.2). */
			struct tcp_syn_options sopts;
			if (hl > TCP_HDR_LEN_MIN) {
				tcp_parse_syn_options(
				    body->b_rptr + TCP_HDR_LEN_MIN,
				    hl - TCP_HDR_LEN_MIN, &sopts);
			} else {
				sopts.mss = 0;
				sopts.wscale = 0;
				sopts.has_wscale = 0;
			}
			tcp_negotiate_mss(s, sopts.mss);
			if (sopts.has_wscale) {
				s->snd_wnd_shift = sopts.wscale;
			} else {
				s->snd_wnd_shift = 0;
				s->ws_active     = 0;
			}
			s->rcv_irs = seg_seq;
			s->rcv_nxt = seg_seq + 1;
			s->snd_una = seg_ack;
			if (!s->local_ip)
				s->local_ip = dst_ip;
			s->state   = TCPS_ESTABLISHED;
			(void)tcp_send_segment(s, TCP_FLAG_ACK, NULL);
			reply_conn_con(q, src_ip, sport);
		}
		break;

	case TCPS_BOUND:
		/* T1d: a bound-but-not-listening socket silently drops
		 * SYNs.  User must explicitly T_LISTEN_REQ to accept
		 * incoming connections. */
		break;

	case TCPS_LISTEN:
		/* T1d.5: append the SYN to the backlog ring + fire
		 * T_CONN_IND.  User sends T_CONN_RES (with a fresh fd in
		 * `responding_fd`) to accept; that pops the head pending
		 * entry into the new TCB and sends SYN-ACK from there.
		 * The listener stays in LISTEN, so concurrent inbound
		 * connections each get their own slot until the ring is
		 * full (then we silently drop -- peer will retransmit). */
		if (flags & TCP_FLAG_SYN) {
			/* A peer that has no answer yet sends its SYN again,
			 * and that is still one connection.  Each repetition
			 * used to get a slot of its own: they filled the queue
			 * with connections that did not exist, and whoever
			 * accepts waited for each of them until its timeout. */
			if (tcp_find_pending(s, src_ip, sport) >= 0) break;
			if (s->pending_count >= TCP_LISTEN_BACKLOG) break;
			int slot = (s->pending_head + s->pending_count)
			           % TCP_LISTEN_BACKLOG;
			s->pending_q[slot].remote_ip   = src_ip;
			s->pending_q[slot].local_ip    = dst_ip;
			s->pending_q[slot].remote_port = sport;
			s->pending_q[slot].irs         = seg_seq;
			/* T1l/T1m: stash peer's MSS + WSCALE so
			 * tcp_accept_into can finish negotiation when
			 * the user accepts.  Defaults if no options. */
			struct tcp_syn_options sopts;
			if (hl > TCP_HDR_LEN_MIN) {
				tcp_parse_syn_options(
				    body->b_rptr + TCP_HDR_LEN_MIN,
				    hl - TCP_HDR_LEN_MIN, &sopts);
			} else {
				sopts.mss = 0;
				sopts.wscale = 0;
				sopts.has_wscale = 0;
			}
			s->pending_q[slot].peer_mss    = sopts.mss;
			s->pending_q[slot].peer_wscale = sopts.wscale;
			s->pending_q[slot].has_wscale  = sopts.has_wscale;
			s->pending_count++;
			reply_conn_ind(q, src_ip, sport);
		}
		break;

	case TCPS_SYN_RECEIVED:
		/* The peer does not know this connection any more: do not
		 * let whoever accepts wait for it. */
		if ((flags & TCP_FLAG_RST) && src_ip == s->remote_ip
		 && sport == s->remote_port && seg_seq == s->rcv_nxt) {
			tcp_cancel_rto(s);
			s->state = TCPS_CLOSED;
			reply_discon_ind(q, TCP_DISCON_REASON_RESET);
			break;
		}
		/* The same SYN again: our answer got lost. */
		if (flags & TCP_FLAG_SYN) {
			if (seg_seq == s->rcv_irs && src_ip == s->remote_ip
			 && sport == s->remote_port)
				(void)tcp_emit_segment(s, s->snd_iss,
				    TCP_FLAG_SYN | TCP_FLAG_ACK, NULL, 0);
			break;
		}
		/* Expecting ACK for our SYN. */
		if (!((flags & TCP_FLAG_ACK)
		 && seg_ack == s->snd_nxt
		 && src_ip == s->remote_ip
		 && sport  == s->remote_port))
			break;
		if (s->retransmit_count == 0)
			tcp_update_rtt(s, tcp_tick_counter - s->send_tick);
		tcp_cancel_rto(s);
		s->snd_una = seg_ack;
		s->state   = TCPS_ESTABLISHED;
		reply_conn_con(q, src_ip, sport);
		/* The ACK itself may have got lost, and this is the data or the
		 * FIN that came after it. */
		__attribute__((fallthrough));

	case TCPS_ESTABLISHED:
	case TCPS_FIN_WAIT_1:
	case TCPS_FIN_WAIT_2:
	case TCPS_CLOSE_WAIT:
	case TCPS_CLOSING:
	case TCPS_LAST_ACK: {
		/* Verify the segment belongs to this connection. */
		if (src_ip != s->remote_ip || sport != s->remote_port)
			break;

		/* RST in any post-handshake state aborts the connection. */
		if (flags & TCP_FLAG_RST) {
			s->state = TCPS_CLOSED;
			reply_discon_ind(q, TCP_DISCON_REASON_RESET);
			break;
		}

		/* A SYN here is an old one, so tell the peer where we are.  When
		 * it repeats its SYN+ACK, that is the ACK it has missed.  When it
		 * has started again and forgotten us, it answers with a RST. */
		if (flags & TCP_FLAG_SYN) {
			(void)tcp_send_segment(s, TCP_FLAG_ACK, NULL);
			break;
		}

		/* Hoist data_len computation -- dup-ACK detection below
		 * needs to know if this segment is data-bearing. */
		unsigned data_len = len - hl;

		/* Piggybacked ACK: advance snd_una if seg_ack is newer.
		 * Compare via int32 subtraction so wraparound is handled
		 * the canonical RFC 793 way. */
		if (flags & TCP_FLAG_ACK) {
			/* A confirmation of bytes that were never sent (RFC 793;
			 * ADR-0026).  As 4.2BSD does at dropafterack: nothing of
			 * the segment is taken, not its window either, and when
			 * it has data or a FIN we say where we are.  The one byte
			 * of a window probe is not in snd_nxt (ADR-0012). */
			if ((int32_t)(seg_ack - (s->snd_nxt + (s->probing ? 1 : 0))) > 0) {
				s->snd_wnd = old_wnd;
				if (data_len || (flags & TCP_FLAG_FIN))
					(void)tcp_send_segment(s, TCP_FLAG_ACK, NULL);
				break;
			}
			if (s->probing) {
				s->retransmit_count = 0;	/* it is still there */
				if (seg_ack == s->snd_nxt + 1) s->snd_nxt++;
				if (s->snd_wnd) {
					tcp_cancel_rto(s);
					tcp_reset_rto(s);
				}
			} else if (s->snd_wnd == 0 && s->retransmit_count > 1) {
				s->retransmit_count = 1;	/* full, but still there */
			}
			if ((int32_t)(seg_ack - s->snd_una) > 0) {
				uint32_t acked = seg_ack - s->snd_una;
				s->snd_una = seg_ack;
				/* T1k: an ACK of everything that was on the way
				 * exits recovery.  Deflate cwnd back to ssthresh
				 * (the pre-loss working point) before the
				 * cwnd_on_ack growth step nudges it up. */
				int partly = s->recovering
				          && (int32_t)(seg_ack - s->recover) < 0;
				if (s->dup_ack_count >= 3)
					s->cwnd = s->ssthresh;
				s->dup_ack_count = 0;
				if (!partly) s->recovering = 0;
				tcp_reset_rto(s);
				/* T1j: cwnd update on every ACK that
				 * advances snd_una -- slow start /
				 * congestion avoidance per RFC 5681. */
				tcp_cwnd_on_ack(s, acked);
				/* T1g: trim ACK'd bytes from snd_buf.
				 * Cancel RTO when fully drained AND there
				 * are no unsent bytes left; otherwise reset
				 * so the remaining data has its own RTO. */
				if (s->snd_buf) {
					unsigned buf_len = 0;
					for (mblk_t *m = s->snd_buf; m; m = m->b_cont)
						buf_len += (unsigned)(m->b_wptr - m->b_rptr);
					unsigned sent_left = s->snd_nxt - s->snd_buf_seq;
					if (acked >= buf_len) {
						freemsg(s->snd_buf);
						s->snd_buf     = NULL;
						s->snd_buf_seq = 0;
						if (s->retransmit_count == 0)
							tcp_update_rtt(s,
							    tcp_tick_counter
							    - s->send_tick);
						/* What is left is our FIN, and that
						 * can get lost too. */
						if (s->snd_nxt != s->snd_una)
							tcp_arm_rto(s, s->pending_flags);
						else
							tcp_cancel_rto(s);
					} else {
						/* Walk chain, freeing fully-ACK'd mblks;
						 * partial ACK into the head just advances
						 * b_rptr. */
						unsigned to_trim = acked;
						while (to_trim > 0 && s->snd_buf) {
							unsigned n = (unsigned)
							    (s->snd_buf->b_wptr
							     - s->snd_buf->b_rptr);
							if (to_trim >= n) {
								mblk_t *next = s->snd_buf->b_cont;
								s->snd_buf->b_cont = NULL;
								freeb(s->snd_buf);
								s->snd_buf = next;
								s->snd_buf_seq += n;
								to_trim -= n;
							} else {
								s->snd_buf->b_rptr += to_trim;
								s->snd_buf_seq += to_trim;
								to_trim = 0;
							}
						}
						sent_left -= acked;
						if (sent_left > 0) {
							/* Partial ACK on
							 * still-in-flight data:
							 * reset RTO for the
							 * remaining bytes. */
							s->rto_expires = tcp_tick_counter
							               + s->rto_ticks;
							s->send_tick = tcp_tick_counter;
							s->retransmit_count = 0;
						} else {
							/* All sent bytes ACK'd
							 * but more queued waiting
							 * for cwnd to open --
							 * try_send below picks
							 * them up. */
							tcp_cancel_rto(s);
						}
					}
				}
				if (partly && s->snd_nxt != s->snd_una)
					tcp_resend(s);
				/* Newly opened cwnd/snd_wnd: ship any bytes
				 * that were queued waiting for room. */
				tcp_try_send_pending(s);
			} else if (seg_ack == s->snd_una
			        && data_len == 0
			        && s->snd_wnd == old_wnd
			        && !(flags & TCP_FLAG_FIN)
			        && s->snd_buf
			        && s->snd_nxt != s->snd_una) {
				/* T1k duplicate ACK (RFC 5681 sec 3.2).
				 * Peer is telling us they're still waiting
				 * for the byte at snd_una -- something
				 * after it arrived, advanced their rcv
				 * out-of-order, but the head segment
				 * itself is missing.  Count them; at 3
				 * we treat it as a confirmed loss
				 * signal and fast-retransmit. */
				s->dup_ack_count++;
				if (s->dup_ack_count == 3 && !s->recovering) {
					uint32_t flight = s->snd_nxt - s->snd_una;
					uint32_t half   = flight / 2;
					if (half < 2u * s->mss) half = 2u * s->mss;
					s->ssthresh = half;
					/* Inflate by 3*MSS: each of the 3 dup
					 * ACKs signals one segment that left
					 * the network. */
					s->cwnd = s->ssthresh + 3u * s->mss;
					s->recovering = 1;
					s->recover    = s->snd_nxt;
					tcp_resend(s);
				} else if (s->dup_ack_count > 3) {
					/* Each additional dup ACK inflates
					 * cwnd by one MSS -- another segment
					 * has reached the peer.  Try to send
					 * new data into the freed window. */
					s->cwnd += s->mss;
					tcp_try_send_pending(s);
				}
			} else if (s->snd_wnd > old_wnd) {
				/* Nothing new is confirmed, but there is room again. */
				tcp_try_send_pending(s);
			}
			/* State-machine effects of the ACK depend on the
			 * current state. */
			if (s->state == TCPS_FIN_WAIT_1
			 && s->snd_una == s->snd_nxt) {
				/* Our FIN got ACK'd; peer hasn't FIN'd yet. */
				if (s->retransmit_count == 0)
					tcp_update_rtt(s,
					    tcp_tick_counter - s->send_tick);
				tcp_cancel_rto(s);
				s->state = TCPS_FIN_WAIT_2;
			} else if (s->state == TCPS_CLOSING
			        && s->snd_una == s->snd_nxt) {
				/* Simultaneous close: we'd entered CLOSING
				 * when our FIN crossed peer's FIN in flight,
				 * still waiting for our FIN to be ACK'd.
				 * Now it is -- go to TIME_WAIT for the 2*MSL
				 * sweep. */
				if (s->retransmit_count == 0)
					tcp_update_rtt(s,
					    tcp_tick_counter - s->send_tick);
				tcp_enter_time_wait(s);
			} else if (s->state == TCPS_LAST_ACK
			        && s->snd_una == s->snd_nxt) {
				/* Our FIN (sent in response to peer's FIN)
				 * is now ACK'd.  Connection fully closed. */
				if (s->retransmit_count == 0)
					tcp_update_rtt(s,
					    tcp_tick_counter - s->send_tick);
				tcp_cancel_rto(s);
				s->state = TCPS_CLOSED;
			}
		}

		/* What the segment has for us: data, and a FIN, which counts as
		 * one byte.  If the next one we want is not in it, it is late or
		 * early, and we drop it and say again where we are (RFC 793 p. 69,
		 * RFC 5681 sec 3.2).  Late: our ACK got lost.  Early: one is
		 * missing, and the third such answer makes the peer send it at
		 * once.  An empty segment gets no answer here, or two sides could
		 * go on answering each other for ever (ADR-0010).  Except one that
		 * is exactly one byte late: so Linux and BSD ask whether there is
		 * room, or whether we are still there.  Our answer is not such a
		 * segment (ADR-0012). */
		unsigned fin = flags & TCP_FLAG_FIN ? 1 : 0;
		if (data_len + fin == 0) {
			if (seg_seq == s->rcv_nxt - 1)
				(void)tcp_send_segment(s, TCP_FLAG_ACK, NULL);
			break;
		}
		uint32_t have = s->rcv_nxt - seg_seq;	/* of it, we have */
		if (have >= data_len + fin) {		/* early: a huge number */
			(void)tcp_send_segment(s, TCP_FLAG_ACK, NULL);
			break;
		}
		data_len -= have;

		/* Data: also after our own FIN, the peer may go on.  Deliver
		 * upstream FIRST, so that the ACK's advertised window already
		 * accounts for the just-queued bytes. */
		if (data_len > 0) {
			if (reply_data_ind(q, body->b_rptr + hl + have, data_len) < 0)
				break;
			/* State-update before ACK send -- lo0 sync trap from T1b. */
			s->rcv_nxt += data_len;
			if (!fin) (void)tcp_send_segment(s, TCP_FLAG_ACK, NULL);
		}

		/* FIN: consumes one sequence slot and triggers half-close
		 * on our side. */
		if (fin) {
			s->rcv_nxt += 1;
			/* T1i: state-update before send (lo0 sync).  RFC 793
			 * full graph:
			 *   ESTABLISHED + FIN              -> CLOSE_WAIT
			 *   FIN_WAIT_1  + FIN  (our FIN ACK'd above)
			 *                                  -> TIME_WAIT
			 *   FIN_WAIT_1  + FIN  (our FIN still in flight)
			 *                                  -> CLOSING
			 *   FIN_WAIT_2  + FIN              -> TIME_WAIT
			 * The ACK path above already turned FIN_WAIT_1 into
			 * FIN_WAIT_2 if the segment ACK'd our FIN, so by the
			 * time we get here state==FIN_WAIT_1 means our FIN
			 * is still unACK'd -> CLOSING. */
			enum tcp_state prev = s->state;
			if (prev == TCPS_ESTABLISHED)
				s->state = TCPS_CLOSE_WAIT;
			else if (prev == TCPS_FIN_WAIT_1)
				s->state = TCPS_CLOSING;
			else if (prev == TCPS_FIN_WAIT_2)
				tcp_enter_time_wait(s);
			(void)tcp_send_segment(s, TCP_FLAG_ACK, NULL);
			/* T_ORDREL_IND fires on every FIN we accept,
			 * regardless of our state.  Even if we already
			 * issued T_ORDREL_REQ ourselves (FIN_WAIT_*), the
			 * user benefits from the "peer is done sending"
			 * signal -- it means the connection is fully
			 * closed, no need to wait further. */
			reply_ordrel_ind(q);
		}
		break;
	}

	case TCPS_TIME_WAIT:
		/* 2*MSL sweep.  Peer may retransmit their FIN if our final
		 * ACK was lost -- re-send the ACK so they tear down too.
		 * The FIN may come with data that we have as well.  The
		 * 2*MSL clock is NOT reset here: a flood of retransmits
		 * would extend TIME_WAIT indefinitely otherwise. */
		if (!(flags & TCP_FLAG_RST)
		    && (len > hl || (flags & (TCP_FLAG_FIN | TCP_FLAG_SYN)))
		    && src_ip == s->remote_ip && sport == s->remote_port) {
			(void)tcp_send_segment(s, TCP_FLAG_ACK, NULL);
		}
		break;

	default:
		break;
	}
	freemsg(body);
}

/* ---- qopen / qclose ---------------------------------------------- */

/* Refuse everybody in the listener's queue.  The RST has to confirm the peer's
 * SYN, or the peer must not believe it. */
static void tcp_refuse_pending(struct tcp_tcb *s)
{
	while (s->pending_count > 0) {
		int h = s->pending_head;
		s->remote_ip   = s->pending_q[h].remote_ip;
		s->remote_port = s->pending_q[h].remote_port;
		s->rcv_nxt     = s->pending_q[h].irs + 1;
		(void)tcp_send_segment(s, TCP_FLAG_RST | TCP_FLAG_ACK, NULL);
		s->pending_head = (h + 1) % TCP_LISTEN_BACKLOG;
		s->pending_count--;
	}
	s->remote_ip   = 0;
	s->remote_port = 0;
}

/* Stream-head drain callback: fires after the user has consumed
 * bytes from sd_rq.  We send a pure ACK so the peer sees the
 * freshly-reopened receive window.  Without this notification
 * the sender stalls indefinitely once our queue fills to
 * TCP_RCV_WND_MAX -- the canonical "FTP STOR cliff at ~5 KB" bug. */
static void tcp_on_user_drain(struct stdata *sd, void *arg)
{
	(void)sd;
	struct tcp_tcb *s = arg;
	if (!s || (s->state != TCPS_ESTABLISHED && s->state != TCPS_FIN_WAIT_1
	        && s->state != TCPS_FIN_WAIT_2)) return;
	(void)tcp_send_segment(s, TCP_FLAG_ACK, NULL);
}

static int tcp_qopen(queue_t *rq)
{
	struct tcp_tcb *s = kmem_cache_alloc(&tcp_tcb_cache);
	if (!s) return -1;
	kmemset(s, 0, sizeof(*s));
	s->state    = TCPS_CLOSED;
	s->upper_rq = rq;	/* T1f retransmit kthread delivers
				 * T_DISCON_IND here on give-up */
	/* T1j: initialise congestion control state per RFC 5681. */
	s->mss      = TCP_MSS_DEFAULT;
	s->cwnd     = TCP_INITIAL_CWND;
	s->ssthresh = TCP_INITIAL_SSTHRESH;
	rq->q_ptr     = s;
	WR(rq)->q_ptr = s;
	tcp_tcb_register(s);

	/* Wire the drain callback on the stream head so stream_read /
	 * stream_getmsg can notify us when the user consumes bytes.
	 * rq is TCP's read queue; rq->q_next is the head's sd_rq whose
	 * q_ptr is the owning stdata (see sh_rq_putp). */
	if (rq->q_next) {
		struct stdata *sd = (struct stdata *)rq->q_next->q_ptr;
		if (sd) {
			sd->sd_on_drain     = tcp_on_user_drain;
			sd->sd_on_drain_arg = s;
		}
	}
	return 0;
}

static int tcp_qclose(queue_t *rq)
{
	struct tcp_tcb *s = rq->q_ptr;
	if (!s) return 0;
	/* User closed an active connection without going through the
	 * graceful close (T_ORDREL_REQ) dance.  Send a RST as a
	 * failsafe so the peer sees the connection die instead of
	 * having to time out.  Skip if we're already CLOSED. */
	/* T1i: CLOSING and TIME_WAIT are graceful-close states -- both
	 * sides have already FIN'd, no need for a parting RST.  LAST_ACK
	 * is also a graceful state but we still RST if the user closes
	 * the fd before our final ACK lands (peer would otherwise
	 * retransmit FIN into the void). */
	if (s->state == TCPS_ESTABLISHED
	 || s->state == TCPS_FIN_WAIT_1
	 || s->state == TCPS_FIN_WAIT_2
	 || s->state == TCPS_CLOSE_WAIT
	 || s->state == TCPS_LAST_ACK
	 || s->state == TCPS_SYN_SENT
	 || s->state == TCPS_SYN_RECEIVED) {
		(void)tcp_send_segment(s, TCP_FLAG_RST, NULL);
	}
	/* Listener close with queued SYNs: send RST to each peer so
	 * they don't time out waiting for SYN-ACK.  Same shape as
	 * T_DISCON_REQ-on-LISTEN. */
	if (s->state == TCPS_LISTEN)
		tcp_refuse_pending(s);
	/* The port is free when the stream is out of the list, below.  The
	 * connections that a listener has accepted are in the list on their
	 * own and go on (ADR-0022). */
	/* Clear the drain hook before we free the tcb so the head
	 * can't dereference us via sd_on_drain_arg after close. */
	if (rq->q_next) {
		struct stdata *sd = (struct stdata *)rq->q_next->q_ptr;
		if (sd && sd->sd_on_drain_arg == s) {
			sd->sd_on_drain     = NULL;
			sd->sd_on_drain_arg = NULL;
		}
	}
	if (s->snd_buf) freemsg(s->snd_buf);
	tcp_tcb_unregister(s);
	rq->q_ptr     = NULL;
	WR(rq)->q_ptr = NULL;
	kmem_cache_free(&tcp_tcb_cache, s);
	return 0;
}

/* ---- Write side -------------------------------------------------- */

static int handle_bind_req(queue_t *q, struct tcp_tcb *s,
                           const struct t_tcp_bind_req *req)
{
	if (s->bound || s->state != TCPS_CLOSED) {
		reply_bind_nak(OTHERQ(q), 1);
		return 0;
	}
	/* A port has one owner (ADR-0022): the stream that has bound it,
	 * until that stream is closed.  TCP decides this from its own list.
	 * Before, it asked IP, which had 16 places for everybody, and gave
	 * the same port to two streams. */
	uint16_t port = req->port ? req->port : alloc_ephemeral_port();
	if (!port || tcp_port_owner(port)) {
		reply_bind_nak(OTHERQ(q), 1);
		return 0;
	}
	s->local_port = port;
	s->bound      = 1;
	s->state      = TCPS_BOUND;
	reply_bind_ack(OTHERQ(q), port);
	return 0;
}

static int handle_conn_req(queue_t *q, struct tcp_tcb *s,
                           const struct t_tcp_conn_req *req)
{
	if (s->state != TCPS_BOUND) {
		reply_discon_ind(OTHERQ(q), TCP_DISCON_REASON_PROTOERR);
		return 0;
	}
	/* Our address in this connection is the one that IP sends from to
	 * reach the peer.  The four numbers must be this connection's
	 * alone, or its segments could not be told from another's: a
	 * connection that was accepted at this port, before the listener
	 * was closed and the port bound again, can have them (in_pcbconnect
	 * of 4.2BSD refuses the same). */
	uint32_t laddr = ip_route_src(req->dst_ip);
	struct tcp_tcb *same = tcp_lookup(laddr, s->local_port,
					  req->dst_ip, req->dst_port);
	if (same && same->state != TCPS_LISTEN) {
		reply_discon_ind(OTHERQ(q), TCP_DISCON_REASON_PROTOERR);
		return 0;
	}
	s->local_ip    = laddr;
	s->remote_ip   = req->dst_ip;
	s->remote_port = req->dst_port;
	s->snd_iss     = alloc_iss();
	s->snd_una     = s->snd_iss;
	s->snd_nxt     = s->snd_iss;
	s->state       = TCPS_SYN_SENT;
	/* T1m: offer window scaling in our SYN.  If peer's SYN-ACK
	 * is silent we'll clear ws_active in the SYN_SENT handler. */
	s->ws_active   = 1;
	(void)tcp_send_segment(s, TCP_FLAG_SYN, NULL);
	return 0;
}

static int handle_listen_req(queue_t *q, struct tcp_tcb *s)
{
	(void)q;
	if (s->state != TCPS_BOUND) {
		reply_discon_ind(OTHERQ(q), TCP_DISCON_REASON_PROTOERR);
		return 0;
	}
	s->state = TCPS_LISTEN;
	return 0;
}

/* Core accept: pop the listener's head pending SYN onto the given
 * child TCB and send SYN-ACK from it.  Caller is responsible for
 * validating that `s` is a listener with at least one queued SYN and
 * `child` is a fresh TCB in CLOSED state.  Used by both the syscall
 * path (handle_conn_res) and the in-kernel selftest. */
static int tcp_accept_into(struct tcp_tcb *s, struct tcp_tcb *child)
{
	int head = s->pending_head;
	uint32_t rip        = s->pending_q[head].remote_ip;
	uint32_t lip        = s->pending_q[head].local_ip;
	uint16_t rport      = s->pending_q[head].remote_port;
	uint32_t irs        = s->pending_q[head].irs;
	uint16_t peer_mss   = s->pending_q[head].peer_mss;
	uint8_t  peer_ws    = s->pending_q[head].peer_wscale;
	uint8_t  has_ws     = s->pending_q[head].has_wscale;
	s->pending_head = (head + 1) % TCP_LISTEN_BACKLOG;
	s->pending_count--;

	/* The child has the listener's port and does not own it.  From
	 * here on its segments find it by its four numbers (tcp_lookup),
	 * also when the listener has been closed.  A port that the child
	 * had bound before is free again. */
	child->bound       = 0;
	child->local_port  = s->local_port;
	child->local_ip    = lip;
	child->remote_ip   = rip;
	child->remote_port = rport;
	child->rcv_irs     = irs;
	child->rcv_nxt     = irs + 1;
	child->snd_iss     = alloc_iss();
	child->snd_una     = child->snd_iss;
	child->snd_nxt     = child->snd_iss;
	child->state       = TCPS_SYN_RECEIVED;
	/* T1j: each accepted connection gets a fresh slow-start window.
	 * tcp_qopen already pre-set these for child but the listener
	 * may have evolved its own cwnd; reset to be safe. */
	child->cwnd     = TCP_INITIAL_CWND;
	child->ssthresh = TCP_INITIAL_SSTHRESH;
	/* T1l: negotiate MSS now that remote_ip is set (drives the
	 * local_mss route lookup) and peer's advertised value is in
	 * hand from the pending-SYN stash. */
	tcp_negotiate_mss(child, peer_mss);
	/* T1m: window scaling is symmetric -- emit our WS only if
	 * peer offered theirs.  When active, snd_wnd_shift governs how
	 * we interpret peer's window field on every later segment. */
	if (has_ws) {
		child->ws_active     = 1;
		child->snd_wnd_shift = peer_ws;
	} else {
		child->ws_active     = 0;
		child->snd_wnd_shift = 0;
	}

	return tcp_send_segment(child, TCP_FLAG_SYN | TCP_FLAG_ACK, NULL);
}

static int handle_conn_res(queue_t *q, struct tcp_tcb *s,
                           const struct t_tcp_conn_res *req)
{
	if (s->state != TCPS_LISTEN || s->pending_count == 0) {
		reply_discon_ind(OTHERQ(q), TCP_DISCON_REASON_PROTOERR);
		return 0;
	}
	/* Resolve the user-supplied responding fd.  Must be a fresh
	 * /dev/tcp endpoint (still in CLOSED state, never bound or
	 * connected), and must not be the listener itself.  The child
	 * has the listener's port without owning it (tcp_accept_into). */
	struct tcp_tcb *child = tcp_tcb_from_fd(req->responding_fd);
	if (!child || child == s || child->state != TCPS_CLOSED) {
		reply_discon_ind(OTHERQ(q), TCP_DISCON_REASON_PROTOERR);
		return 0;
	}
	(void)tcp_accept_into(s, child);
	return 0;
}

static int handle_ordrel_req(queue_t *q, struct tcp_tcb *s)
{
	(void)q;
	if (s->state == TCPS_ESTABLISHED || s->state == TCPS_CLOSE_WAIT) {
		/* Graceful close.  Active side: FIN_WAIT_1.  When the peer
		 * has finished before us: LAST_ACK.  IRQs are masked because
		 * an ACK can take the last bytes out of snd_buf meanwhile. */
		unsigned long f;
		__asm__ volatile ("mrs %0, daif\n msr daifset, #2" : "=r"(f) :: "memory");
		if (tcp_unsent(s)) s->fin_wanted = 1;
		else               tcp_send_fin(s);
		__asm__ volatile ("msr daif, %0" :: "r"(f) : "memory");
		return 0;
	}
	reply_discon_ind(OTHERQ(q), TCP_DISCON_REASON_PROTOERR);
	return 0;
}

static int handle_discon_req(queue_t *q, struct tcp_tcb *s)
{
	(void)q;
	/* Abortive close: RST, then CLOSED.  Valid from any non-CLOSED
	 * post-handshake state, plus from SYN_SENT / SYN_RECEIVED /
	 * LISTEN-with-pending-incoming (the user's "reject" hook). */
	if (s->state == TCPS_CLOSED) return 0;
	if (s->state == TCPS_SYN_SENT
	 || s->state == TCPS_SYN_RECEIVED
	 || s->state == TCPS_ESTABLISHED
	 || s->state == TCPS_FIN_WAIT_1
	 || s->state == TCPS_FIN_WAIT_2
	 || s->state == TCPS_CLOSE_WAIT
	 || s->state == TCPS_LAST_ACK) {
		s->state = TCPS_CLOSED;
		(void)tcp_send_segment(s, TCP_FLAG_RST, NULL);
		return 0;
	}
	if (s->state == TCPS_LISTEN) {
		/* Reject every pending SYN with RST.  Stay in LISTEN.
		 * RFC 793: when the user aborts an arrived connection
		 * request, the SYN gets an RST so the peer's SYN_SENT
		 * tears down promptly instead of timing out. */
		tcp_refuse_pending(s);
	}
	return 0;
}

static int handle_data_req(queue_t *q, struct tcp_tcb *s, mblk_t *payload)
{
	/* CLOSE_WAIT: the peer has finished sending, not listening. */
	if ((s->state != TCPS_ESTABLISHED && s->state != TCPS_CLOSE_WAIT)
	    || s->fin_wanted) {
		if (payload) freemsg(payload);
		reply_discon_ind(OTHERQ(q), TCP_DISCON_REASON_PROTOERR);
		return -1;
	}
	if (!payload || msgdsize(payload) == 0) {
		if (payload) freemsg(payload);
		return 0;	/* zero-byte data: nothing to send */
	}
	unsigned plen = (unsigned)msgdsize(payload);

	/* Mask IRQs: ACK trim in tcp_rput runs from IRQ context and
	 * walks/mutates the snd_buf chain concurrently. */
	unsigned long irq_flags;
	__asm__ volatile ("mrs %0, daif" : "=r"(irq_flags));
	__asm__ volatile ("msr daifset, #2" ::: "memory");

	/* Count chain to enforce ceiling; walk under IRQ mask so the
	 * count is consistent with what tcp_try_send_pending sees. */
	unsigned old = tcp_buffered(s);

	if (old + plen > TCP_SND_BUF_MAX) {
		__asm__ volatile ("msr daif, %0" :: "r"(irq_flags) : "memory");
		freemsg(payload);
		reply_discon_ind(OTHERQ(q), TCP_DISCON_REASON_PROTOERR);
		return -1;
	}

	/* Chain-append: link payload onto tail of snd_buf.  No copy, no
	 * kmalloc ceiling — each payload mblk was already allocated by
	 * stream_head at whatever size stream_putmsg chose, well within
	 * the 2048-byte slab max.  tcp_try_send_pending and the ACK trim
	 * path both walk b_cont chains now. */
	if (!s->snd_buf) {
		s->snd_buf_seq = s->snd_nxt;
		s->snd_buf = payload;
	} else {
		mblk_t *tail = s->snd_buf;
		while (tail->b_cont) tail = tail->b_cont;
		tail->b_cont = payload;
	}

	tcp_try_send_pending(s);

	__asm__ volatile ("msr daif, %0" :: "r"(irq_flags) : "memory");
	return 0;
}

static int tcp_wq_putp(queue_t *q, mblk_t *mp)
{
	struct tcp_tcb *s = q->q_ptr;
	if (!s || !mp) {
		freemsg(mp);
		return -1;
	}
	if (mp->b_datap->db_type != M_PROTO
	    || (mp->b_wptr - mp->b_rptr) < 1) {
		freemsg(mp);
		return -1;
	}
	uint8_t prim = mp->b_rptr[0];

	int rc = -1;
	if (prim == T_TCP_BIND_REQ
	    && (mp->b_wptr - mp->b_rptr)
	       >= (int)sizeof(struct t_tcp_bind_req)) {
		rc = handle_bind_req(q, s,
		                     (const struct t_tcp_bind_req *)mp->b_rptr);
		freemsg(mp);
	} else if (prim == T_TCP_CONN_REQ
	    && (mp->b_wptr - mp->b_rptr)
	       >= (int)sizeof(struct t_tcp_conn_req)) {
		rc = handle_conn_req(q, s,
		                     (const struct t_tcp_conn_req *)mp->b_rptr);
		freemsg(mp);
	} else if (prim == T_TCP_DATA_REQ) {
		mblk_t *payload = mp->b_cont;
		mp->b_cont = NULL;
		freemsg(mp);
		rc = handle_data_req(q, s, payload);
	} else if (prim == T_TCP_LISTEN_REQ) {
		rc = handle_listen_req(q, s);
		freemsg(mp);
	} else if (prim == T_TCP_CONN_RES
	    && (mp->b_wptr - mp->b_rptr)
	       >= (int)sizeof(struct t_tcp_conn_res)) {
		rc = handle_conn_res(q, s,
		                     (const struct t_tcp_conn_res *)mp->b_rptr);
		freemsg(mp);
	} else if (prim == T_TCP_ORDREL_REQ) {
		rc = handle_ordrel_req(q, s);
		freemsg(mp);
	} else if (prim == T_TCP_DISCON_REQ) {
		rc = handle_discon_req(q, s);
		freemsg(mp);
	} else {
		freemsg(mp);
	}
	return rc;
}

/* ---- Read side: what comes in from IP ---------------------------- */

/* One stream takes everything that comes in for TCP (ADR-0022).  The
 * kernel holds it; it is TCP on a stream to IP as every other, and it
 * binds the protocol at IP once.  System V Release 4 has TCP above IP
 * once, too: there TCP is a driver that is linked above IP at boot.  In
 * kappara TCP is a module on every stream, so one of its streams has
 * this work.
 *
 * Before, every stream that had bound a port asked IP for a place in a
 * list of 16, IP gave each of them a copy of every TCP packet, and
 * streams that got no place were bound and never heard anything.
 *
 * The stream's own tcb is not in the list: it is no connection. */
static struct tcp_tcb *tcp_input_tcb;
static int             tcp_input_bound;

static int tcp_rq_putp(queue_t *q, mblk_t *mp)
{
	struct tcp_tcb *s = q->q_ptr;
	if (!s || !mp) {
		freemsg(mp);
		return -1;
	}
	if (mp->b_datap->db_type != M_PROTO
	    || (mp->b_wptr - mp->b_rptr) < 1) {
		freemsg(mp);
		return 0;
	}
	uint8_t prim = mp->b_rptr[0];

	/* IP's answer to the one bind (tcp_input_start). */
	if (prim == IP_T_BIND_ACK || prim == IP_T_BIND_NAK) {
		if (s == tcp_input_tcb)
			tcp_input_bound = prim == IP_T_BIND_ACK;
		freemsg(mp);
		return 0;
	}

	if (prim == IP_T_UNITDATA_IND
	    && (mp->b_wptr - mp->b_rptr)
	       >= (int)sizeof(struct ip_unitdata_ind)
	    && mp->b_cont) {
		const struct ip_unitdata_ind *ind =
		    (const struct ip_unitdata_ind *)mp->b_rptr;
		uint32_t src_ip = ind->src_ip;
		uint32_t dst_ip = ind->dst_ip;
		mblk_t *body = mp->b_cont;
		mp->b_cont = NULL;
		freeb(mp);
		tcp_input(src_ip, dst_ip, body);
		return 0;
	}

	freemsg(mp);
	return 0;
}

/* What TCP has taken lies in snd_buf and not on its queue, so there is nothing to do here.
 * The routine says that data waits in TCP: canputnext(9F) looks only at queues that have
 * one.  tcp_flow says when it is full. */
static int tcp_wq_srvp(queue_t *q)
{
	(void)q;
	return 0;
}

/* ---- Module wiring ----------------------------------------------- */

static struct module_info tcp_minfo = {
	.mi_idnum  = 1000,
	.mi_idname = "tcp",
	.mi_minpsz = 0,
	.mi_maxpsz = 65535,
	.mi_hiwat  = 32768,
	.mi_lowat  = 16384,
};

static struct qinit tcp_rinit = {
	.qi_putp  = tcp_rq_putp,
	.qi_qopen = tcp_qopen,
	.qi_qclose= tcp_qclose,
	.qi_minfo = &tcp_minfo,
};
static struct qinit tcp_winit = {
	.qi_putp  = tcp_wq_putp,
	.qi_srvp  = tcp_wq_srvp,
	.qi_minfo = &tcp_minfo,
};
struct streamtab tcp_streamtab = {
	.st_rdinit = &tcp_rinit,
	.st_wrinit = &tcp_winit,
};

/* ---- Retransmit kthread (T1f) ---------------------------------- */
/*
 * Polls tcp_tick_counter (incremented at 100Hz from sched_tick).
 * For each TCB with an armed timer whose expiry has passed:
 *   - If retransmit count maxed out, abort (DISCON_IND, no RST).
 *   - Else exponential-backoff RTO, re-send the pending SYN/FIN.
 */
static void tcp_timer(struct tcp_tcb *s, uint32_t now)
{
	tcp_flow(s);
	/* T1i: 2*MSL clock for TIME_WAIT. */
	if (s->state == TCPS_TIME_WAIT) {
		if ((int32_t)(now - s->time_wait_expires) >= 0) {
			s->state             = TCPS_CLOSED;
			s->time_wait_expires = 0;
		}
		return;
	}
	if (s->rto_expires == 0 || (int32_t)(now - s->rto_expires) < 0)
		return;

	if (s->retransmit_count >= TCP_MAX_RETRANSMITS) {
		/* Give up and tell the user.  No RST is sent. */
		s->state       = TCPS_CLOSED;
		s->rto_expires = 0;
		if (s->upper_rq)
			reply_discon_ind(s->upper_rq, TCP_DISCON_REASON_TIMEOUT);
		return;
	}

	/* No room at the peer.  That is no loss, so nothing else changes. */
	if (s->probing) {
		s->retransmit_count++;
		s->rto_ticks <<= 1;
		if (s->rto_ticks > TCP_RTO_MAX) s->rto_ticks = TCP_RTO_MAX;
		s->rto_expires = now + s->rto_ticks;
		s->send_tick   = now;
		if (s->snd_buf) (void)tcp_send_from_buf(s, 0, 1);
		return;
	}

	/* Back off, re-arm, re-send -- in this order, because on lo0 the ACK
	 * comes before tcp_resend returns.  Don't sample RTT on the eventual
	 * ACK (Karn): retransmit_count > 0 suppresses sampling in all ACK paths.
	 *
	 * T1j: on the FIRST retransmit (count 0 -> 1) treat the loss as a
	 * congestion event: halve ssthresh and reset cwnd to one MSS.  Slow
	 * start ramps us back up after the ACK lands. */
	if (s->retransmit_count == 0)
		tcp_cwnd_on_rto(s);
	s->retransmit_count++;
	s->rto_ticks <<= 1;
	if (s->rto_ticks > TCP_RTO_MAX) s->rto_ticks = TCP_RTO_MAX;
	s->rto_expires = now + s->rto_ticks;
	s->recovering  = s->snd_buf != NULL;
	s->recover     = s->snd_nxt;
	tcp_resend(s);
}

static void tcp_retransmit_main(void *arg)
{
	(void)arg;
	uint32_t last_seen = 0;
	for (;;) {
		/* Sleep until sched_tick wakes the tick wq.  Tight
		 * kthread_yield here used to ping-pong with uart_rx at
		 * SYS priority and starve TS-class user threads (the
		 * telnet shell never got CPU time).  Now we run at most
		 * once per tick, when there's actual work to consider. */
		kthread_sleep_on(&sched_tick_wq);
		uint32_t now = tcp_tick_counter;
		if (now == last_seen) continue;
		last_seen = now;

		/* Nothing in tcp_timer sleeps, so no stream is opened or
		 * closed while the list is walked. */
		for (struct tcp_tcb *s = tcp_tcbs; s; s = s->next) {
			/* An ACK that comes meanwhile would take away what we
			 * are sending. */
			unsigned long f;
			__asm__ volatile ("mrs %0, daif\n msr daifset, #2" : "=r"(f) :: "memory");
			tcp_timer(s, now);
			__asm__ volatile ("msr daif, %0" :: "r"(f) : "memory");
		}
	}
}

void tcp_module_init(void)
{
	kmem_cache_init(&tcp_tcb_cache, "tcp_tcb", sizeof(struct tcp_tcb));
	streams_register("tcp", &tcp_streamtab);
	cdev_register(CDEV_MAJ_TCP, "tcp", &ip_streamtab, CDEV_CLONE);
}

/* /proc/tcp walker.  cb returns the per-connection row info to the
 * caller.  cb does not sleep, so no stream is opened or closed while
 * the list is walked. */
static const char *tcp_state_names[] = {
	"CLOSED", "BOUND", "LISTEN", "SYN_SENT", "SYN_RECEIVED",
	"ESTABLISHED", "FIN_WAIT_1", "FIN_WAIT_2", "CLOSE_WAIT", "LAST_ACK",
	"CLOSING", "TIME_WAIT",
};

void tcp_for_each_tcb(void (*cb)(const struct tcp_tcb_view *v, void *arg),
                      void *arg)
{
	for (struct tcp_tcb *s = tcp_tcbs; s; s = s->next) {
		struct tcp_tcb_view v = {
			.state_name  = (s->state < (int)(sizeof(tcp_state_names)
			                / sizeof(tcp_state_names[0])))
			               ? tcp_state_names[s->state]
			               : "?",
			.local_port  = s->local_port,
			.remote_ip   = s->remote_ip,
			.remote_port = s->remote_port,
			.snd_buf_len = s->snd_buf
			    ? (uint32_t)(s->snd_buf->b_wptr - s->snd_buf->b_rptr)
			    : 0,
			.rto_ms      = s->rto_ticks * 10,
			.srtt_ms     = s->srtt_ticks * 10,
			.backlog_depth = s->pending_count,
			.snd_wnd     = s->snd_wnd,
			.rcv_wnd     = tcp_rcv_window(s),
			.cwnd        = s->cwnd,
			.ssthresh    = s->ssthresh,
			.dup_acks    = s->dup_ack_count,
			.snd_wnd_shift = s->snd_wnd_shift,
			.ws_active     = s->ws_active,
		};
		cb(&v, arg);
	}
}

/* The stream that takes what comes in (see tcp_rq_putp).  Called from
 * main.c when IP is up, before the first TCP stream. */
void tcp_input_start(void)
{
	struct stdata *sd = stream_build_kernel(&ip_streamtab, "tcp_input", 0);
	if (!sd || stream_push_kernel(sd, "tcp") < 0) {
		kprintf("tcp: no stream for what comes in\n");
		if (sd) stream_destroy_kernel(sd);
		return;
	}
	queue_t *rq = OTHERQ(sd->sd_wq->q_next);
	tcp_input_tcb = rq->q_ptr;
	tcp_tcb_unregister(tcp_input_tcb);
	send_ip_bind(rq, IP_T_BIND_REQ, 0);
	if (!tcp_input_bound)
		kprintf("tcp: IP has no place for TCP\n");
}

/* Late init: spawn the retransmit kthread.  Called from main.c
 * AFTER sched_init (kthread_create derefs curthread under the
 * hood; tcp_module_init runs from streams_head_init which is
 * pre-sched). */
void tcp_init_late(void)
{
	kthread_create("tcp_rtx", tcp_retransmit_main, NULL);
}

/* ---- In-kernel selftest ------------------------------------------ */
/*
 * T1b: full 3-way handshake to ourselves over lo0.
 *   - Stream L: T_TCP_BIND_REQ port=12345, then listens.
 *   - Stream C: T_TCP_BIND_REQ port=0 (ephemeral), then T_TCP_CONN_REQ
 *     to (127.0.0.1, 12345).  Sends SYN.
 *   - L receives the SYN, transitions LISTEN -> SYN_RECEIVED, sends
 *     SYN-ACK.
 *   - C receives SYN-ACK, transitions SYN_SENT -> ESTABLISHED, sends
 *     ACK, fires T_TCP_CONN_CON up.
 *   - L receives ACK, transitions SYN_RECEIVED -> ESTABLISHED, fires
 *     T_TCP_CONN_CON up.
 *
 * Selftest reads T_TCP_CONN_CON from both head queues and passes if
 * both arrived.
 */

static int drain_for_prim(struct stdata *sd, uint8_t want_prim)
{
	for (int i = 0; i < 64; i++) {
		mblk_t *mp = getq(sd->sd_rq);
		if (!mp) { kthread_yield(); continue; }
		uint8_t prim = (mp->b_wptr - mp->b_rptr) >= 1
		             ? mp->b_rptr[0] : 0;
		freemsg(mp);
		if (prim == want_prim) return 0;
	}
	return -1;
}

/* Drain T_DATA_IND and verify its M_DATA payload matches `expect`. */
static int drain_data_ind(struct stdata *sd, const char *expect,
                          unsigned elen)
{
	for (int i = 0; i < 64; i++) {
		mblk_t *mp = getq(sd->sd_rq);
		if (!mp) { kthread_yield(); continue; }
		uint8_t prim = (mp->b_wptr - mp->b_rptr) >= 1
		             ? mp->b_rptr[0] : 0;
		if (prim != T_TCP_DATA_IND || !mp->b_cont) {
			freemsg(mp);
			continue;
		}
		mblk_t *body = mp->b_cont;
		int ok = ((body->b_wptr - body->b_rptr) == (int)elen)
		      && kmemcmp(body->b_rptr, expect, elen) == 0;
		freemsg(mp);
		return ok ? 0 : -1;
	}
	return -1;
}

static int send_data_req(struct stdata *sd, const char *buf, unsigned blen)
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

static int send_bind_req(struct stdata *sd, uint16_t port)
{
	mblk_t *mp = allocb(sizeof(struct t_tcp_bind_req), 0);
	if (!mp) return -1;
	mp->b_datap->db_type = M_PROTO;
	struct t_tcp_bind_req *r = (struct t_tcp_bind_req *)mp->b_wptr;
	r->prim    = T_TCP_BIND_REQ;
	r->_pad[0] = 0;
	r->port    = port;
	mp->b_wptr += sizeof(*r);
	putnext(sd->sd_wq, mp);
	return drain_for_prim(sd, T_TCP_BIND_ACK);
}

/* Kernel-mode accept helper.  Telnetd (and any other in-kernel
 * server) uses this to pair a freshly built responder stream with a
 * pending SYN on the listener.  Both stdata pointers must have the
 * TCP module pushed; we reach into sd_wq->q_next->q_ptr (which is
 * the TCP TCB) and call the same tcp_accept_into() the user-fd
 * T_CONN_RES path uses.  Returns 0 on success. */
int tcp_kaccept(struct stdata *listener_sd, struct stdata *responder_sd)
{
	if (!listener_sd || !responder_sd
	 || !listener_sd->sd_wq || !listener_sd->sd_wq->q_next
	 || !responder_sd->sd_wq || !responder_sd->sd_wq->q_next)
		return -1;
	struct tcp_tcb *L = listener_sd->sd_wq->q_next->q_ptr;
	struct tcp_tcb *R = responder_sd->sd_wq->q_next->q_ptr;
	if (!L || !R) return -1;
	if (L->state != TCPS_LISTEN || L->pending_count == 0) return -1;
	if (R->state != TCPS_CLOSED) return -1;
	return tcp_accept_into(L, R);
}

/* How many bytes a kernel-mode sender may give TCP now without being cut off for
 * giving too much; -1 when the connection cannot send any more. */
int tcp_kroom(struct stdata *sd)
{
	struct tcp_tcb *s = sd && sd->sd_wq && sd->sd_wq->q_next
	                  ? sd->sd_wq->q_next->q_ptr : NULL;
	if (!s || (s->state != TCPS_ESTABLISHED && s->state != TCPS_CLOSE_WAIT))
		return -1;
	unsigned long f;
	__asm__ volatile ("mrs %0, daif\n msr daifset, #2" : "=r"(f) :: "memory");
	int room = TCP_SND_BUF_MAX - (int)tcp_buffered(s);
	__asm__ volatile ("msr daif, %0" :: "r"(f) : "memory");
	return room;
}

int tcp_selftest_run(void)
{
	struct stdata *L = NULL, *C = NULL, *R = NULL;
	int rc = -1;

	L = stream_build_kernel(&ip_streamtab, "tcp_listen", 0);
	C = stream_build_kernel(&ip_streamtab, "tcp_client", 0);
	R = stream_build_kernel(&ip_streamtab, "tcp_respond", 0);
	if (!L || !C || !R) goto out;
	if (stream_push_kernel(L, "tcp") < 0) goto out;
	if (stream_push_kernel(C, "tcp") < 0) goto out;
	if (stream_push_kernel(R, "tcp") < 0) goto out;

	/* Bind L (listener) and C (client).  R stays unbound: accept gives
	 * it the listener's port, and from then on TCP finds it by its four
	 * numbers (ADR-0022). */
	if (send_bind_req(L, 12345) < 0) goto out;
	if (send_bind_req(C, 0) < 0)     goto out;

	/* L: T_TCP_LISTEN_REQ to start accepting SYNs. */
	{
		mblk_t *mp = allocb(sizeof(struct t_tcp_listen_req), 0);
		if (!mp) goto out;
		mp->b_datap->db_type = M_PROTO;
		struct t_tcp_listen_req *r =
		    (struct t_tcp_listen_req *)mp->b_wptr;
		r->prim    = T_TCP_LISTEN_REQ;
		r->_pad[0] = r->_pad[1] = r->_pad[2] = 0;
		mp->b_wptr += sizeof(*r);
		putnext(L->sd_wq, mp);
	}

	/* Client: T_TCP_CONN_REQ to 127.0.0.1:12345.  This sends SYN.
	 * L will receive it, fire T_CONN_IND, and wait for T_CONN_RES. */
	{
		mblk_t *mp = allocb(sizeof(struct t_tcp_conn_req), 0);
		if (!mp) goto out;
		mp->b_datap->db_type = M_PROTO;
		struct t_tcp_conn_req *r = (struct t_tcp_conn_req *)mp->b_wptr;
		r->prim    = T_TCP_CONN_REQ;
		r->_pad[0] = r->_pad[1] = r->_pad[2] = 0;
		r->dst_ip   = 0x7f000001u;
		r->dst_port = 12345;
		r->_pad2    = 0;
		mp->b_wptr += sizeof(*r);
		putnext(C->sd_wq, mp);
	}

	/* L should now see T_CONN_IND for the pending connection. */
	if (drain_for_prim(L, T_TCP_CONN_IND) < 0) goto out;

	/* Accept: graft the pending SYN onto R's TCB.  The syscall path
	 * (handle_conn_res) does this by resolving an fd; from kernel
	 * context we hop straight to the helper since L's and R's TCBs
	 * sit behind their respective sd_wq->q_ptr. */
	{
		struct tcp_tcb *L_tcb = L->sd_wq->q_next->q_ptr;
		struct tcp_tcb *R_tcb = R->sd_wq->q_next->q_ptr;
		if (!L_tcb || !R_tcb) goto out;
		if (tcp_accept_into(L_tcb, R_tcb) < 0) goto out;
	}

	/* T_CONN_CON now fires on C (active side) and R (responder).
	 * L stays in LISTEN -- this is the key T1d.5 invariant. */
	if (drain_for_prim(C, T_TCP_CONN_CON) < 0) goto out;
	if (drain_for_prim(R, T_TCP_CONN_CON) < 0) goto out;

	/* T1c: bidirectional data exchange.  Data flows on the accepted
	 * connection (R), not the listener. */
	static const char msg_c2r[] = "hello-from-client";
	static const char msg_r2c[] = "and-from-responder";

	if (send_data_req(C, msg_c2r, sizeof(msg_c2r) - 1) < 0) goto out;
	if (drain_data_ind(R, msg_c2r, sizeof(msg_c2r) - 1) < 0) goto out;

	if (send_data_req(R, msg_r2c, sizeof(msg_r2c) - 1) < 0) goto out;
	if (drain_data_ind(C, msg_r2c, sizeof(msg_r2c) - 1) < 0) goto out;

	/* A confirmation of bytes that were never sent (ADR-0026): R says
	 * that it has 1000 more than C has sent.  C takes nothing of it, and
	 * what C sends after it arrives.  To itself the segment is in C
	 * before the send returns. */
	{
		struct tcp_tcb *c = C->sd_wq->q_next->q_ptr;
		struct tcp_tcb *r = R->sd_wq->q_next->q_ptr;
		static const char msg_after[] = "after-the-wrong-confirmation";
		unsigned long f;
		__asm__ volatile ("mrs %0, daif\n msr daifset, #2" : "=r"(f) :: "memory");
		uint32_t una = c->snd_una;
		r->rcv_nxt += 1000;
		(void)tcp_emit_segment(r, r->snd_nxt, TCP_FLAG_ACK, NULL, 0);
		r->rcv_nxt -= 1000;
		int took = c->snd_una != una;
		__asm__ volatile ("msr daif, %0" :: "r"(f) : "memory");
		if (took) {
			kprintf("tcp: a confirmation of bytes that were never sent was taken\n");
			goto out;
		}
		if (send_data_req(C, msg_after, sizeof(msg_after) - 1) < 0) goto out;
		if (drain_data_ind(R, msg_after, sizeof(msg_after) - 1) < 0) goto out;
	}

	/* T1e graceful close on the accepted connection. */
	{
		mblk_t *mp = allocb(sizeof(struct t_tcp_ordrel_req), 0);
		if (!mp) goto out;
		mp->b_datap->db_type = M_PROTO;
		struct t_tcp_ordrel_req *r =
		    (struct t_tcp_ordrel_req *)mp->b_wptr;
		r->prim    = T_TCP_ORDREL_REQ;
		r->_pad[0] = r->_pad[1] = r->_pad[2] = 0;
		mp->b_wptr += sizeof(*r);
		putnext(C->sd_wq, mp);
	}
	if (drain_for_prim(R, T_TCP_ORDREL_IND) < 0) goto out;
	{
		mblk_t *mp = allocb(sizeof(struct t_tcp_ordrel_req), 0);
		if (!mp) goto out;
		mp->b_datap->db_type = M_PROTO;
		struct t_tcp_ordrel_req *r =
		    (struct t_tcp_ordrel_req *)mp->b_wptr;
		r->prim    = T_TCP_ORDREL_REQ;
		r->_pad[0] = r->_pad[1] = r->_pad[2] = 0;
		mp->b_wptr += sizeof(*r);
		putnext(R->sd_wq, mp);
	}
	if (drain_for_prim(C, T_TCP_ORDREL_IND) < 0) goto out;

	rc = 0;

out:
	if (L) stream_destroy_kernel(L);
	if (C) stream_destroy_kernel(C);
	if (R) stream_destroy_kernel(R);
	return rc;
}
