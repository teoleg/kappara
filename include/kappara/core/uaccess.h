/*
 * include/kappara/core/uaccess.h -- user/kernel pointer safety helpers
 *
 * The kernel runs at EL1 on the page table of the program that called it.
 * If it simply followed a pointer it was given, a program could read and
 * change the kernel, or make it panic with an address where nothing is.
 * So no other kernel code follows a program's pointer (ADR-0008):
 *
 *   copy_from_user      copy n bytes from the program into the kernel.
 *   copy_to_user        the reverse.
 *   strncpy_from_user   copy a string and its NUL.  Returns the length, or
 *                       -1 also when there is no NUL within maxlen.
 *
 * All return -1 when the address is not the program's, or when there is no
 * memory behind all of it.  Then part may have been copied.  They do not
 * sleep.  Do not hold a spinlock around them.
 *
 *   copy_from_caller    the same for code that kernel threads use as well,
 *   copy_to_caller      with addresses of the kernel: read and write, for
 *                       example.  syscall_from_user tells which it is.
 *   syscall_from_user   1 while the thread is in a system call of a program.
 *                       A system call that reads a file into the kernel
 *                       itself uses kread (vfs.h), which puts it to 0.
 *
 *   user_ptr_ok(p,n)    p..p+n lies in a window where a program may have
 *                       memory.  It says nothing about whether it has; only
 *                       good for refusing a call early.
 */

#ifndef KAPPARA_UACCESS_H
#define KAPPARA_UACCESS_H

#include <stddef.h>

#include "kappara/proc/sched.h"

/* Set/cleared by trap_dispatch around the SVC handler.  One per thread,
 * because another thread's system call can run while this one sleeps. */
#define syscall_from_user	(curthread->t_syscall_from_user)

int  user_ptr_ok(const void *p, size_t n);

long copy_from_user(void *dst, const void *usrc, size_t n);
long copy_to_user(void *udst, const void *src, size_t n);
long strncpy_from_user(char *dst, const char *usrc, size_t maxlen);

long copy_from_caller(void *dst, const void *src, size_t n);
long copy_to_caller(void *dst, const void *src, size_t n);

#endif
