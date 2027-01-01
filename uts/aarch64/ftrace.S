/*
 * uts/aarch64/ftrace.S -- where a function goes first while ftrace is on, and where it returns to
 *
 * uts/os/core/ftrace.c writes this into the three empty instructions of each function:
 *
 *		mov	x9, x30			x9: where it was called
 *		bl	ftrace_caller		x30: the function
 *	bread:	b	bread - 8
 *		...				the rest of it
 *
 * At the start of a function x0 to x8 are what it was called with.  x9 to x17 belong to nobody
 * then (AAPCS64, the rules for calls), and -fno-ipa-ra keeps the compiler from knowing better.
 */
.section ".text"

/* uint64_t ftrace_enter(uint64_t fn, uint64_t from, uint64_t sp, int begins) writes it down, and
 * says where the function shall return to. */
.macro TRACED begins
	stp	x29, x9, [sp, #-96]!
	mov	x29, sp
	stp	x0, x1, [sp, #16]
	stp	x2, x3, [sp, #32]
	stp	x4, x5, [sp, #48]
	stp	x6, x7, [sp, #64]
	stp	x8, x30, [sp, #80]
	mov	x0, x30
	mov	x1, x9
	add	x2, sp, #96
	mov	x3, #\begins
	bl	ftrace_enter
	mov	x30, x0
	ldp	x0, x1, [sp, #16]
	ldp	x2, x3, [sp, #32]
	ldp	x4, x5, [sp, #48]
	ldp	x6, x7, [sp, #64]
	ldp	x8, x9, [sp, #80]
	ldr	x29, [sp], #96
	add	x9, x9, #4		/* behind the b */
	br	x9
.endm

.global ftrace_caller
ftrace_caller:
	TRACED 0

/* The same for a function that function_graph was asked for by name. */
.global ftrace_begin
ftrace_begin:
	TRACED 1

/* A function that function_graph follows returns here.  x0 and x1 are what it gives back.
 * uint64_t ftrace_leave(uint64_t sp) writes that down, and says where it was called. */
.global return_to_handler
return_to_handler:
	stp	x0, x1, [sp, #-16]!
	add	x0, sp, #16
	bl	ftrace_leave
	mov	x30, x0
	ldp	x0, x1, [sp], #16
	ret
