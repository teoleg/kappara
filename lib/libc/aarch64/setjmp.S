/*
 * lib/libc/aarch64/setjmp.S -- AArch64 setjmp/longjmp
 *
 * The AAPCS64 callee-saved set is x19..x29 + LR (x30) + SP +
 * d8..d15.  Everything else is caller-saved.
 *
 * d8..d15 are saved even though libc itself is integer-only: the
 * program calling us may not be.  In a thread that has never used FP
 * the first setjmp allocates its FP state (ADR-0002).
 *
 * Layout (matches setjmp.h's __jmp_buf):
 *   0..1   x19, x20
 *   2..3   x21, x22
 *   4..5   x23, x24
 *   6..7   x25, x26
 *   8..9   x27, x28
 *   10..11 x29 (fp), x30 (lr)
 *   12     sp
 *   13..20 d8..d15
 *
 * setjmp returns 0 on the first call.  longjmp(env, val) makes
 * the matching setjmp appear to return val (or 1 if val == 0,
 * matching ISO C semantics).
 */

	.text
	.global	setjmp
	.type	setjmp, %function
setjmp:
	stp	x19, x20, [x0, #0]
	stp	x21, x22, [x0, #16]
	stp	x23, x24, [x0, #32]
	stp	x25, x26, [x0, #48]
	stp	x27, x28, [x0, #64]
	stp	x29, x30, [x0, #80]
	mov	x1, sp
	str	x1,       [x0, #96]
	stp	d8,  d9,  [x0, #104]
	stp	d10,  d11,  [x0, #120]
	stp	d12,  d13,  [x0, #136]
	stp	d14,  d15,  [x0, #152]
	mov	x0, #0
	ret
	.size	setjmp, .-setjmp

	.global	longjmp
	.type	longjmp, %function
longjmp:
	ldp	x19, x20, [x0, #0]
	ldp	x21, x22, [x0, #16]
	ldp	x23, x24, [x0, #32]
	ldp	x25, x26, [x0, #48]
	ldp	x27, x28, [x0, #64]
	ldp	x29, x30, [x0, #80]
	ldr	x2,       [x0, #96]
	ldp	d8,  d9,  [x0, #104]
	ldp	d10,  d11,  [x0, #120]
	ldp	d12,  d13,  [x0, #136]
	ldp	d14,  d15,  [x0, #152]
	mov	sp, x2
	mov	x0, x1
	cmp	x0, #0
	b.ne	1f
	mov	x0, #1
1:
	ret
	.size	longjmp, .-longjmp
