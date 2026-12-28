#ifndef _SYS_WAIT_H
#define _SYS_WAIT_H
#include <sys/types.h>

/* What waitpid writes into *status, in the bits that every Unix uses since the
 * Seventh Edition. */
#define WIFEXITED(s)    (((s) & 0177) == 0)             /* it ended by itself */
#define WEXITSTATUS(s)  (((s) >> 8) & 0377)             /* with this */
#define WIFSIGNALED(s)  (((s) & 0177) != 0 && ((s) & 0177) != 0177)
#define WTERMSIG(s)     ((s) & 0177)                    /* this signal ended it */
#define WIFSTOPPED(s)   (((s) & 0377) == 0177)
#define WSTOPSIG(s)     (((s) >> 8) & 0377)             /* this signal stopped it */
#define WIFCONTINUED(s) ((s) == 0177777)                /* SIGCONT, it goes on */

#define WNOHANG    1    /* do not wait: 0 when there is nothing new */
#define WUNTRACED  2    /* tell also when it was stopped */
#define WCONTINUED 8    /* tell also when it goes on */

/* pid has to be the number of a program.  -1 for "any of mine" is not here, because
 * kappara does not remember who started whom.  wait() is in <unistd.h>. */
pid_t waitpid(pid_t pid, int *status, int options);
#endif /* _SYS_WAIT_H */
