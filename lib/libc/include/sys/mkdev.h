/*
 * <sys/mkdev.h> -- the two numbers of a device
 *
 * A device file names its driver with the first number (major) and one of
 * the driver's devices with the second (minor); `ll /dev` shows both.  A
 * dev_t holds the two.  How they are packed is known here and nowhere else
 * in a program: kappara has 8 bits for the driver and 24 for the device,
 * where System V Release 4 has 14 and 18.  The header and the three names
 * are System V's.
 */
#ifndef _SYS_MKDEV_H
#define _SYS_MKDEV_H

#include <sys/types.h>

#define makedev(maj, min)  ((dev_t)(((major_t)(maj) << 24) | ((minor_t)(min) & 0x00ffffffu)))
#define major(dev)         ((major_t)((dev_t)(dev) >> 24))
#define minor(dev)         ((minor_t)((dev_t)(dev) & 0x00ffffffu))

#endif /* _SYS_MKDEV_H */
