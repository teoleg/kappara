/*
 * uts/aarch64/copyinout.S -- the loads and stores that follow a program's
 * pointer
 * =======================================================================
 *
 * Only uts/os/core/uaccess.c calls these, with ucopy_fault noted in the
 * thread.  When an access here faults, trap_dispatch goes on at ucopy_fault,
 * which returns -1 to that caller.  So nothing here may touch the stack or a
 * register that the caller expects back.  See ADR-0008.
 */

.section ".text"

/* long ucopy(void *dst, const void *src, size_t n) */
.global ucopy
ucopy:
	subs	x2, x2, #64
	b.lo	2f
1:	ldp	x3, x4, [x1]
	ldp	x5, x6, [x1, #16]
	ldp	x7, x8, [x1, #32]
	ldp	x9, x10, [x1, #48]
	add	x1, x1, #64
	stp	x3, x4, [x0]
	stp	x5, x6, [x0, #16]
	stp	x7, x8, [x0, #32]
	stp	x9, x10, [x0, #48]
	add	x0, x0, #64
	subs	x2, x2, #64
	b.hs	1b
2:	add	x2, x2, #64		/* 0 to 63 are left */
	subs	x2, x2, #8
	b.lo	4f
3:	ldr	x3, [x1], #8
	str	x3, [x0], #8
	subs	x2, x2, #8
	b.hs	3b
4:	add	x2, x2, #8
	cbz	x2, 6f
5:	ldrb	w3, [x1], #1
	strb	w3, [x0], #1
	subs	x2, x2, #1
	b.ne	5b
6:	mov	x0, #0
	ret

/* long ucopystr(char *dst, const char *src, size_t n): copy up to and with
 * the NUL.  Returns the length without it, or -1 when none is in n bytes. */
.global ucopystr
ucopystr:
	mov	x4, #0
1:	cmp	x4, x2
	b.hs	ucopy_fault
	ldrb	w3, [x1, x4]
	strb	w3, [x0, x4]
	cbz	w3, 2f
	add	x4, x4, #1
	b	1b
2:	mov	x0, x4
	ret

.global ucopy_fault
ucopy_fault:
	mov	x0, #-1
	ret
