/*
 * cmd/tpi.h -- wait for TCP connections in a program (ftpd, modeld)
 *
 * TCP is a STREAMS device, and TPI primitives go through it with putmsg and
 * getmsg: bind and listen on one stream, and hand each connection that comes in
 * to a stream of its own.  One client at a time.
 */
#ifndef CMD_TPI_H
#define CMD_TPI_H

#include <poll.h>
#include <stdint.h>
#include <stropts.h>
#include <unistd.h>

#include "kappara/net/tcp.h"

/* ---- TPI / STREAMS helpers ------------------------------------- */

static int put_prim(int fd, const void *body, int blen)
{
	struct strbuf c = { .maxlen = 0, .len = blen, .buf = (void *)body };
	return putmsg(fd, &c, NULL, 0);
}

static int put_prim_data(int fd, const void *body, int blen,
                         const void *data, int dlen)
{
	struct strbuf c = { .maxlen = 0, .len = blen, .buf = (void *)body };
	struct strbuf d = { .maxlen = 0, .len = dlen, .buf = (void *)data };
	return putmsg(fd, &c, &d, 0);
}

/* The connection whose other end has finished: that is only said once. */
static int peer_done = -1;

/* Returns prim byte (0 if no ctl), fills ctl_buf + dat_buf with
 * lengths in clenp / dlenp.  Blocks until a message arrives. */
static int recv_msg(int fd,
                    void *ctl_buf, int ctl_cap, int *clenp,
                    void *dat_buf, int dat_cap, int *dlenp)
{
	struct strbuf c = { .maxlen = ctl_cap, .len = 0, .buf = ctl_buf };
	struct strbuf d = { .maxlen = dat_cap, .len = 0, .buf = dat_buf };
	int flags = 0;
	int r = getmsg(fd, &c, &d, &flags);
	if (r < 0) return -1;
	*clenp = c.len < 0 ? 0 : c.len;
	*dlenp = d.len < 0 ? 0 : d.len;
	uint8_t prim = c.len > 0 ? *(uint8_t *)ctl_buf : 0;
	if (prim == T_TCP_ORDREL_IND || prim == T_TCP_DISCON_IND) peer_done = fd;
	return 0;
}

/* No message on the way to `want` may take longer than `ms` milliseconds; -1: as long as it takes. */
static int wait_prim(int fd, uint8_t want, int ms)
{
	struct pollfd in = { .fd = fd, .events = POLLIN };
	for (;;) {
		uint8_t ctl[16]; char dat[16];
		int clen = 0, dlen = 0;
		if (poll(&in, 1, ms) <= 0
		    || recv_msg(fd, ctl, sizeof(ctl), &clen,
		                dat, sizeof(dat), &dlen) < 0)
			return -1;
		uint8_t prim = clen > 0 ? ctl[0] : 0;
		if (prim == want)             return 0;
		if (prim == T_TCP_DISCON_IND) return -1;
	}
}

/* ---- TCP socket boilerplate ------------------------------------ */

static int open_tcp(void)
{
	return open("/dev/tcp", 2);	/* O_RDWR; auto-pushes "tcp" module */
}

static int do_bind(int fd, uint16_t port)
{
	struct t_tcp_bind_req br = { .prim = T_TCP_BIND_REQ, .port = port };
	if (put_prim(fd, &br, sizeof(br)) < 0)
		return -1;
	uint8_t ctl[16]; char dat[16];
	int clen = 0, dlen = 0;
	if (recv_msg(fd, ctl, sizeof(ctl), &clen,
	             dat, sizeof(dat), &dlen) < 0)
		return -1;
	if (clen < (int)sizeof(struct t_tcp_bind_ack)
	    || ctl[0] != T_TCP_BIND_ACK)
		return -1;
	struct t_tcp_bind_ack *a = (struct t_tcp_bind_ack *)ctl;
	return (int)a->port;
}

static int do_listen(int fd)
{
	struct t_tcp_listen_req lr = { .prim = T_TCP_LISTEN_REQ };
	return put_prim(fd, &lr, sizeof(lr));
}

/* Wait for an incoming connection on `listener_fd`, build a new
 * responder fd, and finalize the accept.  Returns the responder
 * fd or -1.  Mirrors telnetd's in-kernel accept dance, just via
 * EL0 TPI.  T_CONN_RES on the listener carries the responder's
 * fd; the kernel pops the pending SYN off the listener's backlog
 * and migrates it to the responder TCB. */
static int do_accept(int listener_fd)
{
	if (wait_prim(listener_fd, T_TCP_CONN_IND, -1) < 0) return -1;

	int rfd = open_tcp();
	if (rfd < 0) return -1;
	peer_done = -1;

	struct t_tcp_conn_res cr = {
		.prim          = T_TCP_CONN_RES,
		.responding_fd = rfd,
	};
	if (put_prim(listener_fd, &cr, sizeof(cr)) < 0
	    || wait_prim(rfd, T_TCP_CONN_CON, -1) < 0) {
		close(rfd);
		return -1;
	}
	return rfd;
}

/* Say that we have finished, and wait until the other end has too, or for ten
 * seconds.  If it had finished before, give what we sent a moment to arrive:
 * close() cuts the connection off.  -1 if the other end has not finished. */
static int do_close(int fd)
{
	struct t_tcp_ordrel_req orq = { .prim = T_TCP_ORDREL_REQ };
	put_prim(fd, &orq, sizeof(orq));
	int before = peer_done == fd;
	int r = wait_prim(fd, T_TCP_ORDREL_IND, before ? 100 : 10000);
	if (before) r = 0;
	close(fd);
	peer_done = -1;
	return r;
}

#endif /* CMD_TPI_H */
