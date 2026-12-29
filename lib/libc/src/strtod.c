/*
 * strtod.c -- read a number such as 3.14 or 6.02e23
 *
 * The result is the double nearest to what is written, and of two that are
 * equally near the even one, however many digits there are.
 */

#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include "decimal.h"

/* The middle between two doubles has at most 768 digits.  Of the digits
 * behind these only counts whether one of them is not 0. */
#define DIGITS	800

/* m times two to the power e, where m may be a little too small (more). */
static double nearest(uint64_t m, int e, int more)
{
	union { uint64_t bits; double value; } u = { .bits = 0 };
	const uint64_t infinite = 0x7ffull << 52;
	int length = m ? 64 - __builtin_clzll(m) : 0;
	int drop   = length - 53;		/* a double has 53 bits */
	int tiny   = e + length <= -1022;	/* below the smallest that has them all */

	if (m == 0)
		return 0;
	if (e + drop < -1074)			/* and near 0 fewer */
		drop = -1074 - e;

	if (drop > length) {			/* less than half of the smallest */
		m    = 0;
		more = 1;
		e    = -1074;
	} else if (drop > 0) {
		uint64_t half = 1ull << (drop - 1);
		uint64_t rest = m & (half | (half - 1));

		m = m >> (drop - 1) >> 1;
		if (rest > half || (rest == half && (more || (m & 1))))
			m++;
		more |= rest != 0;
		e += drop;
	} else {
		m <<= -drop;
		e += drop;
	}

	/* The bit above the 52 of the fraction adds one to the exponent. */
	u.bits = e > 971 ? infinite : ((uint64_t)(e + 1074) << 52) + m;
	if (u.bits == infinite || (tiny && more))
		errno = ERANGE;
	return u.value;
}

/* The power behind the letter, if there is one; returns where it ends. */
static const char *power(const char *s, char letter, long *value)
{
	const char *p = s + 1;
	int negative  = *p == '-';
	long v = 0;

	*value = 0;
	if (tolower(*s) != letter)
		return s;
	if (*p == '-' || *p == '+')
		p++;
	if (!isdigit(*p))
		return s;
	for (; isdigit(*p); p++)
		if (v < 1000000000000)		/* far beyond every double */
			v = v * 10 + (*p - '0');
	*value = negative ? -v : v;
	return p;
}

static double decimal(const char *s, const char **end)
{
	struct decimal d;
	const char *stop = s, *p;
	long whole = 0, digits = 0, at;		/* at: the next digit counts 10^at */
	int  point = 0, more = 0, e = 0;

	for (;; stop++) {
		if (isdigit(*stop)) {
			digits++;
			whole += !point;
		} else if (*stop == '.' && !point) {
			point = 1;
		} else {
			break;
		}
	}
	if (digits == 0)
		return 0;			/* no number; *end stays */
	*end = power(stop, 'e', &at);
	at  += whole - 1;

	for (p = s; p < stop && (*p == '0' || *p == '.'); p++)
		at -= *p == '0';
	if (p == stop)
		return 0;
	if (at > 308 || at < -324)
		return nearest(1, at > 0 ? 5000 : -5000, 0);

	/* The digits, nine to a word. */
	int below = (int)((at + 324) % 9);	/* digits of the word after this one */
	uint32_t w = 0;

	d.first = d.end = DEC_POINT + 35 - (int)((at + 324) / 9);
	for (digits = 0; p < stop; p++) {
		if (*p == '.')
			continue;
		if (digits++ >= DIGITS) {
			more |= *p != '0';
			continue;
		}
		w = w * 10 + (uint32_t)(*p - '0');
		if (below-- == 0) {
			d.word[d.end++] = w;
			w     = 0;
			below = 8;
		}
	}
	if (below != 8) {
		for (; below >= 0; below--)
			w *= 10;
		d.word[d.end++] = w;
	}
	if (more)
		d.word[d.end - 1] |= 1;

	/* Halve or double it until 55 to 59 bits stand before the point. */
	for (; d.first < DEC_POINT - 2; e += 9)
		__dec_div(&d, 9);
	for (;;) {
		uint64_t m = 0;
		int length, k;

		for (int i = DEC_POINT - 2; i < DEC_POINT; i++)
			m = m * DEC_BASE + (i >= d.first && i < d.end ? d.word[i] : 0);
		length = m ? 64 - __builtin_clzll(m) : 0;
		if (length >= 55) {
			for (int i = DEC_POINT; i < d.end; i++)
				more |= d.word[i] != 0;
			return nearest(m, e, more);
		}
		k  = 59 - length < 29 ? 59 - length : 29;
		e -= k;
		__dec_mul(&d, k);
	}
}

static int hex_digit(char c)
{
	return isdigit(c) ? c - '0' : isxdigit(c) ? tolower(c) - 'a' + 10 : -1;
}

/* 0x1.8p3: the bits themselves, and a power of two. */
static double hexadecimal(const char *s, const char **end)
{
	uint64_t m = 0;
	long e, shift = 0;
	int  point = 0, more = 0, digit;

	for (;; s++) {
		if (*s == '.' && !point) {
			point = 1;
			continue;
		}
		digit = hex_digit(*s);
		if (digit < 0)
			break;
		if (m >> 60) {			/* no room for one more */
			more  |= digit != 0;
			shift += point ? 0 : 4;
		} else {
			m      = m * 16 + (uint64_t)digit;
			shift -= point ? 4 : 0;
		}
	}
	*end = power(s, 'p', &e);
	e += shift;
	return nearest(m, e > 5000 ? 5000 : e < -5000 ? -5000 : (int)e, more);
}

/* How much of the word stands there, in letters of either size. */
static int same(const char *s, const char *word)
{
	int n = 0;

	while (word[n] && tolower(s[n]) == word[n])
		n++;
	return n;
}

double strtod(const char *s, char **endp)
{
	const char *p = s, *end = s;
	int negative;
	double v = 0;

	while (isspace(*p))
		p++;
	negative = *p == '-';
	if (*p == '-' || *p == '+')
		p++;

	if (same(p, "infinity") >= 3) {
		v   = __builtin_inf();
		end = p + (same(p, "infinity") == 8 ? 8 : 3);
	} else if (same(p, "nan") == 3) {
		v   = __builtin_nan("");
		end = p + 3;
		if (*end == '(') {		/* nan(any letters and digits) */
			const char *q = end + 1;

			while (isalnum(*q) || *q == '_')
				q++;
			if (*q == ')')
				end = q + 1;
		}
	} else if (p[0] == '0' && tolower(p[1]) == 'x'
	           && hex_digit(p[p[2] == '.' ? 3 : 2]) >= 0) {
		v = hexadecimal(p + 2, &end);
	} else {
		v = decimal(p, &end);
	}

	if (endp)
		*endp = (char *)end;
	return negative && end != s ? -v : v;
}

double atof(const char *s)
{
	return strtod(s, (char **)0);
}
