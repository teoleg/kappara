/*
 * user/syscall.h -- syscall wrappers for the user side
 *
 * Mirror image of include/kappara/abi/syscall.h's table for SYS_* numbers
 * (we duplicate the numbers here so user code doesn't pull in kernel
 * headers).  Each wrapper is a small inline that pins arguments into
 * x0..x5 and the number into x8 the way the kernel trap dispatcher
 * expects, then issues svc #0.
 */

#ifndef USER_SYSCALL_H
#define USER_SYSCALL_H

#define SYS_log		0
#define SYS_getpid	1
#define SYS_yield	2
#define SYS_open	3
#define SYS_close	4
#define SYS_read	5
#define SYS_write	6
#define SYS_ioctl	7
#define SYS_putmsg	8
#define SYS_getmsg	9
#define SYS_ls		10
#define SYS_pipe	11
#define SYS_creat	12
#define SYS_seek	13
#define SYS_mkdir	14
#define SYS_spawn	15
#define SYS_exit	16
#define SYS_unlink	17
#define SYS_rmdir	18
#define SYS_kill	19
#define SYS_ll		20
#define SYS_halt	21
#define SYS_sigaction	22
#define SYS_sigreturn	23
#define SYS_sigprocmask	24
#define SYS_sigsuspend	25
#define SYS_wait	26
#define SYS_execve	27
#define SYS_setpgid	28
#define SYS_getpgrp	29
#define SYS_setsid	30
#define SYS_tcsetpgrp	31
#define SYS_tcgetpgrp	32
#define SYS_brk		33
#define SYS_fork	34
#define SYS_chdir	40
#define SYS_getcwd	41
#define SYS_dup		42
#define SYS_dup2	43
#define SYS_waitpid	47
#define SYS_priocntl	48
#define SYS_rename	49
#define SYS_fcntl	50

#define SIG_BLOCK	0
#define SIG_UNBLOCK	1
#define SIG_SETMASK	2

/* POSIX signal numbers -- mirror include/kappara/proc/signal.h. */
#define SIGHUP		1
#define SIGINT		2
#define SIGQUIT		3
#define SIGKILL		9
#define SIGSEGV		11
#define SIGPIPE		13
#define SIGTERM		15
#define SIGSTOP		17
#define SIGTSTP		18
#define SIGCONT		19
#define SIGTTIN		21
#define SIGTTOU		22
#define SIGWINCH	28

/* For waitpid -- mirror include/kappara/abi/syscall.h. */
#define WNOHANG		1
#define WUNTRACED	2
#define WCONTINUED	8
#define EINTR		4
#define EAGAIN		11	/* it would have to wait, and O_NONBLOCK is set */

/* For rename -- mirror include/kappara/abi/syscall.h. */
#define EXDEV		18

/* For priocntl -- mirror include/kappara/abi/syscall.h. */
#define PC_SETDFLCL	9
#define PC_GETDFLCL	10
#define PC_CLNMSZ	16

#define SEEK_SET	0
#define SEEK_CUR	1
#define SEEK_END	2

#define O_TRUNC		0x01
#define O_NONBLOCK	0x80

/* For fcntl -- mirror include/kappara/abi/syscall.h. */
#define F_GETFD		1
#define F_SETFD		2
#define F_GETFL		3
#define F_SETFL		4
#define FD_CLOEXEC	1

typedef long ssize_t;
typedef unsigned long size_t;

static inline long _syscall0(long num)
{
	register long x0 __asm__("x0");
	register long x8 __asm__("x8") = num;
	__asm__ volatile ("svc #0"
			  : "=r"(x0) : "r"(x8) : "memory", "cc");
	return x0;
}

static inline long _syscall1(long num, long a0)
{
	register long x0 __asm__("x0") = a0;
	register long x8 __asm__("x8") = num;
	__asm__ volatile ("svc #0"
			  : "+r"(x0) : "r"(x8) : "memory", "cc");
	return x0;
}

static inline long _syscall2(long num, long a0, long a1)
{
	register long x0 __asm__("x0") = a0;
	register long x1 __asm__("x1") = a1;
	register long x8 __asm__("x8") = num;
	__asm__ volatile ("svc #0"
			  : "+r"(x0) : "r"(x1), "r"(x8) : "memory", "cc");
	return x0;
}

