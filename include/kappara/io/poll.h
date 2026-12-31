/*
 * include/kappara/io/poll.h -- a thread waits for several files at once (ADR-0044)
 *
 * How a file takes part, as in System V's chpoll(9E):
 *
 *   - It has a struct pollhead, the list of the threads that wait for it in poll.  Zero is a
 *     list without anybody.
 *   - Its `poll` in struct file_ops says which events are true now.  When none is, and nobody
 *     else has had one either, it hands out its pollhead, and the caller puts the thread there.
 *   - Whenever one of the events may have become true, pollwakeup(9F) is called for the list.
 *     The threads ask again, so a call too many does no harm, and one too few lets them sleep.
 *
 * A file without `poll` is always ready, as poll(2) says of a file on a disk.
 */

#ifndef KAPPARA_POLL_H
#define KAPPARA_POLL_H

#include <stdint.h>

struct file;		/* fs/vfs.h */
struct polldat;		/* uts/os/io/poll.c */

/* What a program gives and gets, one for each file.  <poll.h> has the same. */
struct pollfd {
	int32_t fd;
	int16_t events;		/* what it wants to know */
	int16_t revents;	/* what is true */
};

/* System V's numbers. */
#define POLLIN		0x0001	/* there is something to read */
#define POLLPRI		0x0002	/* a message of high priority; never in kappara */
#define POLLOUT		0x0004	/* there is room to write */
#define POLLERR		0x0008	/* a fault; never in kappara */
#define POLLHUP		0x0010	/* nothing more comes, and nobody reads any more */
#define POLLNVAL	0x0020	/* the file is not open */
#define POLLRDNORM	0x0040	/* the same as POLLIN here: no message has a priority */
#define POLLRDBAND	0x0080
#define POLLWRBAND	0x0100

struct pollhead {
	struct polldat *ph_list;
};

void poll_wake(struct pollhead *php, short events);

/* pollwakeup(9F).  Every message that a stream head gets comes by here: mostly nobody waits. */
static inline void pollwakeup(struct pollhead *php, short events)
{
	if (php->ph_list) poll_wake(php, events);
}

/* The system call: SYS_poll in abi/syscall.h. */
long sys_poll_impl(struct pollfd *ufds, unsigned long n, int ms);

#endif
