/*
 * float.c -- an ordinary C program with floating point
 *
 * smoke-sdk (Makefile) builds it twice, with kappara-cc and with the PC's own
 * compiler.  Both must write the same.
 */

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

/* The same random bits on every computer. */
static uint64_t next(void)
{
	static uint64_t x = 88172645463325252u;

	x ^= x << 13;
	x ^= x >> 7;
	x ^= x << 17;
	return x;
}

int main(int argc, char **argv)
{
	static const char *const format[] = {
		"%f", "%.2f", "%e", "%.15e", "%g", "%.17g", "%12.3f|", "%-14.4e|", "%+.0f", "%030.10g",
	};
	int count = argc > 1 ? atoi(argv[1]) : 1000;
	int wrong = 0;
	unsigned sum = 0;
	char text[400];

	for (int i = 0; i < count; i++) {
		union { uint64_t bits; double value; } u = { next() };

		if (i % 3)		/* of a common size, not only 10^-300 */
			u.value = (double)(int64_t)u.bits / 1e13;
		snprintf(text, sizeof(text), format[i % 10], u.value);
		for (const char *p = text; *p; p++)
			sum = sum * 31 + (unsigned char)*p;

		/* 17 digits say which double it was. */
		snprintf(text, sizeof(text), "%.17g", u.value);
		wrong += strtod(text, NULL) != u.value && !isnan(u.value);
	}
	printf("%d numbers written: %08x, read back wrong: %d\n", count, sum, wrong);

	double x = argc > 2 ? atof(argv[2]) : 0.5;

	printf("x %g: sqrt %.10g sin %.10g cos %.10g atan2 %.10g\n",
	       x, sqrt(x), sin(x), cos(x), atan2(x, 2));
	printf("exp %.10g log %.10g pow %.10g tgamma %.10g floor %g\n",
	       exp(x), log(x), pow(x, 2.5), tgamma(x), floor(x));
	printf("%d and %.3f and %s and %e in one line\n", 42, x, "text", -x);
	return 0;
}
