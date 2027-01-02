#ifndef _SYS_TYPES_H
#define _SYS_TYPES_H
#include <stddef.h>    /* GCC freestanding provides size_t, NULL */
typedef long           ssize_t;
typedef int            pid_t;
typedef long           time_t;     /* seconds since 1 January 1970, 0:00 UTC */
typedef int            clockid_t;  /* a clock: <time.h> */
typedef unsigned int   mode_t;     /* what kind of file: <sys/stat.h> */
typedef unsigned int   dev_t;      /* a device's two numbers: <sys/mkdev.h> */
typedef unsigned int   major_t;    /* which driver */
typedef unsigned int   minor_t;    /* which of its devices */
#endif /* _SYS_TYPES_H */
