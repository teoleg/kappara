/*
 * <poll.h> -- wait for several files at once, as in System V: `man poll`.
 *
 *	struct pollfd in[2] = { { .fd = 0, .events = POLLIN }, { .fd = net, .events = POLLIN } };
 *	poll(in, 2, 1000);		wait for a key or for the network, one second at most
 *	poll(NULL, 0, 200);		only wait, 0.2 seconds
 */

#ifndef LIBC_POLL_H
#define LIBC_POLL_H

typedef unsigned long nfds_t;

typedef struct pollfd {
	int   fd;		/* below 0: leave this one out */
	short events;		/* what to wait for */
	short revents;		/* what there is */
} pollfd_t;

/* System V's numbers; include/kappara/io/poll.h has the same. */
#define POLLIN		0x0001	/* there is something to read */
#define POLLPRI		0x0002
#define POLLOUT		0x0004	/* there is room to write */
#define POLLRDNORM	0x0040	/* the same as POLLIN */
#define POLLWRNORM	POLLOUT
#define POLLRDBAND	0x0080
#define POLLWRBAND	0x0100
#define POLLNORM	POLLRDNORM

/* These come whether they are in `events` or not. */
#define POLLERR		0x0008
#define POLLHUP		0x0010	/* the other side has ended */
#define POLLNVAL	0x0020	/* fd is not open */

/* ms: how long to wait, 0 for not at all, -1 for as long as it takes.  Gives how many of the files
 * have something, 0 when the time is over, or -1 and errno. */
int poll(struct pollfd *fds, nfds_t n, int ms);

#endif /* LIBC_POLL_H */
