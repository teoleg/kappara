#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include "../aarch64/internal.h"
#include "decimal.h"

/*
 * printf.c -- the formatting behind printf and its family
 *
 * Conversions:  %d %i %u %x %X %c %s %p %%  and for double  %f %e %g %F %E %G
 * Between them: the flags - 0 + # and blank, a width, .precision (each of the
 * two also as *), and l for long.  Not there: long double.
 *
 * The functions with "..." are in varargs.c.
 */

/* Where the text goes.  total counts also what has no room, as C wants it. */
struct out {
	char  *buf;
	size_t room, total;
};

static void put(struct out *o, const char *s, size_t n)
{
	for (; n > 0; n--, s++, o->total++)
		if (o->total < o->room)
			o->buf[o->total] = *s;
}

static void fill(struct out *o, char c, int n)
{
	for (; n > 0; n--)
		put(o, &c, 1);
}

/* What stands between the % and its letter. */
struct spec {
	int left, zero, plus, blank, alt;	/* the flags - 0 + blank # */
	int width, prec;			/* prec is -1 when there is none */
};

static const char *sign_of(const struct spec *f, int negative)
{
	return negative ? "-" : f->plus ? "+" : f->blank ? " " : "";
}

/* A sign or 0x, zeros, then the text, in a field of the width. */
static void field(struct out *o, const struct spec *f, const char *sign,
                  int zeros, const char *s, int n)
{
	int pad = f->width - (int)strlen(sign) - zeros - n;

	if (!f->left)
		fill(o, ' ', pad);
	put(o, sign, strlen(sign));
	fill(o, '0', zeros);
	put(o, s, (size_t)n);
	if (f->left)
		fill(o, ' ', pad);
}

static void whole(struct out *o, const struct spec *f, const char *sign,
                  unsigned long v, unsigned base, const char *digits)
{
	char text[24];				/* 2^64 has 20 digits */
	int  at = sizeof(text), n, zeros;

	if (v == 0 && f->prec != 0)		/* %.0d writes nothing for 0 */
		text[--at] = '0';
	for (; v; v /= base)
		text[--at] = digits[v % base];
	n     = (int)sizeof(text) - at;
	zeros = f->prec - n;
	if (f->zero && !f->left && f->prec < 0)
		zeros = f->width - (int)strlen(sign) - n;
	field(o, f, sign, zeros > 0 ? zeros : 0, text + at, n);
}

/* ---- double, as its 64 bits ---------------------------------------- */

#define INFINITE	(0x7ffull << 52)
#define DIGITS		800		/* no double has more than 767 */

/* All digits of a double: it is 0.DIGITS times 10^*point.  Without zeros at
 * the end, so 0 has none. */
static int exact(uint64_t bits, char *digits, int *point)
{
	struct decimal d;
	uint64_t m = bits & ((1ull << 52) - 1);
	int e = (int)(bits >> 52), n = 0;

	*point = 1;
	if (e > 0)
		m |= 1ull << 52;
	else
		e = 1;				/* the smallest ones lack that bit */
	if (m == 0)
		return 0;
	while (!(m & 1)) {
		m >>= 1;
		e++;
	}
	e -= 1075;				/* the double is m times 2^e */

	d.first = m < DEC_BASE ? DEC_POINT - 1 : DEC_POINT - 2;
	d.end   = DEC_POINT;
	d.word[DEC_POINT - 2] = (uint32_t)(m / DEC_BASE);
	d.word[DEC_POINT - 1] = (uint32_t)(m % DEC_BASE);
	__dec_mul(&d, e);
	__dec_div(&d, -e);

	*point = (DEC_POINT - d.first) * 9;
	for (int i = d.first; i < d.end; i++) {
		for (uint32_t ten = DEC_BASE / 10; ten; ten /= 10) {
			char c = (char)('0' + d.word[i] / ten % 10);

			if (n > 0 || c != '0')
				digits[n++] = c;
			else
				--*point;
		}
	}
	while (digits[n - 1] == '0')
		n--;
	return n;
}

/* Rounds to so many digits, a half to the even one, as the PC does.  Returns
 * how many are left without zeros at the end. */
