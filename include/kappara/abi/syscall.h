/*
 * include/kappara/abi/syscall.h -- syscall numbers and dispatcher
 *
 * Calling convention (matches the trap-frame layout each arch saves):
 *
 *   AArch64    number  in x8
 *              args    in x0..x5
 *              return  in x0
 *              trap    svc #0   (lands at sync current/lower EL vector,
 *                                ESR_EL1.EC == 0x15)
 *
 *   ARMv7      number  in r7
 *              args    in r0..r5
 *              return  in r0
 *              trap    svc #0   (lands at SVC vector, vec_id == 2)
 *
 * Programs run at EL0 and make these calls with svc.  The kernel reads and
 * writes their pointers through copy_from_user / copy_to_user, which
 * refuse addresses outside of the program and survive those without
 * memory (kappara/core/uaccess.h, ADR-0008).
 */
#ifndef KAPPARA_SYSCALL_H
#define KAPPARA_SYSCALL_H

#define SYS_log		0	/* (const char *msg)                       */
#define SYS_getpid	1	/* (void)                                  */
#define SYS_yield	2	/* (void)                                  */
#define SYS_open	3	/* (const char *name)             -> fd    */
#define SYS_close	4	/* (int fd)                                */
#define SYS_read	5	/* (int fd, void *buf, size_t len) -> n    */
#define SYS_write	6	/* (int fd, const void *buf, size_t len)   */
#define SYS_ioctl	7	/* (int fd, int cmd, long arg)             */
#define SYS_putmsg	8	/* (int fd, strbuf *c, strbuf *d, int fl)  */
#define SYS_getmsg	9	/* (int fd, strbuf *c, strbuf *d, int *fl) */
#define SYS_ls		10	/* (const char *path, char *out, size_t cap) */
#define SYS_pipe	11	/* (int fds[2]) -> 0 / -1                   */
#define SYS_creat	12	/* (const char *path) -> 0 / -1             */
#define SYS_seek	13	/* (int fd, long off, int whence) -> newpos */
#define SYS_mkdir	14	/* (const char *path) -> 0 / -1             */
#define SYS_spawn	15	/* (void (*entry)(long), long arg) -> tid   */
#define SYS_exit	16	/* (int status)  no return                  */
#define SYS_unlink	17	/* (const char *path) -> 0 / -1             */
#define SYS_rmdir	18	/* (const char *path) -> 0 / -1             */
#define SYS_kill	19	/* (int tid, int sig) -> 0 / -1             */
#define SYS_ll		20	/* same args as SYS_ls but emits "type     */
				/* size name\n" rows (ls -l style)         */
#define SYS_halt	21	/* PSCI SYSTEM_OFF: switches the machine   */
				/* off (no return)                         */
#define SYS_sigaction	22	/* (int sig, const sigaction *act,         *
				 *  sigaction *oldact) -> 0/-1            */
#define SYS_sigreturn	23	/* (void) -- restores sigframe; only       *
				 * the kernel-built trampoline issues it   */
#define SYS_sigprocmask	24	/* (int how, const uint32_t *set,          *
				 *  uint32_t *oldset) -> 0/-1             */
#define SYS_sigsuspend	25	/* (uint32_t mask) -> -1 (after handler)   */
#define SYS_wait	26	/* (int tid) -> its exit status,           *
				 * -1 on bad tid or interruption          */
#define SYS_execve	27	/* (const char *path) -> tid / -1          */
#define SYS_setpgid	28	/* (pid, pgid) -- POSIX setpgid             */
#define SYS_getpgrp	29	/* () -> curthread->t_pgrp                  */
#define SYS_setsid	30	/* () -> new session id                     */
#define SYS_tcsetpgrp	31	/* (fd, pgid) -> 0 -- set tty fg pgrp       */
#define SYS_tcgetpgrp	32	/* (fd) -> pgid                             */
#define SYS_brk		33	/* (uintptr_t addr) -> new break / -1      */
#define SYS_fork	34	/* () -> child tid (parent) / 0 (child)    *
				 * The child gets a copy of all memory.    *
				 * See docs/ARCHITECTURE.md.               */
