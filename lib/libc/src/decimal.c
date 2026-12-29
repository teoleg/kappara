/*
 * decimal.c -- exact decimal numbers (decimal.h)
 */

#include "decimal.h"

void __dec_mul(struct decimal *d, int k)
{
	while (k > 0) {
		int      bits  = k < 29 ? k : 29;	/* the carry fits in a word */
		uint64_t carry = 0;

		for (int i = d->end - 1; i >= d->first; i--) {
			carry += (uint64_t)d->word[i] << bits;
			d->word[i] = (uint32_t)(carry % DEC_BASE);
			carry /= DEC_BASE;
		}
		if (carry)
			d->word[--d->first] = (uint32_t)carry;
		while (d->end > d->first && d->word[d->end - 1] == 0)
			d->end--;
		k -= bits;
	}
}

void __dec_div(struct decimal *d, int k)
{
	while (k > 0) {
		int      bits  = k < 9 ? k : 9;		/* 10^9 is 2^9 times 5^9 */
		uint32_t share = DEC_BASE >> bits;	/* what 1 becomes in the next word */
		uint32_t rest  = 0;

		for (int i = d->first; i < d->end; i++) {
			uint32_t w = d->word[i];

			d->word[i] = (w >> bits) + rest * share;
			rest = w & ((1u << bits) - 1);
		}
		if (rest && d->end < DEC_WORDS)
			d->word[d->end++] = rest * share;
		else if (rest)
			d->word[d->end - 1] |= 1;
		while (d->first < d->end && d->word[d->first] == 0)
			d->first++;
		k -= bits;
	}
}