static inline long _syscall3(long num, long a0, long a1, long a2)
{
	register long x0 __asm__("x0") = a0;
	register long x1 __asm__("x1") = a1;
	register long x2 __asm__("x2") = a2;
	register long x8 __asm__("x8") = num;
	__asm__ volatile ("svc #0"
			  : "+r"(x0) : "r"(x1), "r"(x2), "r"(x8)
			  : "memory", "cc");
	return x0;
}

static inline long _syscall4(long num, long a0, long a1, long a2, long a3)
{
	register long x0 __asm__("x0") = a0;
	register long x1 __asm__("x1") = a1;
	register long x2 __asm__("x2") = a2;
	register long x3 __asm__("x3") = a3;
	register long x8 __asm__("x8") = num;
	__asm__ volatile ("svc #0"
			  : "+r"(x0) : "r"(x1), "r"(x2), "r"(x3), "r"(x8)
			  : "memory", "cc");
	return x0;
}

static inline long sys_log(const char *msg)
{
	return _syscall1(SYS_log, (long)(unsigned long)msg);
}

static inline long sys_getpid(void)
{
	return _syscall1(SYS_getpid, 0);
}

static inline long sys_yield(void)
{
	return _syscall1(SYS_yield, 0);
}

static inline long sys_write(int fd, const void *buf, size_t n)
{
	return _syscall3(SYS_write, fd, (long)(unsigned long)buf, (long)n);
}

static inline long sys_open(const char *path, int flags)
{
	register long x0 __asm__("x0") = (long)(unsigned long)path;
	register long x1 __asm__("x1") = (long)flags;
	register long x8 __asm__("x8") = SYS_open;
	__asm__ volatile ("svc #0"
			  : "+r"(x0) : "r"(x1), "r"(x8)
			  : "memory", "cc");
	return x0;
}

static inline long sys_mkdir(const char *path)
{
	return _syscall1(SYS_mkdir, (long)(unsigned long)path);
}

static inline long sys_spawn(void (*entry)(long), long arg)
{
	register long x0 __asm__("x0") = (long)(unsigned long)entry;
	register long x1 __asm__("x1") = arg;
	register long x8 __asm__("x8") = SYS_spawn;
	__asm__ volatile ("svc #0"
			  : "+r"(x0) : "r"(x1), "r"(x8)
			  : "memory", "cc");
	return x0;
}

static inline void sys_exit(int status) __attribute__((noreturn));
static inline void sys_exit(int status)
{
	register long x0 __asm__("x0") = (long)status;
	register long x8 __asm__("x8") = SYS_exit;
	__asm__ volatile ("svc #0" :: "r"(x0), "r"(x8) : "memory");
	__builtin_unreachable();
}

static inline long sys_unlink(const char *path)
{
	return _syscall1(SYS_unlink, (long)(unsigned long)path);
}

static inline long sys_rmdir(const char *path)
{
	return _syscall1(SYS_rmdir, (long)(unsigned long)path);
}

static inline long sys_kill(int tid, int sig)
{
	register long x0 __asm__("x0") = (long)tid;
	register long x1 __asm__("x1") = (long)sig;
	register long x8 __asm__("x8") = SYS_kill;
	__asm__ volatile ("svc #0"
			  : "+r"(x0) : "r"(x1), "r"(x8)
			  : "memory", "cc");
	return x0;
}

static inline long sys_close(int fd)
{
	return _syscall1(SYS_close, fd);
}

static inline long sys_dup(int oldfd)
{
	return _syscall1(SYS_dup, oldfd);
}

static inline long sys_dup2(int oldfd, int newfd)
{
	return _syscall2(SYS_dup2, oldfd, newfd);
}

static inline long sys_read(int fd, void *buf, size_t n)
{
	return _syscall3(SYS_read, fd, (long)(unsigned long)buf, (long)n);
}

static inline long sys_ioctl(int fd, int cmd, long arg)
{
	return _syscall3(SYS_ioctl, fd, cmd, arg);
}

static inline long sys_ls(const char *path, char *out, size_t cap)
{
	return _syscall3(SYS_ls,
			 (long)(unsigned long)path,
			 (long)(unsigned long)out,
			 (long)cap);
}

static inline long sys_ll(const char *path, char *out, size_t cap)
{
	return _syscall3(SYS_ll,
			 (long)(unsigned long)path,
			 (long)(unsigned long)out,
			 (long)cap);
}

static inline void sys_halt(void) __attribute__((noreturn));
static inline void sys_halt(void)
{
	register long x8 __asm__("x8") = SYS_halt;
	__asm__ volatile ("svc #0" :: "r"(x8) : "memory");
	__builtin_unreachable();
}