#define SYS_clock_gettime 35	/* (int clock, struct timespec *t) -> 0 /   *
				 * -EINVAL / -EFAULT                        *
				 * CLOCK_REALTIME (0): the time of day, in  *
				 * UTC, since 1970 (ADR-0041).              *
				 * CLOCK_MONOTONIC (1): since the start.    */
#define SYS_dlopen	36	/* (const char *path) -> handle / 0       *
				 * DYNAMIC.md stage 7: load a shared object  *
				 * into the calling process, apply its own  *
				 * RELATIVE relocs, return its load base.   */
#define SYS_dlsym	37	/* (handle, const char *name) -> addr / 0  *
				 * Look up `name` in the shared object's    *
				 * dynsym; return the resolved runtime VA   *
				 * or 0 if absent.                          */
#define SYS_dlclose	38	/* (handle) -> 0 / -1                       *
				 * Unmap the slot's pages, release the      *
				 * handle.                                  */
#define SYS_dlerror	39	/* (char *buf, size_t cap) -> bytes / 0    *
				 * Copy the most recent error string and   *
				 * clear it.                                */
#define SYS_chdir	40	/* (const char *path) -> 0 / -1            *
				 * Set per-process cwd; verifies path is   *
				 * a directory.                            */
#define SYS_getcwd	41	/* (char *buf, size_t cap) -> bytes / -1   *
				 * Copy cwd to user buffer.                */
#define SYS_dup		42	/* (int oldfd) -> new lowest fd / -1       *
				 * SVR4 dup: install a fresh ref to the    *
				 * file at the lowest-free fd slot.        */
#define SYS_dup2	43	/* (int oldfd, int newfd) -> newfd / -1    *
				 * If newfd != oldfd, close newfd first    *
				 * (silently ignoring close errors), then  *
				 * install a fresh ref to oldfd's file at  *
				 * slot newfd.  Backs shell pipe + redir.  */
#define SYS_mmap	44	/* (addr, len, prot, flags, fd, off)       *
				 * -> mapped VA / -1.  MAP_ANONYMOUS works *
				 * from ANON_VA.  MAP_PRIVATE + fd reads   *
				 * the file's [off, off+len) into fresh    *
				 * PMM pages mapped at the same VA -- the  *
				 * eager-load shape llama-class weights    *
				 * want.  Caller-provided addr ignored:    *
				 * the kernel takes the lowest free        *
				 * stretch of its 128 MB (ADR-0021).       */
#define SYS_munmap	45	/* (addr, len) -> 0 / -1                    *
				 * Unmap + pmm_free the pages covering     *
				 * [addr, addr+len), a part of a mapping   *
				 * too.  Their addresses are free for a    *
				 * later mmap (ADR-0021).  addr has to be  *
				 * the start of a page, as in System V.    */

#define SYS_mknod	46	/* (path, mode, dev) -> 0 / -1              *
				 * Make a device file, in /dev only.  The  *
				 * shape of System V Release 4: mode says  *
				 * character or block device, dev holds the *
				 * driver's number in its upper 8 bits and  *
				 * the device's in the other 24.  The file  *
				 * is made whatever the numbers are; a     *
				 * wrong number shows at the open.         */

#define SYS_waitpid	47	/* (tid, int *status, options) ->          *
				 * tid / 0 / -1, -EINTR, -ECHILD (ADR-0030)*
				 * As wait, and *status says how the       *
				 * program ended, with the bits that every *
				 * Unix uses since the Seventh Edition:    *
				 *   n << 8          it ended with n       *
				 *   s               signal s ended it     *
				 *   s << 8 | 0177   signal s stopped it   *
				 *   0177777         it goes on again      */

/* The options of waitpid.  The first two have the values of 4.2BSD, where they come
 * from, the third the one of System V Release 4. */
#define WNOHANG		1	/* answer at once: 0 when there is nothing new */
#define WUNTRACED	2	/* tell when it was stopped, too */
#define WCONTINUED	8	/* tell when it goes on, too */

/* The kinds of file that mknod's mode can name, with the values that
 * Research Unix gave them. */
