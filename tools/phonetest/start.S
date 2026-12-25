/*
 * tools/phonetest/start.S -- entry and inner loops of the phone test
 */
	.arch	armv9-a+sve2+i8mm+sme

	.section .text.start, "ax"
	.global	_start
_start:	mov	x0, #0
	.global	cpu_entry
cpu_entry:			/* PSCI starts the other CPUs here; x0 = number */
	adrp	x1, stacks
	add	x1, x1, :lo12:stacks
	add	x2, x0, #1
	add	x1, x1, x2, lsl #14
	mov	sp, x1
	mrs	x3, CurrentEL
	cmp	x3, #(2 << 2)
	b.ne	1f
	mov	x3, #0x22ff		/* no traps for FP, SVE and SME at EL2 */
	msr	cptr_el2, x3
	isb
	mov	x3, #0xf
	msr	S3_4_C1_C2_0, x3	/* ZCR_EL2: 2048 bits */
	msr	S3_4_C1_C2_6, x3	/* SMCR_EL2 */
	b	2f
1:	mov	x3, #(3 << 20 | 3 << 16)
	orr	x3, x3, #(3 << 24)
	msr	cpacr_el1, x3
	isb
	mov	x3, #0xf
	msr	zcr_el1, x3
	msr	S3_0_C1_C2_6, x3	/* SMCR_EL1 */
2:	isb
	cbz	x0, main
	b	other_cpu

/* unsigned long name(const void *weights, unsigned long bytes); one pass */
	.text
	.macro	LD n
	ld1d	z\n\().d, p0/z, [x0, #\n, mul vl]
	.endm
	.macro	LOOP name, vectors
	.global	\name
\name:	ptrue	p0.b
	cntb	x4, all, mul #\vectors
	udiv	x1, x1, x4
1:
	.endm
	.macro	ENDLOOP
	add	x0, x0, x4
	subs	x1, x1, #1
	b.ne	1b
	.endm

	/* one byte per weight, one input vector */
	LOOP	pass_8bit, 4
	LD	0
	LD	1
	LD	2
	LD	3
	sdot	z16.s, z0.b, z7.b[0]
	sdot	z17.s, z1.b, z7.b[0]
	sdot	z16.s, z2.b, z7.b[1]
	sdot	z17.s, z3.b, z7.b[1]
	ENDLOOP
	ret

	/* two weights per byte, one input vector */
	LOOP	pass_4bit, 2
	LD	0
	LD	1
	lsr	z2.b, z0.b, #4
	lsr	z3.b, z1.b, #4
	and	z0.b, z0.b, #15
	and	z1.b, z1.b, #15
	usdot	z16.s, z0.b, z7.b[0]
	usdot	z17.s, z1.b, z7.b[0]
	usdot	z16.s, z2.b, z7.b[1]
	usdot	z17.s, z3.b, z7.b[1]
	ENDLOOP
	ret

	/* one byte per weight, 64 input vectors at once; x1 is the size of
	 * the weights, which are used with inputs that stay in registers */
	.global	pass_matrix
pass_matrix:
	smstart
	ptrue	p0.b
	cntb	x4, all, mul #4
	udiv	x1, x1, x4
1:
	LD	0
	LD	1
	LD	2
	LD	3
	smopa	za0.s, p0/m, p0/m, z0.b, z4.b
	smopa	za1.s, p0/m, p0/m, z1.b, z5.b
	smopa	za0.s, p0/m, p0/m, z2.b, z6.b
	smopa	za1.s, p0/m, p0/m, z3.b, z7.b
	ENDLOOP
	smstop
	ret

/* unsigned long matrix(const int8_t *a, const int8_t *b, int32_t *out)
 * One SMOPA from zero; returns the number of rows. */
	.global	matrix
matrix:	smstart
	ptrue	p0.b
	zero	{za}
	ld1b	z0.b, p0/z, [x0]
	ld1b	z1.b, p0/z, [x1]
	smopa	za0.s, p0/m, p0/m, z0.b, z1.b
	cntw	x3
	mov	w12, #0
1:	st1w	{za0h.s[w12, 0]}, p0, [x2]
	addvl	x2, x2, #1
	add	w12, w12, #1
	cmp	w12, w3
	b.ne	1b
	smstop
	mov	x0, x3
	ret

/* void fill(void *at, unsigned long bytes, unsigned long seed)
 * Different data everywhere, so that it cannot be compressed. */
	.global	fill
fill:	ptrue	p0.b
	cntb	x4
	udiv	x1, x1, x4
	index	z0.d, x2, #1
	mov	x5, #0x7c15
	movk	x5, #0x7f4a, lsl #16
	movk	x5, #0x79b9, lsl #32
	movk	x5, #0x9e37, lsl #48
	mov	z1.d, x5
1:	mul	z0.d, z0.d, z1.d
	lsr	z2.d, z0.d, #29
	eor	z0.d, z0.d, z2.d
	st1d	z0.d, p0, [x0]
	add	x0, x0, x4
	subs	x1, x1, #1
	b.ne	1b
	ret

	.bss
	.balign	16
stacks:	.space	4 << 14