static inline long sys_pipe(int fds[2])
{
	return _syscall1(SYS_pipe, (long)(unsigned long)fds);
}

static inline long sys_creat(const char *path)
{
	return _syscall1(SYS_creat, (long)(unsigned long)path);
}

static inline long sys_seek(int fd, long offset, int whence)
{
	return _syscall3(SYS_seek, fd, offset, whence);
}

/* Signal disposition struct.  Layout MUST match struct sigaction_k in
 * include/kappara/proc/signal.h (the kernel does a single memcpy off this).
 * sigset_t is uint32_t since NSIG = 32. */
struct sigaction {
	void    (*sa_handler)(int);	/* SIG_DFL (=0) and SIG_IGN (=1) allowed */
	unsigned int sa_mask;
	unsigned int sa_flags;
};

#define SIG_DFL_PTR	((void (*)(int))0)
#define SIG_IGN_PTR	((void (*)(int))1)

static inline long sys_sigaction(int sig, const struct sigaction *act,
				 struct sigaction *oldact)
{
	register long x0 __asm__("x0") = (long)sig;
	register long x1 __asm__("x1") = (long)(unsigned long)act;
	register long x2 __asm__("x2") = (long)(unsigned long)oldact;
	register long x8 __asm__("x8") = SYS_sigaction;
	__asm__ volatile ("svc #0"
			  : "+r"(x0) : "r"(x1), "r"(x2), "r"(x8)
			  : "memory", "cc");
	return x0;
}

static inline long sys_sigprocmask(int how, const unsigned int *set,
				   unsigned int *oldset)
{
	register long x0 __asm__("x0") = (long)how;
	register long x1 __asm__("x1") = (long)(unsigned long)set;
	register long x2 __asm__("x2") = (long)(unsigned long)oldset;
	register long x8 __asm__("x8") = SYS_sigprocmask;
	__asm__ volatile ("svc #0"
			  : "+r"(x0) : "r"(x1), "r"(x2), "r"(x8)
			  : "memory", "cc");
	return x0;
}

static inline long sys_sigsuspend(unsigned int mask)
{
	return _syscall1(SYS_sigsuspend, (long)mask);
}

static inline long sys_wait(int tid)
{
	return _syscall1(SYS_wait, (long)tid);
}

static inline long sys_waitpid(int tid, int *status, int options)
{
	return _syscall3(SYS_waitpid, (long)tid, (long)(unsigned long)status, (long)options);
}

static inline long sys_fcntl(int fd, int cmd, long arg)
{
	return _syscall3(SYS_fcntl, fd, cmd, arg);
}

static inline long sys_rename(const char *from, const char *to)
{
	return _syscall2(SYS_rename, (long)(unsigned long)from, (long)(unsigned long)to);
}

static inline long sys_priocntl(int idtype, int id, int cmd, void *arg)
{
	return _syscall4(SYS_priocntl, idtype, id, cmd, (long)(unsigned long)arg);
}

static inline long sys_execve(const char *path, const char *const argv[])
{
	register long x0 __asm__("x0") = (long)(unsigned long)path;
	register long x1 __asm__("x1") = (long)(unsigned long)argv;
	register long x8 __asm__("x8") = SYS_execve;
	__asm__ volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x8) : "memory", "cc");
	return x0;
}

static inline long sys_setpgid(int pid, int pgid)
{
	return _syscall2(SYS_setpgid, (long)pid, (long)pgid);
}

static inline long sys_getpgrp(void)
{
	return _syscall0(SYS_getpgrp);
}

static inline long sys_setsid(void)
{
	return _syscall0(SYS_setsid);
}

static inline long sys_tcsetpgrp(int fd, int pgid)
{
	return _syscall2(SYS_tcsetpgrp, (long)fd, (long)pgid);
}

static inline long sys_tcgetpgrp(int fd)
{
	return _syscall1(SYS_tcgetpgrp, (long)fd);
}

static inline long sys_brk(unsigned long addr)
{
	return _syscall1(SYS_brk, (long)addr);
}

static inline long sys_fork(void)
{
	return _syscall0(SYS_fork);
}

static inline long sys_chdir(const char *path)
{
	return _syscall1(SYS_chdir, (long)(unsigned long)path);
}

static inline long sys_getcwd(char *buf, size_t cap)
{
	return _syscall2(SYS_getcwd, (long)(unsigned long)buf, (long)cap);
}

/* ioctl commands -- mirror include/kappara/io/stream_head.h. */
#define I_PUSH		1
#define I_POP		2
#define I_LIST		3

#endif
