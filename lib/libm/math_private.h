#ifndef LIBM_PRIVATE_H
#define LIBM_PRIVATE_H

/*
 * lib/libm/math_private.h -- what the files of fdlibm share
 *
 * fdlibm is Sun's library of 1993.  The files are those of FreeBSD, which has
 * corrected them since, as openlibm 0.7.0 collects them.  b_*.c and mathimpl.h
 * are from 4.4BSD: fdlibm has no tgamma.  What served long double and complex
 * numbers is left out.  They calculate as they did, but for three faults that a
 * comparison with a PC found; "kappara:" marks each.  c99.c, float.c and one.c
 * are kappara's own, and so is this header.
 */

#include <stdint.h>

/* What <math.h> declares is for everybody.  All else stays inside libc.so
 * (-fvisibility=hidden in the Makefile). */
#pragma GCC visibility push(default)
#include <math.h>
#pragma GCC visibility pop

typedef uint32_t u_int32_t;
typedef uint64_t u_int64_t;

/* A double as its two halves.  The low one comes first in memory. */
union words {
	double value;
	struct {
		uint32_t low, high;
	} half;
};

#define EXTRACT_WORDS(hi, lo, d) do {			\
	union words w_ = { .value = (d) };		\
	(hi) = w_.half.high;				\
	(lo) = w_.half.low;				\
} while (0)

#define INSERT_WORDS(d, hi, lo) do {			\
	union words w_;					\
	w_.half.high = (hi);				\
	w_.half.low = (lo);				\
	(d) = w_.value;					\
} while (0)

#define GET_HIGH_WORD(hi, d) do {			\
	union words w_ = { .value = (d) };		\
	(hi) = w_.half.high;				\
} while (0)

#define GET_LOW_WORD(lo, d) do {			\
	union words w_ = { .value = (d) };		\
	(lo) = w_.half.low;				\
} while (0)

#define SET_HIGH_WORD(d, hi) do {			\
	union words w_ = { .value = (d) };		\
	w_.half.high = (hi);				\
	(d) = w_.value;					\
} while (0)

#define SET_LOW_WORD(d, lo) do {			\
	union words w_ = { .value = (d) };		\
	w_.half.low = (lo);				\
	(d) = w_.value;					\
} while (0)

/* On ARM an assignment rounds to double by itself. */
#define STRICT_ASSIGN(type, to, from)	((to) = (from))

/* fdlibm's names for the functions that everybody calls. */
#define __ieee754_acos		acos
#define __ieee754_acosh		acosh
#define __ieee754_asin		asin
#define __ieee754_atan2		atan2
#define __ieee754_atanh		atanh
#define __ieee754_cosh		cosh
#define __ieee754_exp		exp
#define __ieee754_fmod		fmod
#define __ieee754_hypot		hypot
#define __ieee754_lgamma_r	lgamma_r
#define __ieee754_log		log
#define __ieee754_log10		log10
#define __ieee754_log2		log2
#define __ieee754_pow		pow
#define __ieee754_remainder	remainder
#define __ieee754_sinh		sinh
#define __ieee754_sqrt		sqrt

/* These are one instruction each (one.c), so no call for them in here. */
#define ceil(x)			__builtin_ceil(x)
#define copysign(x, y)		__builtin_copysign(x, y)
#define fabs(x)			__builtin_fabs(x)
#define floor(x)		__builtin_floor(x)
#define sqrt(x)			__builtin_sqrt(x)

int    __ieee754_rem_pio2(double x, double *y);
int    __kernel_rem_pio2(double *x, double *y, int e0, int nx, int prec);
double __kernel_sin(double x, double y, int iy);
double __kernel_cos(double x, double y);
double __kernel_tan(double x, double y, int iy);
double __ldexp_exp(double x, int expt);

#endif /* LIBM_PRIVATE_H */
