#ifndef _ERRNO_H
#define _ERRNO_H

/* Why a call failed: System V's numbers.  One for all threads of a program (TLS comes later).  Not
 * every call sets it: docs/ARCHITECTURE.md, "lib/libc". */
extern int errno;

#define EPERM       1
#define ENOENT      2
#define ESRCH       3
#define EINTR       4
#define EIO         5
#define ENXIO       6
#define E2BIG       7
#define ENOEXEC     8
#define EBADF       9
#define ECHILD     10
#define EAGAIN     11
#define ENOMEM     12
#define EACCES     13
#define EFAULT     14
#define EBUSY      16
#define EEXIST     17
#define EXDEV      18
#define ENODEV     19
#define ENOTDIR    20
#define EISDIR     21
#define EINVAL     22
#define ENFILE     23
#define EMFILE     24
#define ENOTTY     25
#define EFBIG      27
#define ENOSPC     28
#define ESPIPE     29
#define EROFS      30
#define EMLINK     31
#define EPIPE      32
#define ERANGE     34
#define ENAMETOOLONG 36
#define ENOSYS     38
#define ENOTEMPTY  39
#define EOVERFLOW  79
#define ECONNRESET 104
#define ECONNREFUSED 111

#define EWOULDBLOCK EAGAIN

#endif /* _ERRNO_H */
