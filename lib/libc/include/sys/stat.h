/*
 * <sys/stat.h> -- making a device file
 *
 * mknod is from Research Unix; the three arguments are those of System V
 * Release 4.  kappara makes device files in /dev only, and has no stat call
 * yet, so only the two kinds of device are here.
 *
 *     mknod("/dev/t", S_IFCHR, makedev(30, 19));    // a second /dev/tcp
 *
 * The file is made whatever the numbers are.  A wrong number shows when the
 * file is opened: the open fails.  unlink removes the file again.
 */
#ifndef _SYS_STAT_H
#define _SYS_STAT_H

#include <sys/types.h>

/* Must match include/kappara/abi/syscall.h. */
#define S_IFMT   0170000    /* the bits of a mode that hold the kind of file */
#define S_IFCHR  0020000    /* character device */
#define S_IFBLK  0060000    /* block device (a disk) */

int mknod(const char *path, mode_t mode, dev_t dev);

#endif /* _SYS_STAT_H */
