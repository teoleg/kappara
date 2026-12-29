/*
 * lib/libm/c99.c -- what C99 has in <math.h> and fdlibm does not
 */

#include "math_private.h"

int signgam;

double lgamma(double x)
{
	return lgamma_r(x, &signgam);
}

double exp2(double x)
{
	return pow(2.0, x);
}

double ldexp(double x, int e)
{
	return scalbn(x, e);
}

double scalbln(double x, long e)
{
	/* Beyond this every double is 0 or infinite. */
	return scalbn(x, e > 5000 ? 5000 : e < -5000 ? -5000 : (int)e);
}

double fdim(double x, double y)
{
	return x <= y ? 0.0 : x - y;		/* NAN when one of them is */
}

double nan(const char *tag)
{
	(void)tag;
	return NAN;
}
