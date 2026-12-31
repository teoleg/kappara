/*
 * <sys/select.h> -- wait for several files at once, as in BSD: `man select`.
 *
 * poll does the same, and its call is simpler: <poll.h>.
 */

#ifndef _SYS_SELECT_H
#define _SYS_SELECT_H

#include <sys/time.h>	/* struct timeval */

#define FD_SETSIZE	1024

/* A set of files: one bit for each number. */
typedef struct {
	unsigned long fds_bits[FD_SETSIZE / 64];
} fd_set;

#define FD_SET(fd, set)		((void)((set)->fds_bits[(fd) / 64] |= 1UL << (fd) % 64))
#define FD_CLR(fd, set)		((void)((set)->fds_bits[(fd) / 64] &= ~(1UL << (fd) % 64)))
#define FD_ISSET(fd, set)	((int)((set)->fds_bits[(fd) / 64] >> (fd) % 64 & 1))
#define FD_ZERO(set)		((void)(*(set) = (fd_set){ { 0 } }))

/* nfds: the highest number in the sets and one more.  Each set may be NULL.  timeout NULL: wait as
 * long as it takes. */
int select(int nfds, fd_set *readfds, fd_set *writefds, fd_set *errorfds, struct timeval *timeout);

#endif /* _SYS_SELECT_H */