static int round_to(char *digits, int n, int keep, int *point)
{
	if (keep < 0) {				/* less than a tenth of the last place */
		n = 0;
	} else if (keep < n) {
		int more = digits[keep] > '5' || (digits[keep] == '5'
		           && (keep + 1 < n || (keep > 0 && (digits[keep - 1] & 1))));

		n = keep;
		while (more && n > 0 && digits[n - 1] == '9')
			n--;
		if (more && n > 0) {
			digits[n - 1]++;
		} else if (more) {		/* 9.99 becomes 10 */
			digits[n++] = '1';
			++*point;
		}
	}
	while (n > 0 && digits[n - 1] == '0')
		n--;
	return n;
}

static void real(struct out *o, const struct spec *f, char letter, uint64_t bits)
{
	char digits[DIGITS], power[8];
	const char *sign = sign_of(f, (int)(bits >> 63));
	char kind = (char)(letter | 0x20);	/* small: f, e or g */
	int  big  = kind != letter;
	int  prec = f->prec < 0 ? 6 : f->prec;
	int  n, point, len, pad, x, k, np = 0;

	bits &= ~(1ull << 63);
	if (bits >= INFINITE) {
		field(o, f, sign, 0, bits > INFINITE ? big ? "NAN" : "nan"
		                                     : big ? "INF" : "inf", 3);
		return;
	}

	n = exact(bits, digits, &point);
	if (kind == 'g' && prec == 0)
		prec = 1;
	n = round_to(digits, n, kind == 'g' ? prec : kind == 'e' ? prec + 1 : point + prec, &point);

	/* %g is %e or %f, whichever is shorter, without zeros at the end. */
	x = point - 1;				/* the power that %e writes */
	if (kind == 'g') {
		kind = x < -4 || x >= prec ? 'e' : 'f';
		prec = kind == 'e' ? prec - 1 : prec - 1 - x;
		k    = kind == 'e' ? n - 1 : n - point;
		if (!f->alt && prec > k)
			prec = k > 0 ? k : 0;
	}
	if (kind == 'e') {
		int up = x < 0 ? -x : x;

		power[np++] = big ? 'E' : 'e';
		power[np++] = x < 0 ? '-' : '+';
		if (up >= 100)
			power[np++] = (char)('0' + up / 100);
		power[np++] = (char)('0' + up / 10 % 10);
		power[np++] = (char)('0' + up % 10);
		point = 1;
	}

	len = (point > 0 ? point : 1) + (prec > 0 || f->alt) + prec + np;
	pad = f->width - (int)strlen(sign) - len;
	if (!f->left && !f->zero)
		fill(o, ' ', pad);
	put(o, sign, strlen(sign));
	if (!f->left && f->zero)
		fill(o, '0', pad);

	/* Before the point */
	k = point < n ? point : n;
	if (k > 0)
		put(o, digits, (size_t)k);
	else
		k = 0;
	fill(o, '0', (point > 0 ? point : 1) - k);
	if (prec > 0 || f->alt)
		put(o, ".", 1);

	/* Behind it: zeros down to the first digit, digits, zeros */
	x = point < 0 ? -point : 0;
	if (x > prec)
		x = prec;
	fill(o, '0', x);
	put(o, digits + k, (size_t)(n - k));
	fill(o, '0', prec - x - (n - k));
	put(o, power, (size_t)np);
	if (f->left)
		fill(o, ' ', pad);
}

/*
 * The next argument, a double, as its bits.  This file is for programs without
 * floating point too, so it may not touch those registers (ADR-0031) and reads
 * the double where printf's caller or its beginning has put it.  ARM's calling
 * standard says how: eight in the registers, 16 bytes apart, the others on the
 * stack.
 */
static uint64_t next_double(va_list *ap)
{
	uint64_t *at;

	if (ap->__vr_offs < 0) {
		at = (uint64_t *)((char *)ap->__vr_top + ap->__vr_offs);
		ap->__vr_offs += 16;
	} else {
		at = (uint64_t *)ap->__stack;
		ap->__stack = at + 1;
	}
	return *at;
}

/*
 * vsnprintf -- writes at most size - 1 characters and a 0 behind them.
 * Returns how many there would have been with enough room.
 */
