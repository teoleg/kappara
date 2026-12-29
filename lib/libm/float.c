/*
 * lib/libm/float.c -- <math.h> for float, by way of double
 *
 * A double has more than twice the digits of a float, so the result is right
 * to the last one, and no second set of formulas is needed.
 */

#include "math_private.h"

#define ONE(name)	float name##f(float x) { return (float)name((double)x); }
#define TWO(name)	float name##f(float x, float y) { return (float)name((double)x, (double)y); }

ONE(acos)  ONE(asin)  ONE(atan)  ONE(cos)  ONE(sin)  ONE(tan)
ONE(acosh) ONE(asinh) ONE(atanh) ONE(cosh) ONE(sinh) ONE(tanh)
ONE(exp)   ONE(exp2)  ONE(expm1)
ONE(log)   ONE(log10) ONE(log1p) ONE(log2) ONE(logb)
ONE(cbrt)  ONE(erf)   ONE(erfc)  ONE(lgamma) ONE(tgamma)
TWO(atan2) TWO(fdim)  TWO(fmod)  TWO(hypot)  TWO(pow)  TWO(remainder)

int   ilogbf(float x)				{ return ilogb((double)x); }
float frexpf(float x, int *e)			{ return (float)frexp((double)x, e); }
float ldexpf(float x, int e)			{ return (float)scalbn((double)x, e); }
float scalbnf(float x, int e)			{ return (float)scalbn((double)x, e); }
float scalblnf(float x, long e)			{ return (float)scalbln((double)x, e); }
float remquof(float x, float y, int *q)		{ return (float)remquo((double)x, (double)y, q); }
float nanf(const char *tag)			{ (void)tag; return NAN; }

float modff(float x, float *whole)
{
	double w;
	float  rest = (float)modf((double)x, &w);

	*whole = (float)w;
	return rest;
}

/* The next float is not the next double. */
float nextafterf(float x, float y)
{
	union { float value; int32_t bits; } u = { .value = x };

	if (x != x || y != y)
		return x + y;
	if (x == y)
		return y;
	if (x == 0) {
		u.bits = 1;			/* the smallest float */
		return copysignf(u.value, y);
	}
	/* Away from zero the bits count up, on both sides of it. */
	u.bits += (x < y) == (x > 0) ? 1 : -1;
	return u.value;
}
