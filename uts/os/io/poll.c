/*
 * uts/os/io/poll.c -- a thread waits for several files at once (ADR-0044)
 *
 *     the file's list                           on the stack of a thread in poll
 *
 *     pollhead --> polldat ----------------> another thread's polldat --> ...
 *                     |
 *                     +--> struct poller: the thread sleeps here, and "called"
 *
 * poll asks each file what is true now.  A file with nothing gets the thread on its list in the
 * same moment, and no interrupt comes between the two.  When all have been asked and none has
 * anything, the thread sleeps.  Whoever brings something calls pollwakeup, and then the thread
 * leaves all the lists and asks again.
 *
 * What comes after a file was asked and before the thread sleeps is not missed: pollwakeup sets
 * "called", and then the thread does not sleep.
 *
 * All that poll has to remember stands on the thread's own kernel stack, so memory cannot be
 * missing.  A file cannot go away meanwhile: each thread has a table of open files of its own, and
 * this one is in here.
 */

#include "kappara/abi/syscall.h"	/* why a call failed */
#include "kappara/core/clock.h"
#include "kappara/core/uaccess.h"
#include "kappara/fs/vfs.h"
#include "kappara/io/poll.h"
#include "kappara/io/streams.h"		/* splstr */
#include "kappara/proc/sched.h"
#include "kappara/proc/signal.h"

struct poller {
	struct wait_queue p_wait;	/* the thread sleeps here, alone */
	int               p_called;
};

struct polldat {
	struct polldat  *pd_next;	/* who else waits for this file */
	struct pollhead *pd_php;	/* the file's list, or NULL: not on any */
	struct poller   *pd_poller;
	short            pd_events;
};

/* Events that end the wait whether somebody asked for them or not. */
#define ALWAYS_TOLD	(POLLERR | POLLHUP | POLLNVAL)

/* What is always true of a file without `poll`.  POLLRDBAND is what select asks for with its third
 * set, and select(3C) says that files on a disk are always in that one, too. */
#define ALWAYS_READY	(POLLIN | POLLOUT | POLLRDNORM | POLLRDBAND | POLLWRBAND)

void poll_wake(struct pollhead *php, short events)
{
	const unsigned long s = splstr();

	for (struct polldat *pd = php->ph_list; pd; pd = pd->pd_next)
		if (events & (pd->pd_events | ALWAYS_TOLD)) {
			pd->pd_poller->p_called = 1;
			kthread_wake_all(&pd->pd_poller->p_wait);
		}
	splx(s);
}

/* What is true of one file now?  With `pd`, and when nothing is, the thread is on the file's list
 * afterwards. */
static int ask(struct pollfd *p, struct polldat *pd)
{
	struct file *f = fd_get(p->fd);
	struct pollhead *php = NULL;

	p->revents = 0;
	if (p->fd < 0)
		return 0;
	if (!f || !f->f_ops->poll) {
		p->revents = f ? p->events & ALWAYS_READY : POLLNVAL;
		return 0;
	}

	const unsigned long s = splstr();
	const int no = f->f_ops->poll(f, p->events, !pd, &p->revents, &php);
	if (pd && php) {
		pd->pd_events = p->events;
		pd->pd_php    = php;
		pd->pd_next   = php->ph_list;
		php->ph_list  = pd;
	}
	splx(s);
	return no;
}

static void leave(struct polldat *pd)
{
	const unsigned long s = splstr();

	if (pd->pd_php) {
		struct polldat **at = &pd->pd_php->ph_list;
		while (*at != pd) at = &(*at)->pd_next;
		*at = pd->pd_next;
		pd->pd_php = NULL;
	}
	splx(s);
}

long sys_poll_impl(struct pollfd *ufds, unsigned long n, int ms)
{
	struct pollfd fds[KT_FD_MAX];
	struct polldat dat[KT_FD_MAX];
	struct poller me = { .p_wait = WAIT_QUEUE_INIT };
	const int64_t until = ms < 0 ? -1 : clock_up() + ms * (NSEC / 1000);
	int why = ms ? 1 : -1;		/* as kthread_sleep_sig_until says it; -1: do not wait */
	long ready;
	int no = 0;

	if (n > KT_FD_MAX)		/* more than a thread can have open */
		return -EINVAL;
	if (n && copy_from_caller(fds, ufds, n * sizeof(fds[0])) < 0)
		return -EFAULT;
	for (unsigned long i = 0; i < n; i++)
		dat[i] = (struct polldat){ .pd_poller = &me };

	/* After a signal, and when the time is over, it asks once more and then says what it has. */
	for (;;) {
		const int wait = why > 0;

		ready = 0;
		me.p_called = 0;
		for (unsigned long i = 0; i < n && !no; i++) {
			no = ask(&fds[i], wait && !ready ? &dat[i] : NULL);
			ready += fds[i].revents != 0;
		}
		if (wait && !ready && !no) {
			unsigned long flags = spin_lock_irq_save(&me.p_wait.sq_lock);
			if (me.p_called) spin_unlock_irq_restore(&me.p_wait.sq_lock, flags);
			else             why = kthread_sleep_sig_until(&me.p_wait, flags, until);
		}
		for (unsigned long i = 0; i < n; i++)
			leave(&dat[i]);
		if (!wait || ready || no)
			break;
	}

	if (no)
		return no;
	if (!ready && !why)
		return -EINTR;
	if (n && copy_to_caller(ufds, fds, n * sizeof(fds[0])) < 0)
		return -EFAULT;
	return ready;
}