int vsnprintf(char *buf, size_t size, const char *fmt, va_list args)
{
	struct out o = { buf, size ? size - 1 : 0, 0 };
	va_list ap;

	va_copy(ap, args);
	while (*fmt) {
		struct spec f = { .prec = -1 };
		const char *s;
		int is_long = 0, n;

		if (*fmt != '%') {
			put(&o, fmt++, 1);
			continue;
		}
		for (fmt++; *fmt; fmt++) {
			if      (*fmt == '-') f.left  = 1;
			else if (*fmt == '0') f.zero  = 1;
			else if (*fmt == '+') f.plus  = 1;
			else if (*fmt == ' ') f.blank = 1;
			else if (*fmt == '#') f.alt   = 1;
			else break;
		}
		if (*fmt == '*') {
			fmt++;
			f.width = va_arg(ap, int);
			if (f.width < 0) {
				f.left  = 1;
				f.width = -f.width;
			}
		}
		while (*fmt >= '0' && *fmt <= '9')
			f.width = f.width * 10 + (*fmt++ - '0');
		if (*fmt == '.') {
			fmt++;
			f.prec = 0;
			if (*fmt == '*') {
				fmt++;
				f.prec = va_arg(ap, int);
				if (f.prec < 0)
					f.prec = -1;
			}
			while (*fmt >= '0' && *fmt <= '9')
				f.prec = f.prec * 10 + (*fmt++ - '0');
		}
		if (*fmt == 'l') {
			is_long = 1;
			fmt++;
		}

		switch (*fmt) {
		case 'd':
		case 'i': {
			long v = is_long ? va_arg(ap, long) : (long)va_arg(ap, int);

			whole(&o, &f, sign_of(&f, v < 0),
			      v < 0 ? -(unsigned long)v : (unsigned long)v, 10, "0123456789");
			break;
		}
		case 'u':
		case 'x':
		case 'X': {
			unsigned long v = is_long ? va_arg(ap, unsigned long)
			                          : (unsigned long)va_arg(ap, unsigned int);

			if (*fmt == 'u')
				whole(&o, &f, "", v, 10, "0123456789");
			else if (*fmt == 'x')
				whole(&o, &f, f.alt && v ? "0x" : "", v, 16, "0123456789abcdef");
			else
				whole(&o, &f, f.alt && v ? "0X" : "", v, 16, "0123456789ABCDEF");
			break;
		}
		case 'c': {
			char c = (char)va_arg(ap, int);

			field(&o, &f, "", 0, &c, 1);
			break;
		}
		case 's':
			s = va_arg(ap, char *);
			if (!s)
				s = "(null)";
			for (n = 0; (f.prec < 0 || n < f.prec) && s[n]; n++)
				;
			field(&o, &f, "", 0, s, n);
			break;
		case 'p':			/* always 0x and 16 digits */
			f = (struct spec){ .prec = 16 };
			whole(&o, &f, "0x", (unsigned long)va_arg(ap, void *), 16, "0123456789abcdef");
			break;
		case '%':
			put(&o, "%", 1);
			break;
		case '\0':			/* the text ends within a conversion */
			put(&o, "%", 1);
			continue;
		case 'f': case 'e': case 'g':
		case 'F': case 'E': case 'G':
			if (ap.__vr_offs != __VR_NOT_SAVED) {
				real(&o, &f, *fmt, next_double(&ap));
				break;
			}
			/* fall through */
		default:			/* what is not known stays as it is */
			put(&o, "%", 1);
			put(&o, fmt, 1);
		}
		fmt++;
	}
	va_end(ap);

	if (size)
		buf[o.total < o.room ? o.total : o.room] = '\0';
	return (int)o.total;
}

int vprintf(const char *fmt, va_list ap)
{
	char buf[1024];
	int  len = vsnprintf(buf, sizeof(buf), fmt, ap);

	if (len > 0) {
		size_t out = (size_t)len < sizeof(buf) ? (size_t)len : sizeof(buf) - 1;

		__syscall3(__NR_write, 1, (long)(unsigned long)buf, (long)out);
	}
	return len;
}
