/*
 * poll.c -- wait for several files at once (ADR-0044)
 *
 * poll is a system call.  select stands on top of it, as in Solaris.
 */

#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <sys/select.h>
#include <time.h>
#include "../aarch64/internal.h"

#define FILES	16	/* as many as a thread can have open */

int poll(struct pollfd *fds, nfds_t n, int ms)
{
    long r = __syscall3(__NR_poll, (long)(unsigned long)fds, (long)n, ms);
    if (r >= 0) return (int)r;
    errno = (int)-r;
    return -1;
}

static int no(int why)
{
    errno = why;
    return -1;
}

static long now(void)
{
    struct timespec t;
    (void)clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000000 + t.tv_nsec;
}

/* For how many milliseconds poll has to wait until then.  It takes 24 days at most. */
static int ms_until(long then)
{
    const long ns = then - now();
    if (ns <= 0) return 0;
    return ns > INT_MAX * 1000000L ? INT_MAX : (int)((ns + 999999) / 1000000);
}

int select(int nfds, fd_set *readfds, fd_set *writefds, fd_set *errorfds, struct timeval *timeout)
{
    /* What each set asks for, and what brings a file into it.  When the other side has ended,
     * neither read nor write waits any more, and that is what select tells. */
    static const short asks[3] = { POLLRDNORM, POLLWRNORM, POLLRDBAND };
    static const short gets[3] = { POLLRDNORM | POLLHUP | POLLERR, POLLWRNORM | POLLHUP | POLLERR, POLLRDBAND };
    fd_set *const set[3] = { readfds, writefds, errorfds };
    fd_set out[3];
    struct pollfd file[FILES];
    int n = 0, count = 0;
    long until = 0;

    if (nfds < 0 || nfds > FD_SETSIZE) return no(EINVAL);
    if (timeout) {
        if (timeout->tv_sec < 0 || timeout->tv_sec > 100000000 ||
            timeout->tv_usec < 0 || timeout->tv_usec >= 1000000)
            return no(EINVAL);
        until = now() + timeout->tv_sec * 1000000000 + timeout->tv_usec * 1000;
    }
    for (int fd = 0; fd < nfds; fd++) {
        short events = 0;
        for (int s = 0; s < 3; s++)
            if (set[s] && FD_ISSET(fd, set[s])) events |= asks[s];
        if (!events) continue;
        if (n == FILES) return no(EBADF);	/* so many cannot all be open */
        file[n++] = (struct pollfd){ .fd = fd, .events = events };
    }

    do {
        if (poll(file, (nfds_t)n, timeout ? ms_until(until) : -1) < 0) return -1;
        for (int s = 0; s < 3; s++) FD_ZERO(&out[s]);
        for (int i = 0; i < n; i++) {
            if (file[i].revents & POLLNVAL) return no(EBADF);
            for (int s = 0; s < 3; s++)
                if ((file[i].events & asks[s]) && (file[i].revents & gets[s])) {
                    FD_SET(file[i].fd, &out[s]);
                    count++;
                }
            /* It has ended, and only its errors are asked for.  It will have none. */
            if (file[i].revents && file[i].events == POLLRDBAND) file[i].fd = -1;
        }
    } while (!count && (!timeout || now() < until));

    for (int s = 0; s < 3; s++)
        if (set[s]) *set[s] = out[s];
    return count;
}
