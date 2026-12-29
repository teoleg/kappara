/*
 * lib/libm/one.c -- the functions of <math.h> that the CPU has as an instruction
 */

#pragma GCC visibility push(default)	/* as in math_private.h */
#include <math.h>
#pragma GCC visibility pop

#define ONE(name, instruction)							\
	double name(double x)							\
	{									\
		__asm__(instruction " %d0, %d0" : "+w"(x));			\
		return x;							\
	}									\
	float name##f(float x)							\
	{									\
		__asm__(instruction " %s0, %s0" : "+w"(x));			\
		return x;							\
	}

ONE(fabs,      "fabs")
ONE(sqrt,      "fsqrt")
ONE(floor,     "frintm")
ONE(ceil,      "frintp")
ONE(trunc,     "frintz")
ONE(round,     "frinta")	/* a half away from zero */
ONE(rint,      "frintx")	/* a half to the even number */
ONE(nearbyint, "frinti")

/* The larger and the smaller one.  A number wins against NAN. */
#define TWO(name, instruction)							\
	double name(double x, double y)						\
	{									\
		__asm__(instruction " %d0, %d0, %d1" : "+w"(x) : "w"(y));	\
		return x;							\
	}									\
	float name##f(float x, float y)						\
	{									\
		__asm__(instruction " %s0, %s0, %s1" : "+w"(x) : "w"(y));	\
		return x;							\
	}

TWO(fmax, "fmaxnm")
TWO(fmin, "fminnm")

double fma(double x, double y, double z)
{
	__asm__("fmadd %d0, %d1, %d2, %d0" : "+w"(z) : "w"(x), "w"(y));
	return z;
}

float fmaf(float x, float y, float z)
{
	__asm__("fmadd %s0, %s1, %s2, %s0" : "+w"(z) : "w"(x), "w"(y));
	return z;
}

/* The size of x with the sign of y. */
double copysign(double x, double y)		{ return __builtin_copysign(x, y); }
float  copysignf(float x, float y)		{ return __builtin_copysignf(x, y); }

/* To a whole number: fcvtas rounds as round does, fcvtzs drops the fraction. */
#define WHOLE(type, l)								\
	type l##round(double x)							\
	{									\
		type n;								\
		__asm__("fcvtas %x0, %d1" : "=r"(n) : "w"(x));			\
		return n;							\
	}									\
	type l##roundf(float x)							\
	{									\
		type n;								\
		__asm__("fcvtas %x0, %s1" : "=r"(n) : "w"(x));			\
		return n;							\
	}									\
	type l##rint(double x)		{ return (type)rint(x); }		\
	type l##rintf(float x)		{ return (type)rintf(x); }

WHOLE(long, l)
WHOLE(long long, ll)
