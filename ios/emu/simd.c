/*
 * ios/emu/simd.c -- what the FP and vector instructions compute
 *
 * One element at a time and without hurry: cpu.c has fast functions for the few
 * that matter.  Not here, and so undefined instructions: AES, SHA, the estimates
 * of 1/x and 1/sqrt(x), and half precision other than conversions.  FPCR is
 * kept but has no effect: rounding is always to nearest, as after a reset.
 */

#include <math.h>
#include <string.h>

#include "emu.h"

/* ---- NaNs ---------------------------------------------------------- */

/* An operation gives a NaN when an operand is one, or for things like 0/0.  Which
 * NaN is up to the processor.  ARM: the first signalling operand, else the first
 * quiet one, made quiet; else the default. */
#define NAN_RULES(T, U, name, QUIET, DEFAULT) \
	static inline U name##_bits(T v) { U u; memcpy(&u, &v, sizeof u); return u; } \
	static inline T name##_from(U u) { T v; memcpy(&v, &u, sizeof v); return v; } \
	static inline bool name##_snan(T v) { return v != v && !(name##_bits(v) & (QUIET)); } \
	static T name##_pick(T a, T b, T c) \
	{ \
		T all[3] = { a, b, c }; \
		for (int i = 0; i < 3; i++) \
			if (name##_snan(all[i])) return name##_from(name##_bits(all[i]) | (QUIET)); \
		for (int i = 0; i < 3; i++) if (all[i] != all[i]) return all[i]; \
		return name##_from(DEFAULT); \
	} \
	static inline T name##_2(T r, T a, T b) { return r == r ? r : name##_pick(a, b, 0); } \
	static T name##_fma(T a, T n, T m) /* a + n * m */ \
	{ \
		T r = sizeof(T) == 4 ? (T)__builtin_fmaf((float)n, (float)m, (float)a) \
		                     : (T)__builtin_fma((double)n, (double)m, (double)a); \
		if (r == r) return r; \
		if (a != a && !name##_snan(a) && n == n && m == m && (n * m) != (n * m)) \
			return name##_from(DEFAULT); \
		return name##_pick(a, n, m); \
	} \
	static T name##_max(T a, T b) \
	{ \
		if (a != a || b != b) return name##_pick(a, b, 0); \
		if (a == b) return name##_from(name##_bits(a) & name##_bits(b)); \
		return a > b ? a : b; \
	} \
	static T name##_min(T a, T b) \
	{ \
		if (a != a || b != b) return name##_pick(a, b, 0); \
		if (a == b) return name##_from(name##_bits(a) | name##_bits(b)); \
		return a < b ? a : b; \
	} \
	/* The "number" forms: a quiet NaN loses against a number. */ \
	static T name##_maxnm(T a, T b) \
	{ \
		if (a != a && b == b && !name##_snan(a)) return b; \
		if (b != b && a == a && !name##_snan(b)) return a; \
		return name##_max(a, b); \
	} \
	static T name##_minnm(T a, T b) \
	{ \
		if (a != a && b == b && !name##_snan(a)) return b; \
		if (b != b && a == a && !name##_snan(b)) return a; \
		return name##_min(a, b); \
	}
NAN_RULES(float,  uint32_t, f, 1u << 22, 0x7fc00000u)
NAN_RULES(double, uint64_t, g, 1UL << 51, 0x7ff8UL << 48)

static uint64_t bits_of(bool dbl, double g, float f)
{
	return dbl ? g_bits(g) : f_bits(f);
}

/* ---- rounding and conversion --------------------------------------- */

enum round { NEAREST, UP, DOWN, ZERO, AWAY };	/* the first four as encoded */

static double round_to(double v, enum round how)
{
	switch (how) {
	case NEAREST: return rint(v);
	case UP:      return ceil(v);
	case DOWN:    return floor(v);
	case ZERO:    return trunc(v);
	case AWAY:    return round(v);
	}
	return v;
}

/* To an integer of so many bits; too big a number gives the biggest. */
static uint64_t to_int(double v, enum round how, bool is_signed, unsigned bits)
{
	if (v != v) return 0;
	v = round_to(v, how);
	double top = ldexp(1, (int)bits - (is_signed ? 1 : 0));
	uint64_t max = is_signed ? (1UL << (bits - 1)) - 1 : bits == 64 ? ~0UL : (1UL << bits) - 1;
	if (v >= top) return max;
	if (is_signed) {
		int64_t r = v < -top ? (int64_t)(-max - 1) : (int64_t)v;
		return bits == 64 ? (uint64_t)r : (uint64_t)r & ((1UL << bits) - 1);
	}
	return v <= 0 ? 0 : (uint64_t)v;
}

static uint64_t from_int(uint64_t v, bool is_signed, unsigned from_bits, bool dbl, int fraction)
{
	if (is_signed && from_bits == 32) v = (uint64_t)(int64_t)(int32_t)v;
	if (!is_signed && from_bits == 32) v = (uint32_t)v;
	if (dbl) return g_bits(ldexp(is_signed ? (double)(int64_t)v : (double)v, -fraction));
	return f_bits(ldexpf(is_signed ? (float)(int64_t)v : (float)v, -fraction));
}

static uint64_t half_to_double(uint16_t h)
{
	uint64_t sign = (uint64_t)(h >> 15) << 63, fr = h & 1023;
	int e = h >> 10 & 31;
	if (e == 31) return sign | 0x7ffUL << 52 | fr << 42 | (fr ? 1UL << 51 : 0);
	return g_bits(ldexp(e ? (double)(fr + 1024) : (double)fr, (e ? e : 1) - 25)) | sign;
}
static uint32_t half_to_single(uint16_t h)
{
	uint32_t sign = (uint32_t)(h >> 15) << 31, fr = h & 1023;
	if ((h >> 10 & 31) == 31) return sign | 0xffu << 23 | fr << 13 | (fr ? 1u << 22 : 0);
	return f_bits((float)g_from(half_to_double(h)));
}
static uint16_t double_to_half(double v)
{
	uint64_t b = g_bits(v);
	uint16_t sign = (uint16_t)(b >> 63 << 15);
	if (v != v) return (uint16_t)(sign | 0x7e00 | (b >> 42 & 1023));
	v = fabs(v);
	if (v >= 65520) return sign | 0x7c00;
	if (v == 0) return sign;
	int e;
	frexp(v, &e);			/* v = [0.5, 1) * 2^e */
	if (e < -13) e = -13;		/* denormal */
	uint64_t m = (uint64_t)rint(ldexp(v, 11 - e));	/* 11 bits; may carry */
	return (uint16_t)(sign | (((uint64_t)(e + 13) << 10) + m));
}

static float round_f(float v, unsigned how)
{
	if (v != v) return f_pick(v, 0, 0);
	return (float)round_to(v, how);
}
static double round_g(double v, unsigned how)
{
	if (v != v) return g_pick(v, 0, 0);
	return round_to(v, how);
}
/* Bits 17..15 of frint*: n, p, m, z, a, -, x, i. */
static const uint8_t frint_modes[8] = { NEAREST, UP, DOWN, ZERO, AWAY, 0, NEAREST, NEAREST };

/* ---- one element of an FP operation -------------------------------- */

enum fp_op { FADD, FSUB, FMUL, FDIV, FMAX, FMIN, FMAXNM, FMINNM, FNMUL, FMLA, FMLS,
	     FMULX, FABD, FCMEQ, FCMGE, FCMGT, FACGE, FACGT, FRECPS, FRSQRTS, FP_NONE };

#define FP_ELEMENT(T, U, n) \
	static U n##_op(enum fp_op op, U ua, U ub, U ud) \
	{ \
		T a = n##_from(ua), b = n##_from(ub), d = n##_from(ud), r; \
		switch (op) { \
		case FADD:   r = n##_2(a + b, a, b); break; \
		case FSUB:   r = n##_2(a - b, a, b); break; \
		case FMUL:   r = n##_2(a * b, a, b); break; \
		case FDIV:   r = n##_2(a / b, a, b); break; \
		case FNMUL:  r = -n##_2(a * b, a, b); break; \
		case FMAX:   r = n##_max(a, b); break; \
		case FMIN:   r = n##_min(a, b); break; \
		case FMAXNM: r = n##_maxnm(a, b); break; \
		case FMINNM: r = n##_minnm(a, b); break; \
		case FMLA:   r = n##_fma(d, a, b); break; \
		case FMLS:   r = n##_fma(d, -a, b); break; \
		case FMULX: \
			r = a * b; \
			if (r != r && a == a && b == b) \
				r = n##_from(n##_bits(2) | ((ua ^ ub) & (U)1 << (sizeof(U) * 8 - 1))); \
			else r = n##_2(r, a, b); \
			break; \
		case FABD: { \
			T x = n##_2(a - b, a, b); \
			r = n##_from(n##_bits(x) & ~((U)1 << (sizeof(U) * 8 - 1))); \
			break; \
		} \
		case FRECPS: case FRSQRTS: { \
			T na = -a, k = op == FRECPS ? 2 : 3; \
			if (na == na && b == b && (na * b) != (na * b)) \
				r = op == FRECPS ? 2 : (T)1.5; \
			else if (na != na || b != b) r = n##_pick(na, b, 0); \
			else r = n##_fma(k, na, b); \
			if (op == FRSQRTS && !(na == na && b == b && (na * b) != (na * b)) \
			    && r == r) { \
				/* (3 - ab) / 2 with one rounding; halve the bigger one */ \
				r = fabs(na) > fabs(b) ? n##_fma(k / 2, na / 2, b) \
				                       : n##_fma(k / 2, na, b / 2); \
			} \
			break; \
		} \
		case FCMEQ:  return a == b ? (U)~(U)0 : 0; \
		case FCMGE:  return a >= b ? (U)~(U)0 : 0; \
		case FCMGT:  return a > b ? (U)~(U)0 : 0; \
		case FACGE:  return (T)fabs(a) >= (T)fabs(b) ? (U)~(U)0 : 0; \
		case FACGT:  return (T)fabs(a) > (T)fabs(b) ? (U)~(U)0 : 0; \
		default:     return 0; \
		} \
		return n##_bits(r); \
	}
FP_ELEMENT(float,  uint32_t, f)
FP_ELEMENT(double, uint64_t, g)

static uint64_t fp_op(enum fp_op op, bool dbl, uint64_t a, uint64_t b, uint64_t d)
{
	return dbl ? g_op(op, a, b, d) : f_op(op, (uint32_t)a, (uint32_t)b, (uint32_t)d);
}

/* abs, neg, sqrt and rounding, for scalars and vectors. */
static uint64_t fp_round(bool dbl, uint64_t v, unsigned how)
{
	return dbl ? g_bits(round_g(g_from(v), how)) : f_bits(round_f(f_from((uint32_t)v), how));
}
static uint64_t fp_sqrt(bool dbl, uint64_t v)
{
	double g = g_from(v);
	float f = f_from((uint32_t)v);
	return bits_of(dbl, g_2(sqrt(g), g, 0), f_2(sqrtf(f), f, 0));
}
static uint64_t sign_bit(bool dbl) { return dbl ? 1UL << 63 : 1UL << 31; }
static double as_double(bool dbl, uint64_t v)
{
	return dbl ? g_from(v) : (double)f_from((uint32_t)v);
}
static double widen_nan(uint64_t v)	/* float to double, NaNs as on ARM */
{
	float f = f_from((uint32_t)v);
	if (f == f) return f;
	return g_from((v >> 31) << 63 | 0x7ff8UL << 48 | (v & 0x3fffff) << 29);
}
static uint32_t narrow(uint64_t v)
{
	double g = g_from(v);
	if (g == g) return f_bits((float)g);
	return (uint32_t)(v >> 63 << 31 | 0x7fc00000 | (v >> 29 & 0x3fffff));
}

/* ---- scalar floating point ----------------------------------------- */

static void compare(struct cpu *s, double x, double y)
{
	s->nf = x < y ? 1UL << 63 : 0;
	s->zf = x != y;
	s->cf = !(x < y);
	s->vf = x != x || y != y ? 1UL << 63 : 0;
}

static bool condition(const struct cpu *s, unsigned cc)
{
	uint64_t f = get_nzcv(s);
	bool n = f >> 31 & 1, z = f >> 30 & 1, c = f >> 29 & 1, v = f >> 28 & 1, r = true;
	switch (cc >> 1) {
	case 0: r = z; break;
	case 1: r = c; break;
	case 2: r = n; break;
	case 3: r = v; break;
	case 4: r = c && !z; break;
	case 5: r = n == v; break;
	case 6: r = n == v && !z; break;
	case 7: return true;
	}
	return r != (cc & 1);
}

/* Instructions with 11110 or 11111 in bits 28..24 and 0 in bits 30 and 29. */
bool fp_compute(struct cpu *s, uint32_t w)
{
	unsigned rd = w & 31, rn = w >> 5 & 31, rm = w >> 16 & 31, type = w >> 22 & 3;
	bool sf = w >> 31, dbl = type == 1;
	uint64_t n = s->v[rn].d[0], m = s->v[rm].d[0], r;
	if (w >> 29 & 3) return false;
	if (type == 0) { n = (uint32_t)n; m = (uint32_t)m; }

	if (w >> 24 & 1) {		/* a +- n * m */
		uint64_t a = s->v[w >> 10 & 31].d[0], flip = sign_bit(dbl);
		if (sf || type > 1) return false;
		if (w >> 21 & 1) a ^= flip;
		if ((w >> 21 & 1) != (w >> 15 & 1)) n ^= flip;
		r = fp_op(FMLA, dbl, n, m, a);
		goto done;
	}
	if (!(w >> 21 & 1)) {		/* fixed point */
		unsigned op = w >> 16 & 31, fraction = 64 - (w >> 10 & 63);
		if (type > 1 || (!sf && fraction > 32)) return false;
		unsigned bits = sf ? 64 : 32;
		uint64_t x = rn == 31 ? 0 : s->x[rn];
		if (op == 2 || op == 3) {
			r = from_int(x, op == 2, bits, dbl, (int)fraction);
			goto done;
		}
		if (op != 0x18 && op != 0x19) return false;
		x = to_int(ldexp(as_double(dbl, n), (int)fraction), ZERO, op == 0x18, bits);
		if (rd != 31) s->x[rd] = x;
		return true;
	}
	if (!(w >> 10 & 63)) {		/* between FP and general registers */
		unsigned op = w >> 16 & 7, mode = w >> 19 & 3, bits = sf ? 64 : 32;
		uint64_t x = rn == 31 ? 0 : s->x[rn];
		if (op >= 6) {
			if (mode == 1 && type == 2 && sf) {
				if (op == 6) { if (rd != 31) s->x[rd] = s->v[rn].d[1]; }
				else s->v[rd].d[1] = x;
				return true;
			}
			if (mode || type != (unsigned)sf) return false;
			if (op == 6) { if (rd != 31) s->x[rd] = n; return true; }
			r = sf ? x : (uint32_t)x;
			goto done;
		}
		if (type > 1) return false;
		if (op == 2 || op == 3) {
			if (mode) return false;
			r = from_int(x, op == 2, bits, dbl, 0);
			goto done;
		}
		if (op >= 4 && mode) return false;
		x = to_int(as_double(dbl, n), op >= 4 ? AWAY : (enum round)mode, !(op & 1), bits);
		if (rd != 31) s->x[rd] = x;
		return true;
	}
	if (sf) return false;
	if ((w >> 10 & 31) == 16) {	/* one source */
		unsigned op = w >> 15 & 63;
		if (op >= 4 && op <= 7) {	/* fcvt between sizes */
			unsigned to = op - 4;
			if (to == type || to == 2 || type == 2) return false;
			if (type == 3) r = to ? half_to_double((uint16_t)n) : half_to_single((uint16_t)n);
			else if (to == 3) r = double_to_half(dbl ? g_from(n) : widen_nan(n));
			else r = to ? g_bits(widen_nan(n)) : narrow(n);
			goto done;
		}
		if (type > 1) return false;
		switch (op) {
		case 0: r = n; break;
		case 1: r = n & ~sign_bit(dbl); break;
		case 2: r = n ^ sign_bit(dbl); break;
		case 3: r = fp_sqrt(dbl, n); break;
		case 8: case 9: case 10: case 11: case 12: case 14: case 15:
			r = fp_round(dbl, n, frint_modes[op & 7]); break;
		default: return false;
		}
		goto done;
	}
	if (type > 1) return false;
	if ((w >> 10 & 15) == 8) {	/* fcmp */
		if ((w >> 14 & 3) || (w & 7)) return false;
		compare(s, as_double(dbl, n), w >> 3 & 1 ? 0 : as_double(dbl, m));
		return true;
	}
	if ((w >> 10 & 7) == 4) {	/* a constant */
		uint64_t b = w >> 13 & 255;
		if (rn) return false;
		r = dbl ? (b >> 7) << 63 | (b >> 6 & 1 ? 0x3fc0UL : 0x4000UL) << 48 | (b & 63) << 48
		        : (b >> 7) << 31 | (b >> 6 & 1 ? 0x3e000000UL : 0x40000000UL) | (b & 63) << 19;
		goto done;
	}
	switch (w >> 10 & 3) {
	case 1:
		if (condition(s, w >> 12 & 15)) compare(s, as_double(dbl, n), as_double(dbl, m));
		else set_nzcv(s, (uint64_t)(w & 15) << 28);
		return true;
	case 2: {
		static const uint8_t ops[16] = { FMUL, FDIV, FADD, FSUB, FMAX, FMIN, FMAXNM,
			FMINNM, FNMUL, FP_NONE, FP_NONE, FP_NONE, FP_NONE, FP_NONE, FP_NONE, FP_NONE };
		unsigned op = ops[w >> 12 & 15];
		if (op == FP_NONE) return false;
		r = fp_op(op, dbl, n, m, 0);
		goto done;
	}
	case 3:
		r = condition(s, w >> 12 & 15) ? n : m;
		goto done;
	}
	return false;
done:
	s->v[rd] = (union vreg){ .d = { r, 0 } };
	return true;
}

/* ---- vectors ------------------------------------------------------- */

static uint64_t get(const union vreg *v, unsigned size, unsigned i)
{
	switch (size) {
	case 0:  return v->b[i];
	case 1:  return v->h[i];
	case 2:  return v->s[i];
	default: return v->d[i];
	}
}
static void put(union vreg *v, unsigned size, unsigned i, uint64_t x)
{
	switch (size) {
	case 0:  v->b[i] = (uint8_t)x; break;
	case 1:  v->h[i] = (uint16_t)x; break;
	case 2:  v->s[i] = (uint32_t)x; break;
	default: v->d[i] = x; break;
	}
}
static int64_t sign(uint64_t x, unsigned size)
{
	unsigned k = 64 - (8u << size);
	return (int64_t)(x << k) >> k;
}
static uint64_t ones(unsigned size) { return size == 3 ? ~0UL : (1UL << (8u << size)) - 1; }

/* The bits of each of two bytes in the opposite order. */
static uint64_t swap_bits(uint64_t x)
{
	x = (x >> 4 & 0x0f0f) | (x & 0x0f0f) << 4;
	x = (x >> 2 & 0x3333) | (x & 0x3333) << 2;
	return (x >> 1 & 0x5555) | (x & 0x5555) << 1;
}

/* Into the range of a type of that size. */
static uint64_t saturate(__int128 x, unsigned size, bool uns)
{
	__int128 one = 1, hi = (one << ((8u << size) - !uns)) - 1, lo = uns ? 0 : -hi - 1;
	return (uint64_t)(x > hi ? hi : x < lo ? lo : x);
}

/* Shift to the left, or to the right for negative counts. */
static __int128 shift(__int128 x, int by, bool rounding)
{
	if (by >= 64) return x > 0 ? (__int128)1 << 126 : x < 0 ? -((__int128)1 << 126) : 0;
	if (by >= 0) return (__int128)((unsigned __int128)x << by);
	by = -by;
	if (by > 65) by = 65;
	if (rounding) x += (__int128)1 << (by - 1);
	return x >> by;
}

/* Two operands of equal type, element by element.  False: unknown. */
static bool same(unsigned op, bool u, unsigned size, uint64_t a, uint64_t b, uint64_t d, uint64_t *r)
{
	__int128 x = u ? (__int128)a : sign(a, size), y = u ? (__int128)b : sign(b, size);
	int by = (int8_t)b;
	switch (op) {
	case 0:  *r = (uint64_t)((x + y) >> 1); break;			/* hadd */
	case 1:  *r = saturate(x + y, size, u); break;			/* qadd */
	case 2:  *r = (uint64_t)((x + y + 1) >> 1); break;		/* rhadd */
	case 4:  *r = (uint64_t)((x - y) >> 1); break;			/* hsub */
	case 5:  *r = saturate(x - y, size, u); break;			/* qsub */
	case 6:  *r = x > y ? ~0UL : 0; break;				/* cmgt, cmhi */
	case 7:  *r = x >= y ? ~0UL : 0; break;				/* cmge, cmhs */
	case 8:  *r = by >= 64 ? 0 : (uint64_t)shift(x, by, false); break; /* shl */
	case 9:  *r = saturate(shift(x, by, false), size, u); break;	/* qshl */
	case 10: *r = by >= 64 ? 0 : (uint64_t)shift(x, by, true); break; /* rshl */
	case 11: *r = saturate(shift(x, by, true), size, u); break;	/* qrshl */
	case 12: *r = (uint64_t)(x > y ? x : y); break;			/* max */
	case 13: *r = (uint64_t)(x < y ? x : y); break;			/* min */
	case 14: *r = (uint64_t)(x > y ? x - y : y - x); break;		/* abd */
	case 15: *r = d + (uint64_t)(x > y ? x - y : y - x); break;	/* aba */
	case 16: *r = u ? a - b : a + b; break;
	case 17: *r = (u ? a == b : (a & b) != 0) ? ~0UL : 0; break;	/* cmeq, cmtst */
	case 18: *r = u ? d - a * b : d + a * b; break;			/* mls, mla */
	case 19:
		if (!u) { *r = a * b; break; }
		*r = 0;							/* pmul */
		if (size) return false;
		for (int i = 0; i < 8; i++) if (b >> i & 1) *r ^= a << i;
		break;
	case 22: {							/* sq(r)dmulh */
		unsigned bits = 8u << size;
		if (size != 1 && size != 2) return false;
		__int128 p = 2 * (__int128)sign(a, size) * sign(b, size);
		if (u) p += (__int128)1 << (bits - 1);
		*r = saturate(p >> bits, size, false);
		break;
	}
	default: return false;
	}
	return true;
}

/* The FP ones among them: opcode - 24, by U and the upper bit of size. */
static enum fp_op same_fp(unsigned op, bool u, bool upper, bool *pairs)
{
	static const uint8_t ops[2][2][8] = {
		{ { FMAXNM, FMLA, FADD, FMULX, FCMEQ, FP_NONE, FMAX, FRECPS },
		  { FMINNM, FMLS, FSUB, FP_NONE, FP_NONE, FP_NONE, FMIN, FRSQRTS } },
		{ { FMAXNM, FP_NONE, FADD, FMUL, FCMGE, FACGE, FMAX, FDIV },
		  { FMINNM, FP_NONE, FABD, FP_NONE, FCMGT, FACGT, FMIN, FP_NONE } } };
	*pairs = u && (op == 24 || op == 30 || (op == 26 && !upper));
	return ops[u][upper][op - 24];
}

bool simd_compute(union vreg *v, uint64_t *xr, uint32_t w)
{
	const unsigned rd = w & 31, rn = w >> 5 & 31, rm = w >> 16 & 31;
	const bool q = w >> 30 & 1, u = w >> 29 & 1, scalar = w >> 28 & 1;
	unsigned size = w >> 22 & 3, i;
	const union vreg n = v[rn], m = v[rm], d = v[rd];
	union vreg r = { .d = { 0, 0 } };

	if (w >> 31 || (w >> 25 & 7) != 7 || (scalar && !q)) return false;
	/* A scalar instruction is a vector instruction for one element. */
	const unsigned bytes = scalar ? 0 : q ? 16 : 8;
#define COUNT(size)	(scalar ? 1 : bytes >> (size))
#define EACH(size)	for (i = 0; i < COUNT(size); i++)

	if (w >> 24 & 1) goto immediate;

	if (!(w >> 21 & 1)) {
		if (!(w >> 15 & 1) && (w >> 10 & 1)) {		/* copies: dup, ins, umov, smov */
			unsigned imm5 = rm, imm4 = w >> 11 & 15, from = 0, at;
			if (size || !(imm5 & 15)) return false;
			while (!(imm5 >> from & 1)) from++;
			at = imm5 >> (from + 1);
			if (u) {
				if (!q || scalar) return false;
				r = d;
				put(&r, from, at, get(&n, from, imm4 >> from));
				v[rd] = r;
				return true;
			}
			uint64_t x = rn == 31 ? 0 : xr[rn];
			switch (imm4) {
			case 0:
				if (from == 3 && !q) return false;
				EACH(from) put(&r, from, i, get(&n, from, at));
				break;
			case 1:
				if (scalar || (from == 3 && !q)) return false;
				EACH(from) put(&r, from, i, x);
				break;
			case 3:
				if (scalar || !q) return false;
				r = d;
				put(&r, from, at, x);
				break;
			case 5: case 7:
				if (scalar || (imm4 == 7 && q != (from == 3))) return false;
				if (imm4 == 5 && from >= 2 + (unsigned)q) return false;
				x = get(&n, from, at);
				if (imm4 == 5) {
					x = (uint64_t)sign(x, from);
					if (!q) x = (uint32_t)x;
				}
				if (rd != 31) xr[rd] = x;
				return true;
			default: return false;
			}
			v[rd] = r;
			return true;
		}
		if (scalar) return false;
		if (w >> 15 & 1) {			/* sdot, udot */
			if ((w >> 10 & 63) != 0x25 || size != 2) return false;
			EACH(2) {
				uint32_t sum = d.s[i];
				for (unsigned k = 4 * i; k < 4 * i + 4; k++)
					sum += u ? (uint32_t)n.b[k] * m.b[k] : (uint32_t)(n.sb[k] * m.sb[k]);
				r.s[i] = sum;
			}
			v[rd] = r;
			return true;
		}
		if (u) {				/* ext */
			unsigned at = w >> 11 & 15;
			uint8_t both[32];
			if (size || (!q && at > 7)) return false;
			memcpy(both, n.b, bytes);
			memcpy(both + bytes, m.b, bytes);
			memcpy(r.b, both + at, bytes);
			v[rd] = r;
			return true;
		}
		if (w >> 11 & 1) {			/* uzp, trn, zip */
			unsigned kind = w >> 12 & 7, half = bytes >> size >> 1;
			bool second = kind >> 2;
			if (size == 3 && !q) return false;
			for (i = 0; i < half; i++) {
				unsigned a, b;		/* which elements are the next two */
				switch (kind & 3) {
				case 1:			/* uzp */
					put(&r, size, i,        get(&n, size, 2 * i + second));
					put(&r, size, i + half, get(&m, size, 2 * i + second));
					continue;
				case 2: a = b = 2 * i + second; break;
				case 3: a = b = i + (second ? half : 0); break;
				default: return false;
				}
				put(&r, size, 2 * i,     get(&n, size, a));
				put(&r, size, 2 * i + 1, get(&m, size, b));
			}
			v[rd] = r;
			return true;
		}
		/* tbl, tbx */
		unsigned limit = 16 * ((w >> 13 & 3) + 1);
		if (size) return false;
		for (i = 0; i < bytes; i++) {
			unsigned k = m.b[i];
			r.b[i] = k < limit ? v[(rn + k / 16) & 31].b[k % 16]
			       : w >> 12 & 1 ? d.b[i] : 0;
		}
		v[rd] = r;
		return true;
	}

	if (w >> 10 & 1) {				/* three of the same type */
		unsigned op = w >> 11 & 31;
		if (op == 3) {
			if (scalar) return false;
			for (i = 0; i < 2; i++) {
				uint64_t a = n.d[i], b = m.d[i], c = d.d[i], x;
				switch (u << 2 | size) {
				case 0:  x = a & b; break;
				case 1:  x = a & ~b; break;
				case 2:  x = a | b; break;
				case 3:  x = a | ~b; break;
				case 4:  x = a ^ b; break;
				case 5:  x = (c & a) | (~c & b); break;	/* bsl */
				case 6:  x = (b & a) | (~b & c); break;	/* bit */
				default: x = (b & c) | (~b & a); break;	/* bif */
				}
				r.d[i] = x;
			}
			if (!q) r.d[1] = 0;
			v[rd] = r;
			return true;
		}
		if (op >= 24) {
			bool pairs, dbl = size & 1;
			enum fp_op f = same_fp(op, u, size >> 1, &pairs);
			if (f == FP_NONE || (dbl && !q)) return false;
			if (scalar && (pairs || f < FMULX || (f == FMULX && u))) return false;
			size = 2 + dbl;
			if (pairs) {
				unsigned half = COUNT(size) / 2;
				for (i = 0; i < half; i++) {
					put(&r, size, i, fp_op(f, dbl, get(&n, size, 2 * i),
						get(&n, size, 2 * i + 1), 0));
					put(&r, size, i + half, fp_op(f, dbl, get(&m, size, 2 * i),
						get(&m, size, 2 * i + 1), 0));
				}
			} else {
				EACH(size) put(&r, size, i, fp_op(f, dbl, get(&n, size, i),
					get(&m, size, i), get(&d, size, i)));
			}
			v[rd] = r;
			return true;
		}
		if (!scalar && size == 3 && !q) return false;
		if (op == 20 || op == 21 || op == 23) {		/* smaxp, sminp, addp */
			unsigned half = COUNT(size) / 2, base = op == 20 ? 12 : op == 21 ? 13 : 16;
			if (scalar || (op != 23 && size == 3) || (op == 23 && u)) return false;
			for (i = 0; i < half; i++) {
				uint64_t x;
				same(base, u, size, get(&n, size, 2 * i), get(&n, size, 2 * i + 1), 0, &x);
				put(&r, size, i, x);
				same(base, u, size, get(&m, size, 2 * i), get(&m, size, 2 * i + 1), 0, &x);
				put(&r, size, i + half, x);
			}
			v[rd] = r;
			return true;
		}
		/* No 64-bit elements for these. */
		if (size == 3 && (op == 0 || op == 2 || op == 4 || (op >= 12 && op <= 15)
		               || op == 18 || op == 19)) return false;
		if (scalar && size != 3 && op != 1 && op != 5 && op != 9 && op != 11 && op != 22)
			return false;
		EACH(size) {
			uint64_t x;
			if (!same(op, u, size, get(&n, size, i), get(&m, size, i), get(&d, size, i), &x))
				return false;
			put(&r, size, i, x);
		}
		v[rd] = r;
		return true;
	}

	if (!(w >> 11 & 1)) {				/* results of another width */
		unsigned op = w >> 12 & 15, half = 8 >> size, up = q ? half : 0;
		if (scalar || size == 3) return false;
		if (op == 4 || op == 6) {			/* addhn, subhn */
			unsigned bits = 8u << size;
			r = d;
			if (!q) r.d[1] = 0;
			for (i = 0; i < half; i++) {
				uint64_t a = get(&n, size + 1, i), b = get(&m, size + 1, i);
				uint64_t x = op == 4 ? a + b : a - b;
				if (u) x += 1UL << (bits - 1);
				put(&r, size, i + up, x >> bits);
			}
			v[rd] = r;
			return true;
		}
		for (i = 0; i < half; i++) {
			uint64_t a = get(&n, size, i + up), b = get(&m, size, i + up);
			uint64_t old = get(&d, size + 1, i), x;
			if (op == 1 || op == 3) a = get(&n, size + 1, i);
			else if (!u) a = (uint64_t)sign(a, size);
			if (!u) b = (uint64_t)sign(b, size);
			uint64_t apart = (int64_t)(a - b) < 0 ? b - a : a - b;
			switch (op) {
			case 0: case 1: x = a + b; break;
			case 2: case 3: x = a - b; break;
			case 5:  x = old + apart; break;
			case 7:  x = apart; break;
			case 8:  x = old + a * b; break;
			case 10: x = old - a * b; break;
			case 12: x = a * b; break;
			case 14:
				if (u || size) return false;		/* pmull */
				x = 0;
				a &= 255; b &= 255;
				for (int k = 0; k < 8; k++) if (b >> k & 1) x ^= a << k;
				break;
			default: return false;				/* sqdmull and so on */
			}
			put(&r, size + 1, i, x);
		}
		v[rd] = r;
		return true;
	}

	/* One operand. */
	{
		unsigned op = w >> 12 & 31;
		unsigned group = w >> 17 & 15;
		if (group == 8) {				/* across all elements */
			if (op == 3 || op == 10 || op == 26 || op == 27) {
				if (scalar) {
					if (op != 27 || u || size != 3) return false;
					r.d[0] = n.d[0] + n.d[1];	/* addp d, v.2d */
					v[rd] = r;
					return true;
				}
				if (size == 3 || (size == 2 && !q) || (op == 27 && u)) return false;
				__int128 sum = 0;
				EACH(size) {
					uint64_t e = get(&n, size, i);
					__int128 x = u ? (__int128)e : sign(e, size);
					if (i == 0) sum = x;
					else if (op == 3 || op == 27) sum += x;
					else if (op == 10) { if (x > sum) sum = x; }
					else if (x < sum) sum = x;
				}
				put(&r, op == 3 ? size + 1 : size, 0, (uint64_t)sum);
				v[rd] = r;
				return true;
			}
			enum fp_op f = op == 12 ? size >> 1 ? FMINNM : FMAXNM
			             : op == 15 ? size >> 1 ? FMIN : FMAX
			             : op == 13 && !(size >> 1) ? FADD : FP_NONE;
			bool dbl = size & 1;
			if (!u || f == FP_NONE) return false;
			if (scalar) {				/* a pair */
				size = 2 + dbl;
				put(&r, size, 0, fp_op(f, dbl, get(&n, size, 0), get(&n, size, 1), 0));
			} else {
				if (dbl || !q || f == FADD) return false;
				uint64_t a = fp_op(f, false, n.s[0], n.s[1], 0);
				uint64_t b = fp_op(f, false, n.s[2], n.s[3], 0);
				r.d[0] = fp_op(f, false, a, b, 0);
			}
			v[rd] = r;
			return true;
		}
		if (group) return false;

		bool fp = (op >= 12 && op <= 15) || op >= 22;
		if (!fp) {
			if (size == 3 && !q) return false;
			if (scalar && op != 3 && op != 7 && op != 20 && op != 18 && size != 3) return false;
			switch (op) {
			case 0: case 1: {			/* rev64, rev32, rev16 */
				unsigned group_bytes = op ? 2 : u ? 4 : 8, e = 1u << size;
				if (scalar || e >= group_bytes || (op && u)) return false;
				for (i = 0; i < bytes; i++)
					r.b[i] = n.b[(i ^ (group_bytes - 1)) ^ (e - 1)];
				break;
			}
			case 2: case 6:				/* addlp, adalp */
				if (scalar || size == 3) return false;
				EACH(size + 1) {
					uint64_t a = get(&n, size, 2 * i), b = get(&n, size, 2 * i + 1);
					if (!u) { a = (uint64_t)sign(a, size); b = (uint64_t)sign(b, size); }
					put(&r, size + 1, i, a + b + (op == 6 ? get(&d, size + 1, i) : 0));
				}
				break;
			case 18: case 20: {			/* xtn, sqxtun, sqxtn, uqxtn */
				unsigned up = q && !scalar ? 8 >> size : 0;
				if (size == 3 || (scalar && op == 18 && !u)) return false;
				if (up) r = d;
				for (i = 0; i < (scalar ? 1 : 8u >> size); i++) {
					uint64_t a = get(&n, size + 1, i);
					if (op == 20) a = u ? saturate(a, size, true)
					                    : saturate(sign(a, size + 1), size, false);
					else if (u) a = saturate(sign(a, size + 1), size, true);
					put(&r, size, i + up, a);
				}
				break;
			}
			case 19:				/* shll */
				if (scalar || !u || size == 3) return false;
				for (i = 0; i < 8u >> size; i++)
					put(&r, size + 1, i, get(&n, size, i + (q ? 8 >> size : 0)) << (8 << size));
				break;
			default:
				EACH(size) {
					uint64_t a = get(&n, size, i), x;
					int64_t s = sign(a, size);
					unsigned bits = 8u << size;
					switch (op) {
					case 3:				/* suqadd, usqadd */
						x = get(&d, size, i);
						x = u ? saturate((__int128)x + s, size, true)
						      : saturate((__int128)sign(x, size) + a, size, false);
						break;
					case 4:				/* clz, cls */
						if (size == 3) return false;
						if (!u) a = (uint64_t)(s ^ s >> 1) & ones(size);
						x = a ? (uint64_t)__builtin_clzl(a) - (64 - bits) : bits;
						if (!u) x--;
						break;
					case 5:				/* cnt, not, rbit */
						if (scalar || size > u) return false;
						if (size) {
							x = swap_bits(a);
							break;
						}
						x = u ? ~a : (uint64_t)__builtin_popcountl(a);
						break;
					case 7:  x = saturate(u ? -(__int128)s : s < 0 ? -(__int128)s : s, size, false); break;
					case 8:  x = (u ? s >= 0 : s > 0) ? ~0UL : 0; break;
					case 9:  x = (u ? s <= 0 : s == 0) ? ~0UL : 0; break;
					case 10: if (u) return false; x = s < 0 ? ~0UL : 0; break;
					case 11: x = u || s < 0 ? -a : a; break;
					default: return false;
					}
					put(&r, size, i, x);
				}
			}
			v[rd] = r;
			return true;
		}

		/* Floating point. */
		bool upper = size >> 1, dbl = size & 1;
		if (op == 22 && !upper && !scalar && !u) {		/* fcvtn */
			unsigned up = q ? 1 : 0;
			if (up) r = d;
			if (dbl) for (i = 0; i < 2; i++) r.s[i + 2 * up] = narrow(n.d[i]);
			else for (i = 0; i < 4; i++) r.h[i + 4 * up] = double_to_half(widen_nan(n.s[i]));
			v[rd] = r;
			return true;
		}
		if (op == 23 && !upper && !scalar && !u) {		/* fcvtl */
			if (dbl) for (i = 0; i < 2; i++) r.d[i] = g_bits(widen_nan(n.s[i + 2 * q]));
			else for (i = 0; i < 4; i++) r.s[i] = half_to_single(n.h[i + 4 * q]);
			v[rd] = r;
			return true;
		}
		if (dbl && !q) return false;
		size = 2 + dbl;
		EACH(size) {
			uint64_t a = get(&n, size, i), x;
			unsigned bits = dbl ? 64 : 32;
			if (upper && op >= 12 && op <= 14) {	/* against zero */
				static const uint8_t f[2][3] = { { FCMGT, FCMEQ, FP_NONE }, { FCMGE, FP_NONE, FP_NONE } };
				if (op == 14 && u) return false;
				if (op == 14) x = fp_op(FCMGT, dbl, 0, a, 0);		/* fcmlt */
				else if (op == 13 && u) x = fp_op(FCMGE, dbl, 0, a, 0);	/* fcmle */
				else x = fp_op(f[u][op - 12], dbl, a, 0, 0);
			} else if (upper && op == 15) {
				if (scalar) return false;
				x = u ? a ^ sign_bit(dbl) : a & ~sign_bit(dbl);
			} else if (upper && u && op == 31) {
				if (scalar) return false;
				x = fp_sqrt(dbl, a);
			} else if (op == 24 || op == 25) {	/* frint* */
				static const uint8_t how[2][2][2] = {
					{ { NEAREST, DOWN }, { UP, ZERO } },
					{ { AWAY, NEAREST }, { 0xff, NEAREST } } };
				unsigned k = how[u][upper][op - 24];
				if (scalar || k == 0xff) return false;
				x = fp_round(dbl, a, k);
			} else if (op == 26 || op == 27) {	/* fcvt n, m, p, z */
				unsigned k = upper ? op == 26 ? UP : ZERO : op == 26 ? NEAREST : DOWN;
				x = to_int(as_double(dbl, a), k, !u, bits);
			} else if (op == 28 && !upper) {
				x = to_int(as_double(dbl, a), AWAY, !u, bits);
			} else if (op == 29 && !upper) {
				x = from_int(a, !u, bits, dbl, 0);
			} else {
				return false;
			}
			put(&r, size, i, x);
		}
		v[rd] = r;
		return true;
	}

immediate:
	if (!(w >> 10 & 1)) {				/* by one element of m */
		unsigned op = w >> 12 & 15, h = w >> 11 & 1, l = w >> 21 & 1;
		bool f = op == 1 || op == 5 || op == 9;
		if (f && size == 0) return false;
		if (f) {
			bool dbl = size & 1;
			if (!(size >> 1) || (dbl && (l || !q))) return false;
			unsigned k = dbl ? h : h << 1 | l;
			if (u && op != 9) return false;
			size = 2 + dbl;
			EACH(size) put(&r, size, i, fp_op(op == 1 ? FMLA : op == 5 ? FMLS : u ? FMULX : FMUL,
				dbl, get(&n, size, i), get(&m, size, k), get(&d, size, i)));
			v[rd] = r;
			return true;
		}
		if (op == 14) {					/* sdot, udot */
			if (scalar || size != 2) return false;
			EACH(2) {
				uint32_t sum = d.s[i];
				for (unsigned k = 0; k < 4; k++) {
					unsigned a = 4 * i + k, b = 4 * (h << 1 | l) + k;
					sum += u ? (uint32_t)n.b[a] * m.b[b] : (uint32_t)(n.sb[a] * m.sb[b]);
				}
				r.s[i] = sum;
			}
			v[rd] = r;
			return true;
		}
		if (size != 1 && size != 2) return false;
		uint64_t e = size == 1 ? v[rm & 15].h[h << 2 | l << 1 | (w >> 20 & 1)] : m.s[h << 1 | l];
		if (op == 2 || op == 6 || op == 10) {		/* the long ones */
			unsigned half = 8 >> size, up = q ? half : 0;
			if (scalar) return false;
			uint64_t b = u ? e : (uint64_t)sign(e, size);
			for (i = 0; i < half; i++) {
				uint64_t a = get(&n, size, i + up), old = get(&d, size + 1, i);
				if (!u) a = (uint64_t)sign(a, size);
				put(&r, size + 1, i, op == 2 ? old + a * b : op == 6 ? old - a * b : a * b);
			}
			v[rd] = r;
			return true;
		}
		unsigned how;
		if (op == 0 && u) how = 18;
		else if (op == 4 && u) how = 18 | 32;
		else if (op == 8 && !u) how = 19;
		else if ((op == 12 || op == 13) && !u) how = 22 | (op == 13 ? 32 : 0);
		else return false;
		if (scalar && op < 12) return false;
		EACH(size) {
			uint64_t x;
			same(how & 31, how >> 5, size, get(&n, size, i), e, get(&d, size, i), &x);
			put(&r, size, i, x);
		}
		v[rd] = r;
		return true;
	}

	if (size >> 1) return false;
	unsigned immh = w >> 19 & 15, op = w >> 11 & 31;
	if (!immh) {					/* a constant; movi is in cpu.c */
		unsigned cmode = w >> 12 & 15;
		uint64_t b = (w >> 16 & 7) << 5 | (w >> 5 & 31), x;
		if (scalar || size || (w >> 11 & 1)) return false;
		if (cmode == 15 && u && !q) return false;
		if (cmode < 12 && cmode & 1) {
			x = b << (cmode < 8 ? cmode >> 1 : cmode >> 1 & 1) * 8;
			if (cmode >= 8) x |= x << 16;
			x |= x << 32;
			for (i = 0; i < 2; i++) r.d[i] = u ? d.d[i] & ~x : d.d[i] | x;
			if (!q) r.d[1] = 0;
			v[rd] = r;
		}
		return true;
	}

	/* Shifts by a constant. */
	unsigned amount = w >> 16 & 127, e = 3;
	while (!(immh >> e & 1)) e--;
	unsigned bits = 8u << e;
	int right = (int)(2 * bits - amount), left = (int)(amount - bits);
	if (op >= 16 && op <= 19) {			/* narrowing */
		unsigned up = q && !scalar ? 8 >> e : 0;
		if (e == 3 || (scalar && op < 18 && !u)) return false;
		if (up) r = d;
		for (i = 0; i < (scalar ? 1 : 8u >> e); i++) {
			uint64_t a = get(&n, e + 1, i), x;
			bool from_signed = op < 18 ? u : !u, to_unsigned = u;
			__int128 y = shift(from_signed ? sign(a, e + 1) : (__int128)a, -right, op & 1);
			if (op < 18 && !u) x = (uint64_t)y;
			else x = saturate(y, e, to_unsigned);
			put(&r, e, i + up, x);
		}
		v[rd] = r;
		return true;
	}
	if (op == 20) {					/* sshll, ushll */
		if (scalar || e == 3) return false;
		for (i = 0; i < 8u >> e; i++) {
			uint64_t a = get(&n, e, i + (q ? 8 >> e : 0));
			put(&r, e + 1, i, (u ? a : (uint64_t)sign(a, e)) << left);
		}
		v[rd] = r;
		return true;
	}
	if (!scalar && e == 3 && !q) return false;
	if (op == 28 || op == 31) {			/* fixed point */
		bool dbl = e == 3;
		if (e < 2) return false;
		EACH(e) put(&r, e, i, op == 28 ? from_int(get(&n, e, i), !u, bits, dbl, right)
			: to_int(ldexp(as_double(dbl, get(&n, e, i)), right), ZERO, !u, bits));
		v[rd] = r;
		return true;
	}
	if (scalar && e != 3 && op != 12 && op != 14) return false;
	EACH(e) {
		uint64_t a = get(&n, e, i), old = get(&d, e, i), x;
		__int128 y = u ? (__int128)a : sign(a, e);
		switch (op) {
		case 0:  x = (uint64_t)shift(y, -right, false); break;
		case 2:  x = old + (uint64_t)shift(y, -right, false); break;
		case 4:  x = (uint64_t)shift(y, -right, true); break;
		case 6:  x = old + (uint64_t)shift(y, -right, true); break;
		case 8: {						/* sri */
			uint64_t keep = right == (int)bits ? ones(e) : ones(e) & ~(ones(e) >> right);
			if (!u) return false;
			x = (old & keep) | (right == 64 ? 0 : a >> right);
			break;
		}
		case 10:						/* shl, sli */
			x = a << left;
			if (u) x |= old & ((1UL << left) - 1);
			break;
		case 12:						/* sqshlu */
			if (!u) return false;
			x = saturate(shift(sign(a, e), left, false), e, true);
			break;
		case 14: x = saturate(shift(y, left, false), e, u); break;
		default: return false;
		}
		put(&r, e, i, x);
	}
	v[rd] = r;
	return true;
}