#define S_IFMT		0170000		/* the bits that hold the kind */
#define S_IFCHR		0020000		/* character device */
#define S_IFBLK		0060000		/* block device */

#define SYS_priocntl	48	/* (idtype, id, cmd, arg) -> 0 / -1        *
				 * The scheduling class of all programs     *
				 * (ADR-0034).  The call is System V's, the *
				 * two functions are Solaris's, with their  *
				 * numbers.  As there, idtype and id say    *
				 * nothing with them:                       *
				 *   PC_SETDFLCL  all programs go over to   *
				 *                the class that arg names  *
				 *   PC_GETDFLCL  arg gets its name         *
				 * -1: no such class, function or memory.   *
				 * In Solaris the class is for the next     *
				 * start; here it changes at once.          */
#define PC_SETDFLCL	9
#define PC_GETDFLCL	10
#define PC_CLNMSZ	16	/* room for the name of a class */

#define SYS_rename	49	/* (from, to) -> 0 / -1 / -EXDEV           *
				 * Another name for a file or a directory,  *
				 * also in another directory (ADR-0035).    *
				 * What has that name already goes: a file  *
				 * for a file, an empty directory for a     *
				 * directory.  At every moment, also when   *
				 * the power goes, the name leads to the    *
				 * whole old file or to the whole new one.  *
				 * -EXDEV: to is on another disk, where     *
				 * the file has to be copied.  The call is  *
				 * 4.2BSD's.                                */
#define EXDEV		18

#define SYS_fcntl	50	/* (fd, cmd, arg) -> 0 or more / -EBADF /   *
				 * -EINVAL                                  *
				 * System V's fcntl(2), with four of its    *
				 * commands (ADR-0037):                     *
				 *   F_SETFL  with O_NONBLOCK: read, write, *
				 *            getmsg and putmsg on this     *
				 *            file never wait.  Where they  *
				 *            would, they say -EAGAIN.      *
				 *            With 0 they wait again        *
				 *   F_GETFL  tells it                      *
				 *   F_SETFD  with FD_CLOEXEC: a program    *
				 *            that is started does not get  *
				 *            this file                     *
				 *   F_GETFD  tells it                      */
#define F_GETFD		1
#define F_SETFD		2
#define F_GETFL		3
#define F_SETFL		4
#define FD_CLOEXEC	1

#define SYS_clock_settime 51	/* (int clock, const struct timespec *t)    *
				 * -> 0 / -EINVAL / -EFAULT                 *
				 * Sets CLOCK_REALTIME, and the clock chip  *
				 * with it.  The other clock cannot be set. */
#define SYS_adjtime	52	/* (const struct timeval *delta,            *
				 *  struct timeval *olddelta)               *
				 * -> 0 / -EINVAL / -EFAULT                 *
				 * The time of day goes a little faster or  *
				 * slower until delta is made up for, so it *
				 * never jumps and never goes back.         *
				 * olddelta gets what was left of the last  *
				 * one.  Without delta only that is told.   *
				 * 4.3BSD's.                                */

#define SYS_poll	53	/* (struct pollfd *fds, nfds_t n, int ms)   *
				 * -> how many have something / -EINTR /    *
				 * -EINVAL / -EFAULT                        *
				 * Waits until one of up to 16 files has    *
				 * what its `events` ask for, or for ms     *
				 * milliseconds; -1 waits without an end    *
				 * (ADR-0044).  System V Release 3's.  The  *
				 * numbers of the events stand in           *
				 * kappara/io/poll.h.                       */

/* Why a call failed, given back below zero: System V's numbers. */
#define EINTR		4	/* a signal came first */
#define EBADF		9
#define EAGAIN		11	/* it would have to wait, and O_NONBLOCK is set */
#define EFAULT		14	/* no memory of the program is there */
#define EINVAL		22
#define EMFILE		24	/* no descriptor is free */
#define EPIPE		32	/* nobody can read this pipe any more */

#define SYS_MAX		54

long syscall_dispatch(long num, long a0, long a1, long a2,
		      long a3, long a4, long a5);

#endif
