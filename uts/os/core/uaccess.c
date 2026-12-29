/*
 * uts/os/core/uaccess.c -- bounds-checked copy between user and kernel
 * ===============================================================
 *
 * See include/kappara/core/uaccess.h for the contract, and ADR-0008 for
 * the reasons.
 *
 * Two checks work together:
 *
 *   - The address has to lie in one of the windows below.  That keeps a
 *     program away from the kernel's memory and the devices, which are in
 *     its page table too, because the kernel runs on that table.
 *   - Inside a window there may be nothing: a hole between two mappings, or
 *     the shells' window, which programs do not have.  So the copy may
 *     fault.  It is noted in the thread where to go on then (t_lofault, as
 *     in SVR4), and the copy returns -1.
 *
 * The note is only there while ucopy or ucopystr runs.  They do not sleep,
 * and trap_dispatch puts the note away during an interrupt.  So a fault
 * anywhere else in the kernel still panics.
 *
 * All of it depends on syscall_from_user, which the trap dispatcher sets
 * around each system call.
 */

#include <stddef.h>
#include <stdint.h>

#include "kappara/core/string.h"
#include "kappara/core/uaccess.h"

/*
 * The address ranges a user program may pass to the kernel: init, then
 * code + stack + heap of a program, its anonymous mmaps, the dynamic
 * linker, libc.so and dlopen'd libraries.  Keep in sync with
 * uts/os/user/user.c.  Every process has its own page tables, but all
 * use the same ranges, so one fixed list is enough.
 */
#define USER_VA		0x10000000UL
/* DYNAMIC.md + INDIE.md windows -- keep in sync with
 * uts/os/user/user.c.  EXEC_TOTAL covers code+stack+heap as one
 * contiguous span. */
#define EXEC_VA		0x20000000UL
#define EXEC_TOTAL	0x01600000UL	/* 16 MB code + 2 MB stack + 4 MB heap */
#define ANON_VA		0x22000000UL
#define ANON_SIZE	0x08000000UL
#define LD_VA		0x30000000UL
#define LD_SIZE		0x00100000UL
#define LIBC_VA		0x38000000UL
#define LIBC_SIZE	0x00200000UL
#define DLOPEN_VA	0x39000000UL
#define DLOPEN_SIZE	0x00200000UL
#define USER_SIZE	0x00200000UL


/* uts/aarch64/copyinout.S */
extern long ucopy(void *dst, const void *src, size_t n);
extern long ucopystr(char *dst, const char *src, size_t n);
extern char ucopy_fault[];

static const struct { uintptr_t start, size; } windows[] = {
	{ USER_VA,   USER_SIZE },	/* the shells; programs have a hole here */
	{ EXEC_VA,   EXEC_TOTAL },
	{ ANON_VA,   ANON_SIZE },
	{ LD_VA,     LD_SIZE },
	{ LIBC_VA,   LIBC_SIZE },
	{ DLOPEN_VA, DLOPEN_SIZE },
};

/* How many bytes from p on are in the same window; 0 outside of all. */
static size_t window_left(const void *p)
{
	uintptr_t a = (uintptr_t)p;
	for (unsigned i = 0; i < sizeof(windows) / sizeof(windows[0]); i++)
		if (a - windows[i].start < windows[i].size)
			return windows[i].size - (a - windows[i].start);
	return 0;
}

int user_ptr_ok(const void *p, size_t n)
{
	size_t left = window_left(p);
	return left && n <= left;
}

static long guarded_copy(void *dst, const void *src, size_t n)
{
	curthread->t_lofault = (uintptr_t)ucopy_fault;
	long r = ucopy(dst, src, n);
	curthread->t_lofault = 0;
	return r;
}

long copy_from_user(void *dst, const void *usrc, size_t n)
{
	return user_ptr_ok(usrc, n) ? guarded_copy(dst, usrc, n) : -1;
}

long copy_to_user(void *udst, const void *src, size_t n)
{
	return user_ptr_ok(udst, n) ? guarded_copy(udst, src, n) : -1;
}

long strncpy_from_user(char *dst, const char *usrc, size_t maxlen)
{
	size_t left = window_left(usrc);
	curthread->t_lofault = (uintptr_t)ucopy_fault;
	long r = ucopystr(dst, usrc, maxlen < left ? maxlen : left);
	curthread->t_lofault = 0;
	return r;
}

long copy_from_caller(void *dst, const void *src, size_t n)
{
	if (syscall_from_user)
		return copy_from_user(dst, src, n);
	kmemcpy(dst, src, n);
	return 0;
}

long copy_to_caller(void *dst, const void *src, size_t n)
{
	if (syscall_from_user)
		return copy_to_user(dst, src, n);
	kmemcpy(dst, src, n);
	return 0;
}
