#ifndef LIBC_DECIMAL_H
#define LIBC_DECIMAL_H

/*
 * decimal.h -- exact decimal numbers, for printf and strtod
 *
 * A row of words with nine digits each, the most significant first.  The
 * decimal point stands before word DEC_POINT.  Every double fits in it without
 * rounding: it has at most 309 digits before the point and 1074 behind it.
 * Whole numbers only, so nobody needs floating-point registers for it.
 */

#include <stdint.h>

#define DEC_WORDS	161
#define DEC_POINT	36
#define DEC_BASE	1000000000u

struct decimal {
	int      first, end;		/* the words in use; all others count as 0 */
	uint32_t word[DEC_WORDS];
};

/* Times two to the power k, and divided by it.  What a division leaves behind
 * the last word only shows as a last digit that is not 0. */
#pragma GCC visibility push(hidden)
void __dec_mul(struct decimal *d, int k);
void __dec_div(struct decimal *d, int k);
#pragma GCC visibility pop

#endif /* LIBC_DECIMAL_H */
