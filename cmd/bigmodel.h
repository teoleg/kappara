/*
 * cmd/bigmodel.h -- run the language model at /dev/model (ADR-0005)
 *
 * A Llama-style transformer with 4-bit weights.  tools/convert-model.py writes
 * the file, tools/ask-model.c runs this code on the machine that builds
 * kappara, and tellme uses it to word its answers.
 *
 * Speed decides the design.  The phone has QEMU without a JIT: every instruction
 * costs about the same, a vector of 256 bytes twice as much as an addition.  So
 * everything big works on whole vectors of 2048 bits, and the order of the
 * weights is the order in which one loop reads them:
 *
 *   A block is 256 rows and 128 columns.  First come the scales, a byte for
 *   each 32 weights of a row: 4 vectors, in which lane r has the 4 bytes of row
 *   r.  Then the weights, 4 vectors for each 8 columns.  Lane r has 4 bytes, with
 *   columns 0-3 in the low halves and 4-7 in the high halves.  A stored 8 is 0.
 *
 * The inputs are rounded to 1 byte, with a scale for each 64 of them.  A few
 * inputs are far larger than the rest, and one scale for all would lose the rest:
 * 68 instead of 76 of 80 questions right.
 *
 * Keys and values of earlier tokens are kept in 1 byte per number, 98 KB per
 * token, in the same kind of order.
 */
#ifndef CMD_BIGMODEL_H
#define CMD_BIGMODEL_H

#include "maths.h"
#include "../include/kappara/io/model_req.h"

#define BIG_BATCH	4		/* tokens read at the same time */
#define BIG_HEAD	64		/* numbers per attention head */
#define BIG_DIM_MAX	2048
#define BIG_FFN_MAX	8192
#define BIG_WORKERS	3

#define TOK_START	1		/* <|im_start|> */
#define TOK_END		2		/* <|im_end|> */

struct big_file {			/* the first page of the file */
	char     magic[8];		/* "KAPMODEL" */
	uint64_t size;
	uint32_t shape_sum, zero, sum, zero2;
	uint32_t dim, ffn, layers, heads, vocab, pairs, text;
	float    log_theta;	/* how fast positions turn, see big_open() */
	uint32_t ahead;		/* where big_ahead() looks, in 4096 bytes, or 0 */
};

struct big_matrix {
	const float   *scale;		/* one per row */
	const uint8_t *w;
	int rows, cols;
};

struct big_layer {
	const float *norm1, *norm2;
	struct big_matrix q, k, v, o, gate, up, down;
};

static const struct big_file *big;
static struct big_layer      *big_layer;
static struct big_matrix      big_embed;
static const float           *big_norm;
static const uint32_t        *big_text_at, *big_pair;	/* a, b, rank, joined */
static const char            *big_text;
static int                    big_byte[256];		/* the token of one byte */
static float                  big_speed[BIG_HEAD / 2];	/* how fast each pair turns */

/* Working memory for one of the tokens that are read at the same time. */
struct big_token {
	float x[BIG_DIM_MAX], in[BIG_DIM_MAX], out[BIG_DIM_MAX];
	float q[BIG_DIM_MAX], k[BIG_DIM_MAX], v[BIG_DIM_MAX];
	float gate[BIG_FFN_MAX], up[BIG_FFN_MAX];
	float sin[BIG_HEAD / 2], cos[BIG_HEAD / 2];
};
static struct big_token *big_tok;	/* BIG_BATCH of them */
static int     big_n;			/* how many are in use */
static float  *big_logits;
static int     big_room;		/* tokens that fit in the cache */
static int8_t *big_keys, *big_values;
static float  *big_kscale, *big_vscale;

/* The input of a multiplication, in the order in which it is read: for each 32
 * columns -8 * the sum of the inputs, of all tokens, then 16 inputs of each token
 * and the other 16; and after each 64 columns their scales, where 2^31 is big_top. */
static int8_t *big_in;
static float   big_top[BIG_BATCH];

/* Set when the machine under kappara computes the model (ADR-0007).  Then big_read(),
 * big_next(), big_rate() and big_ahead() only ask it; it runs the same code. */
static void (*big_remote)(const struct model_req *req, struct model_ans *ans);

/* ---- Several CPUs -------------------------------------------------- */

/* A job is a number of parts.  Whoever is free takes the next one, so a slow CPU
 * takes fewer, and one that is not running at all holds up nobody.  The three
 * numbers are one word: a part can only be taken from the job it belongs to. */
static void   (*big_part)(int part);
static uint64_t big_job;	/* number of the job << 32 | parts << 16 | next */
static uint32_t big_done;	/* parts finished */

static int big_take(uint64_t now)
{
	int next = (int)(now & 0xffff), parts = (int)(now >> 16 & 0xffff);
	if (next >= parts) return 0;
	if (!__atomic_compare_exchange_n(&big_job, &now, now + 1, 0,
	                                 __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) return 1;
	big_part(next);
	__atomic_fetch_add(&big_done, 1, __ATOMIC_ACQ_REL);
	return 1;
}

static void big_run(void (*part)(int), int parts)
{
	uint64_t job = (__atomic_load_n(&big_job, __ATOMIC_RELAXED) >> 32) + 1;
	big_part = part;
	__atomic_store_n(&big_done, 0, __ATOMIC_RELAXED);
	__atomic_store_n(&big_job, job << 32 | (uint64_t)parts << 16, __ATOMIC_RELEASE);
	while (big_take(__atomic_load_n(&big_job, __ATOMIC_ACQUIRE))) ;
	while (__atomic_load_n(&big_done, __ATOMIC_ACQUIRE) < (uint32_t)parts) ;
}

/* The other threads.  They look for work without a system call, because one from
 * another CPU than the first has to move there.  With nothing to do for half a second
 * they sleep in read() until big_read() wakes them.  The writing end is the main thread's
 * only, so when that ends, however it does, read() returns 0 and they end too. */
static int big_pipe[2] = { -1, -1 };
static uint32_t big_sleeping;

static long big_ms(void);

static void big_worker(void)
{
	char c;
	for (;;) {
		uint32_t idle = 0;
		for (long since = 0; ; ) {
			if (big_take(__atomic_load_n(&big_job, __ATOMIC_ACQUIRE))) {
				idle = 0;
				since = 0;
			} else if (++idle % 1024 == 0) {
				long now = big_ms();
				if (!since) since = now;
				else if (now - since > 500) break;
			}
		}
		__atomic_fetch_add(&big_sleeping, 1, __ATOMIC_ACQ_REL);
		if (read(big_pipe[0], &c, 1) != 1) return;
	}
}

static void big_wake(void)
{
	if (!__atomic_load_n(&big_sleeping, __ATOMIC_ACQUIRE)) return;
	uint32_t n = __atomic_exchange_n(&big_sleeping, 0, __ATOMIC_ACQ_REL);
	if (n && write(big_pipe[1], "wakewake", n) < 0) die("cannot wake a thread");
}

/* ---- Vectors ------------------------------------------------------- */

#ifdef HAS_SVE_CODE

#define SVE __attribute__((target("arch=armv8.6-a+sve2+i8mm")))
#define ALL svptrue_b32()

static long big_ms(void)
{
	uint64_t t, f;
	__asm__ volatile ("mrs %0, cntvct_el0; mrs %1, cntfrq_el0" : "=r"(t), "=r"(f));
	return (long)(t / (f / 1000));
}


/* The two loops that take nearly all the time.  p0 is all; z25, or an AND, keeps
 * every other byte.  In each: load weights, split them into halves, multiply
 * by the inputs; after 32 columns multiply by the scale of the weights (their
 * sum fits in 16 bits), after 64 by the scale of the inputs. */
#define A(s)		s "\n"
#define EACH2(m)	m(0) m(1)
#define EACH4(m)	m(0) m(1) m(2) m(3)

/* One token, 256 rows: sums in z8-11, of 64 columns in z12-15, of 32 in z16-19. */
#define DOT(v, at, x, lo, hi)						\
	A("ld1d {z0.d}, p0/z, [%[w], #" #at ", mul vl]")		\
	A("lsr z1.b, z0.b, #4") A("and z0.b, z0.b, #15")		\
	A("usdot z1" #v ".s, z0.b, " x ".b[" #lo "]")			\
	A("usdot z1" #v ".s, z1.b, " x ".b[" #hi "]")
#define DOTS16(x)							\
	DOT(6, 0, x, 0, 1) DOT(7, 1, x, 0, 1) DOT(8, 2, x, 0, 1) DOT(9, 3, x, 0, 1) \
	DOT(6, 4, x, 2, 3) DOT(7, 5, x, 2, 3) DOT(8, 6, x, 2, 3) DOT(9, 7, x, 2, 3) \
	A("add %[w], %[w], #2048")
#define DOTS32								\
	A("ld1rw {z16.s}, p0/z, [%[in]]") A("add %[in], %[in], #4")	\
	A("mov z17.d, z16.d") A("mov z18.d, z16.d") A("mov z19.d, z16.d") \
	A("ld1rqb {z2.b}, p0/z, [%[in]]")				\
	A("ld1rqb {z3.b}, p0/z, [%[in], #16]") A("add %[in], %[in], #32") \
	DOTS16("z2") DOTS16("z3")
#define SCALE_A(k, b, s)						\
	A("and z0.d, z2" #k ".d, z25.d") A("smullb z1" #b ".s, z1" #s ".h, z0.h")
#define SCALE_B(k, b, s)						\
	A("lsr z0.h, z2" #k ".h, #8") A("smlalb z1" #b ".s, z1" #s ".h, z0.h")
#define ADD_UP(v, b, s)							\
	A("smulh z0.s, z1" #b ".s, z24.s") A("add z" #v ".s, z" #v ".s, z0.s")
#define COLUMNS64							\
	DOTS32 SCALE_A(0, 2, 6) SCALE_A(1, 3, 7) SCALE_A(2, 4, 8) SCALE_A(3, 5, 9) \
	DOTS32 SCALE_B(0, 2, 6) SCALE_B(1, 3, 7) SCALE_B(2, 4, 8) SCALE_B(3, 5, 9) \
	A("ld1rw {z24.s}, p0/z, [%[in]]") A("add %[in], %[in], #4")	\
	ADD_UP(8, 2, 6) ADD_UP(9, 3, 7) ADD_UP(10, 4, 8) ADD_UP(11, 5, 9)
#define ZERO(v)		A("mov z" #v ".d, #0")
#define SCALES(v)	A("ld1d {z2" #v ".d}, p0/z, [%[w], #" #v ", mul vl]")
#define UPPER(v)	A("lsr z2" #v ".s, z2" #v ".s, #16")

SVE static void big_rows1(int32_t *sum, const uint8_t *w, const int8_t *in, long cols)
{
	__asm__ volatile (
		A("ptrue p0.b") A("mov z25.h, #255")
		ZERO(8) ZERO(9) ZERO(10) ZERO(11)
		A("1:") EACH4(SCALES) A("add %[w], %[w], #1024")
		COLUMNS64 EACH4(UPPER) COLUMNS64
		A("subs %[n], %[n], #128") A("b.ne 1b")
		A("st1w {z8.s}, p0, [%[sum]]") A("st1w {z9.s}, p0, [%[sum], #1, mul vl]")
		A("st1w {z10.s}, p0, [%[sum], #2, mul vl]")
		A("st1w {z11.s}, p0, [%[sum], #3, mul vl]")
		: [w]"+r"(w), [in]"+r"(in), [n]"+r"(cols) : [sum]"r"(sum)
		: "memory", "cc", "p0", "z0", "z1", "z2", "z3", "z8", "z9", "z10", "z11",
		  "z12", "z13", "z14", "z15", "z16", "z17", "z18", "z19", "z20", "z21",
		  "z22", "z23", "z24", "z25");
}

/* Four tokens, 128 rows.  Loading and splitting the weights is done once for all.
 * Sums in z8-15, of 64 columns in z24-31, of 32 in z16-23: two for each token. */
#define TIMES(t, v, lo, hi)						\
	A("usdot z" #v ".s, z4.b, z" #t ".b[" #lo "]")			\
	A("usdot z" #v ".s, z5.b, z" #t ".b[" #hi "]")
#define HALVES(at)							\
	A("ld1d {z4.d}, p0/z, [%[w], #" #at ", mul vl]")		\
	A("lsr z5.b, z4.b, #4") A("and z4.b, z4.b, #15")
#define X4DOT(at, lo, hi)						\
	HALVES(at) TIMES(0, 16, lo, hi) TIMES(1, 18, lo, hi)		\
		   TIMES(2, 20, lo, hi) TIMES(3, 22, lo, hi)
#define X4DOT1(at, lo, hi)						\
	HALVES(at) TIMES(0, 17, lo, hi) TIMES(1, 19, lo, hi)		\
		   TIMES(2, 21, lo, hi) TIMES(3, 23, lo, hi)
#define X4DOTS16							\
	A("ld1rqb {z0.b}, p0/z, [%[in]]") A("ld1rqb {z1.b}, p0/z, [%[in], #16]") \
	A("ld1rqb {z2.b}, p0/z, [%[in], #32]") A("ld1rqb {z3.b}, p0/z, [%[in], #48]") \
	A("add %[in], %[in], #64")					\
	X4DOT(0, 0, 1) X4DOT1(1, 0, 1) X4DOT(4, 2, 3) X4DOT1(5, 2, 3)	\
	A("add %[w], %[w], #2048")
#define X4DOTS32							\
	A("ld1rw {z16.s}, p0/z, [%[in]]") A("ld1rw {z18.s}, p0/z, [%[in], #4]")	\
	A("ld1rw {z20.s}, p0/z, [%[in], #8]") A("ld1rw {z22.s}, p0/z, [%[in], #12]") \
	A("mov z17.d, z16.d") A("mov z19.d, z18.d")			\
	A("mov z21.d, z20.d") A("mov z23.d, z22.d")			\
	A("add %[in], %[in], #16") X4DOTS16 X4DOTS16
#define X4SCALE(op, b0, b1, b2, b3, s0, s1, s2, s3)			\
	A(op " z" #b0 ".s, z" #s0 ".h, z4.h") A(op " z" #b1 ".s, z" #s1 ".h, z4.h") \
	A(op " z" #b2 ".s, z" #s2 ".h, z4.h") A(op " z" #b3 ".s, z" #s3 ".h, z4.h")
#define X4ADD(b, v, at)							\
	A("smulh z4.s, z" #b ".s, z5.s") A("add z" #v ".s, z" #v ".s, z4.s")
#define X4COLUMNS64							\
	X4DOTS32							\
	A("mov z4.d, z6.d") A("and z4.h, z4.h, #255")			\
	X4SCALE("smullb", 24, 26, 28, 30, 16, 18, 20, 22)		\
	A("mov z4.d, z7.d") A("and z4.h, z4.h, #255")			\
	X4SCALE("smullb", 25, 27, 29, 31, 17, 19, 21, 23)		\
	X4DOTS32							\
	A("lsr z4.h, z6.h, #8") X4SCALE("smlalb", 24, 26, 28, 30, 16, 18, 20, 22) \
	A("lsr z4.h, z7.h, #8") X4SCALE("smlalb", 25, 27, 29, 31, 17, 19, 21, 23) \
	A("ld1rw {z5.s}, p0/z, [%[in]]") X4ADD(24, 8, 0) X4ADD(25, 9, 0) \
	A("ld1rw {z5.s}, p0/z, [%[in], #4]") X4ADD(26, 10, 0) X4ADD(27, 11, 0) \
	A("ld1rw {z5.s}, p0/z, [%[in], #8]") X4ADD(28, 12, 0) X4ADD(29, 13, 0) \
	A("ld1rw {z5.s}, p0/z, [%[in], #12]") X4ADD(30, 14, 0) X4ADD(31, 15, 0) \
	A("add %[in], %[in], #16")
#define STORE(v, at)	A("st1w {z" #v ".s}, p0, [%[sum], #" #at ", mul vl]")

SVE static void big_rows4(int32_t (*sum)[256], const uint8_t *w, const int8_t *in,
			  long cols)
{
	int32_t *second = sum[2];
	__asm__ volatile (
		A("ptrue p0.b")
		ZERO(8) ZERO(9) ZERO(10) ZERO(11) ZERO(12) ZERO(13) ZERO(14) ZERO(15)
		A("1:") A("ld1d {z6.d}, p0/z, [%[w]]")
		A("ld1d {z7.d}, p0/z, [%[w], #1, mul vl]") A("add %[w], %[w], #1024")
		X4COLUMNS64 A("lsr z6.s, z6.s, #16") A("lsr z7.s, z7.s, #16") X4COLUMNS64
		A("subs %[n], %[n], #128") A("b.ne 1b")
		STORE(8, 0) STORE(9, 1) STORE(10, 4) STORE(11, 5)
		A("mov %[sum], %[second]")
		STORE(12, 0) STORE(13, 1) STORE(14, 4) STORE(15, 5)
		: [w]"+r"(w), [in]"+r"(in), [n]"+r"(cols), [sum]"+r"(sum)
		: [second]"r"(second)
		: "memory", "cc", "p0", "z0", "z1", "z2", "z3", "z4", "z5", "z6", "z7",
		  "z8", "z9", "z10", "z11", "z12", "z13", "z14", "z15", "z16", "z17",
		  "z18", "z19", "z20", "z21", "z22", "z23", "z24", "z25", "z26", "z27",
		  "z28", "z29", "z30", "z31");
}

/* sum[token][row] for 256 rows from w on. */
static void big_rows(int32_t (*sum)[256], const uint8_t *w, int cols)
{
	if (big_n == 1) {
		big_rows1(sum[0], w, big_in, cols);
		return;
	}
	big_rows4(sum, w, big_in, cols);
	big_rows4((void *)(sum[0] + 128), w + 512, big_in, cols);
}

/* out = sum * scale * by, for 256 rows */
SVE static void big_floats(float *out, const int32_t *sum, const float *scale, float by)
{
	svbool_t all = svptrue_b32();
	for (int i = 0; i < 256; i += 64)
		svst1(all, out + i, svmul_x(all, svcvt_f32_x(all, svld1(all, sum + i)),
		                            svmul_x(all, svld1(all, scale + i), by)));
}

/* sum[t] = query * key of token t, for 64 tokens */
SVE static void big_match(int32_t *sum, const int8_t *keys, const int8_t *query)
{
	svbool_t all = svptrue_b8();
	svint32_t s = svdup_s32(0);
	for (int c = 0; c < BIG_HEAD; c += 16, keys += 1024) {
		svint8_t q = svld1rq(all, query + c);
#define K(n) svreinterpret_s8(svld1_vnum_s64(all, (const int64_t *)keys, n))
		s = svdot_lane(s, K(0), q, 0);
		s = svdot_lane(s, K(1), q, 1);
		s = svdot_lane(s, K(2), q, 2);
		s = svdot_lane(s, K(3), q, 3);
#undef K
	}
	svst1(all, sum, s);
}

/* sum[c] = the values of n tokens, each times its weight hi * 128 + lo */
SVE static void big_mix(int32_t *sum, const int8_t *values, const int8_t *hi,
			const int8_t *lo, int n)
{
	svbool_t all = svptrue_b8();
	svint32_t h = svdup_s32(0), l = h;
	for (int t = 0; t < n; t += 4, values += 256) {
		svint8_t v = svreinterpret_s8(svld1(all, (const int64_t *)values));
		h = svdot(h, v, svreinterpret_s8(svdup_s32(*(const int32_t *)(hi + t))));
		l = svdot(l, v, svreinterpret_s8(svdup_s32(*(const int32_t *)(lo + t))));
	}
	svst1(all, sum, svadd_x(all, svlsl_x(all, h, 7), l));
}

/* 0 when this CPU cannot run it: it needs SVE2 with 2048 bits, as QEMU has. */
static int has_sve2;		/* and USDOT: set by the program from AT_HWCAP2 */

/* In a function of its own, because the compiler may do this before the test. */
SVE static __attribute__((noinline)) int big_wide(void) { return svcntb() == 256; }

static int big_can_run(void) { return has_sve2 && big_wide(); }

#else	/* the same on another CPU */

#include <time.h>
static long big_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

#if defined(BIG_NEON) && !defined(BIG_PLAIN)	/* a real ARM chip: vectors of 128 bits, and SDOT */

#include <arm_neon.h>

#define NEON static inline __attribute__((always_inline))

/* 64 columns of n tokens and 4 * v rows, from this lane on. */
NEON void big_neon64(int32_t (*sum)[256], int lane, const uint8_t *scales, int which,
		     const uint8_t *w, const int8_t *in, const int n, const int v)
{
	const uint8x16_t half = vdupq_n_u8(15);
	int32x4_t b[BIG_BATCH][4];

	scales += 4 * lane;
	w += 4 * lane;
	for (int g = 0; g < 2; g++, w += 4096, in += 36 * n) {
		int32x4_t s[BIG_BATCH][4];
		for (int t = 0; t < n; t++)
			for (int i = 0; i < v; i++) s[t][i] = vld1q_dup_s32((const int32_t *)in + t);
#define EIGHT(at, x, lo, hi)							\
		for (int i = 0; i < v; i++) {					\
			uint8x16_t both = vld1q_u8(w + 1024 * at + 16 * i);	\
			int8x16_t  l = vreinterpretq_s8_u8(vandq_u8(both, half));	\
			int8x16_t  h = vreinterpretq_s8_u8(vshrq_n_u8(both, 4));	\
			for (int t = 0; t < n; t++) {				\
				int8x16_t y = vld1q_s8(in + 4 * n + 16 * (n * x + t));	\
				s[t][i] = vdotq_laneq_s32(s[t][i], l, y, lo);	\
				s[t][i] = vdotq_laneq_s32(s[t][i], h, y, hi);	\
			}							\
		}
		EIGHT(0, 0, 0, 1) EIGHT(1, 0, 2, 3) EIGHT(2, 1, 0, 1) EIGHT(3, 1, 2, 3)
#undef EIGHT
		for (int i = 0; i < v; i++) {
			uint32x4_t k = vld1q_u32((const uint32_t *)scales + 4 * i);
			k = vandq_u32(vshlq_u32(k, vdupq_n_s32(-8 * (which + g))), vdupq_n_u32(255));
			for (int t = 0; t < n; t++) {
				int32x4_t m = vmulq_s32(s[t][i], vreinterpretq_s32_u32(k));
				b[t][i] = g ? vaddq_s32(b[t][i], m) : m;
			}
		}
	}
	for (int t = 0; t < n; t++) {
		int32x4_t top = vld1q_dup_s32((const int32_t *)in + t);
		for (int i = 0; i < v; i++) {
			int64x2_t lo = vmull_s32(vget_low_s32(b[t][i]), vget_low_s32(top));
			int64x2_t hi = vmull_high_s32(b[t][i], top);
			int32_t *to = sum[t] + lane + 4 * i;
			vst1q_s32(to, vaddq_s32(vld1q_s32(to),
			          vuzp2q_s32(vreinterpretq_s32_s64(lo), vreinterpretq_s32_s64(hi))));
		}
	}
}

static void big_rows(int32_t (*sum)[256], const uint8_t *w, int cols)
{
	const int8_t *in = big_in;
	int n = big_n;

	memset(sum, 0, (size_t)n * sizeof(*sum));
	for (int c = 0; c < cols; c += 128) {
		const uint8_t *scales = w;
		w += 1024;
		for (int g = 0; g < 4; g += 2, w += 8192, in += 76 * n) {
			if (n == 1)
				for (int r = 0; r < 256; r += 16) big_neon64(sum, r, scales, g, w, in, 1, 4);
			else
				for (int r = 0; r < 256; r += 8)  big_neon64(sum, r, scales, g, w, in, 4, 2);
		}
	}
}

static void big_floats(float *out, const int32_t *sum, const float *scale, float by)
{
	for (int i = 0; i < 256; i += 4)
		vst1q_f32(out + i, vmulq_f32(vcvtq_f32_s32(vld1q_s32(sum + i)),
		                             vmulq_n_f32(vld1q_f32(scale + i), by)));
}

static void big_match(int32_t *sum, const int8_t *keys, const int8_t *query)
{
	for (int t = 0; t < 64; t += 16) {
		int32x4_t s[4] = { vdupq_n_s32(0), vdupq_n_s32(0), vdupq_n_s32(0), vdupq_n_s32(0) };
		for (int c = 0; c < BIG_HEAD; c += 16) {
			const int8_t *k = keys + 64 * c + 4 * t;
			int8x16_t q = vld1q_s8(query + c);
			for (int i = 0; i < 4; i++, k += 16) {
				s[i] = vdotq_laneq_s32(s[i], vld1q_s8(k),       q, 0);
				s[i] = vdotq_laneq_s32(s[i], vld1q_s8(k + 256), q, 1);
				s[i] = vdotq_laneq_s32(s[i], vld1q_s8(k + 512), q, 2);
				s[i] = vdotq_laneq_s32(s[i], vld1q_s8(k + 768), q, 3);
			}
		}
		for (int i = 0; i < 4; i++) vst1q_s32(sum + t + 4 * i, s[i]);
	}
}

static void big_mix(int32_t *sum, const int8_t *values, const int8_t *hi,
		    const int8_t *lo, int n)
{
	for (int c = 0; c < BIG_HEAD; c += 32) {
		int32x4_t h[8], l[8];
		for (int i = 0; i < 8; i++) h[i] = l[i] = vdupq_n_s32(0);
		for (int t = 0; t < n; t += 4) {
			int8x16_t by_h = vreinterpretq_s8_s32(vld1q_dup_s32((const int32_t *)(hi + t)));
			int8x16_t by_l = vreinterpretq_s8_s32(vld1q_dup_s32((const int32_t *)(lo + t)));
			for (int i = 0; i < 8; i++) {
				int8x16_t v = vld1q_s8(values + 64 * t + 4 * c + 16 * i);
				h[i] = vdotq_s32(h[i], v, by_h);
				l[i] = vdotq_s32(l[i], v, by_l);
			}
		}
		for (int i = 0; i < 8; i++)
			vst1q_s32(sum + c + 4 * i, vaddq_s32(vshlq_n_s32(h[i], 7), l[i]));
	}
}

#else	/* any CPU */

/* sum[lane] += the 4 weights of each of 256 lanes * 4 inputs */
static inline void big_dot(int32_t *sum, const uint8_t *w, const int8_t *x)
{
#if defined(__AVX512VNNI__) && !defined(BIG_PLAIN)
	__m512i in = _mm512_set1_epi32(*(const int32_t *)x), half = _mm512_set1_epi8(15);
	__m512i in2 = _mm512_set1_epi32(*(const int32_t *)(x + 4));
	for (int i = 0; i < 256; i += 16) {
		__m512i b = _mm512_loadu_si512(w + 4 * i), s = _mm512_loadu_si512(sum + i);
		s = _mm512_dpbusd_epi32(s, _mm512_and_si512(b, half), in);
		s = _mm512_dpbusd_epi32(s, _mm512_and_si512(_mm512_srli_epi16(b, 4), half), in2);
		_mm512_storeu_si512(sum + i, s);
	}
#else
	for (int i = 0; i < 256; i++, w += 4)
		for (int j = 0; j < 4; j++)
			sum[i] += (w[j] & 15) * x[j] + (w[j] >> 4) * x[4 + j];
#endif
}

static void big_rows(int32_t (*sum)[256], const uint8_t *w, int cols)
{
	const int8_t *in = big_in;
	int32_t s[256], b[BIG_BATCH][256];
	memset(sum, 0, (size_t)big_n * sizeof(*sum));
	for (int c = 0; c < cols; c += 128) {
		const uint8_t *k = w;
		w += 1024;
		for (int g = 0; g < 4; g++, w += 4096) {
			for (int t = 0; t < big_n; t++) {
				const int8_t *x = in + 4 * big_n + 16 * t;
				for (int i = 0; i < 256; i++) s[i] = ((const int32_t *)in)[t];
				big_dot(s, w, x);
				big_dot(s, w + 1024, x + 8);
				big_dot(s, w + 2048, x + 16 * big_n);
				big_dot(s, w + 3072, x + 16 * big_n + 8);
				for (int i = 0; i < 256; i++)
					b[t][i] = (g & 1 ? b[t][i] : 0) + s[i] * k[4 * i + g];
			}
			in += 36 * big_n;
			if (!(g & 1)) continue;
			for (int t = 0; t < big_n; t++, in += 4)
				for (int i = 0; i < 256; i++)
					sum[t][i] += (int32_t)((int64_t)b[t][i] * *(const int32_t *)in >> 32);
		}
	}
}

static void big_floats(float *out, const int32_t *sum, const float *scale, float by)
{
	for (int i = 0; i < 256; i++) out[i] = (float)sum[i] * (scale[i] * by);
}

static void big_match(int32_t *sum, const int8_t *keys, const int8_t *query)
{
	memset(sum, 0, 64 * sizeof(*sum));
	for (int c = 0; c < BIG_HEAD; c += 4)
		for (int t = 0; t < 64; t++, keys += 4)
			for (int j = 0; j < 4; j++) sum[t] += keys[j] * query[c + j];
}

static void big_mix(int32_t *sum, const int8_t *values, const int8_t *hi,
		    const int8_t *lo, int n)
{
	memset(sum, 0, BIG_HEAD * sizeof(*sum));
	for (int t = 0; t < n; t += 4)
		for (int c = 0; c < BIG_HEAD; c++, values += 4)
			for (int j = 0; j < 4; j++)
				sum[c] += values[j] * (hi[t + j] * 128 + lo[t + j]);
}

#endif

static int big_can_run(void) { return 1; }

#endif

/* The largest absolute value of n numbers, and never 0. */
static float big_largest(const float *a, int n)
{
	const i4 no_sign = { 0x7fffffff, 0x7fffffff, 0x7fffffff, 0x7fffffff };
	v4 max = v4_all(1e-20f);
	for (int i = 0; i < n; i += 4) {
		v4 f = (v4)((i4)V(a + i) & no_sign);
		i4 more = f > max;
		max = (v4)(((i4)f & more) | ((i4)max & ~more));
	}
	float m = max[0];
	for (int i = 1; i < 4; i++) if (max[i] > m) m = max[i];
	return m;
}

/* Round to whole numbers: adding 1.5 * 2^23 leaves them in the lowest bits. */
static inline i4 big_whole(v4 a) { return (i4)(a + 12582912.0f) - 0x4B400000; }

static void big_bytes(int8_t *out, const float *in, int n, float by)
{
	for (int i = 0; i < n; i += 4) {
		i4 b = big_whole(V(in + i) * by);
		for (int j = 0; j < 4; j++) out[i + j] = (int8_t)b[j];
	}
}

/* ---- The parts of a layer ------------------------------------------ */

/* Prepare big_in from the array at this offset in each token. */
static void big_input(size_t from, int cols)
{
	int8_t bytes[64];
	int n = big_n;
	for (int t = 0; t < n; t++) {
		const float *in = (const float *)((const char *)&big_tok[t] + from);
		float max[BIG_FFN_MAX / 64], top = 0;
		for (int c = 0; c < cols; c += 64) {
			max[c / 64] = big_largest(in + c, 64);
			if (max[c / 64] > top) top = max[c / 64];
		}
		big_top[t] = top / 127 * 2;
		for (int c = 0; c < cols; c += 64) {
			int8_t *to = big_in + c / 64 * 76 * n;
			big_bytes(bytes, in + c, 64, 127 / max[c / 64]);
			for (int g = 0; g < 2; g++, to += 36 * n) {
				int sum = 0;
				for (int i = 0; i < 32; i++) sum += bytes[32 * g + i];
				((int32_t *)to)[t] = -8 * sum;
				memcpy(to + 4 * n + 16 * t, bytes + 32 * g, 16);
				memcpy(to + 20 * n + 16 * t, bytes + 32 * g + 16, 16);
			}
			((int32_t *)to)[t] = (int32_t)(max[c / 64] / top * 2147483520.0f);
		}
	}
}

/* Multiply up to three matrices with the same input. */
static struct { const struct big_matrix *a; float *out; } big_todo[3];

static void big_part_multiply(int part)
{
	int32_t sum[BIG_BATCH][256] __attribute__((aligned(256)));
	int i = 0;
	for (; part >= big_todo[i].a->rows / 256; i++) part -= big_todo[i].a->rows / 256;
	const struct big_matrix *a = big_todo[i].a;
	big_rows(sum, a->w + (long)part * a->cols * 136, a->cols);
	for (int t = 0; t < big_n; t++)
		big_floats((float *)((char *)big_todo[i].out + t * (long)sizeof(*big_tok))
		           + 256 * part, sum[t], a->scale + 256 * part, big_top[t]);
}

static void big_multiply(const struct big_matrix *a, float *a_out,
			 const struct big_matrix *b, float *b_out,
			 const struct big_matrix *c, float *c_out)
{
	int rows = a->rows + (b ? b->rows : 0) + (c ? c->rows : 0);
	big_todo[0].a = a; big_todo[0].out = a_out;
	big_todo[1].a = b; big_todo[1].out = b_out;
	big_todo[2].a = c; big_todo[2].out = c_out;
	big_run(big_part_multiply, rows / 256);
}

/* Scale to unit root-mean-square, then by the learned weights. */
static void big_norm_to(float *out, const float *in, const float *w)
{
	v4 ss = v4_all(0);
	for (int i = 0; i < (int)big->dim; i += 4) ss += V(in + i) * V(in + i);
	float s = 1.0f / __builtin_sqrtf(v4_sum(ss) / (float)big->dim + 1e-5f);
	for (int i = 0; i < (int)big->dim; i += 4) V(out + i) = V(in + i) * V(w + i) * s;
}

/* Position is told by turning pairs of numbers, each at its own speed. */
static void big_turn(float *a, const struct big_token *t)
{
	const int half = BIG_HEAD / 2;
	for (int i = 0; i < half; i += 4) {
		v4 x = V(a + i), y = V(a + half + i), s = V(t->sin + i), c = V(t->cos + i);
		V(a + i)        = x * c - y * s;
		V(a + half + i) = y * c + x * s;
	}
}

static int big_now_layer, big_pos;	/* of the first of the big_n tokens */

/* One head: keep the keys and values of the new tokens, and give each a mix of the
 * values up to its own, by how well their keys match its query. */
static void big_part_attend(int h)
{
	long head  = (long)big_now_layer * big->heads + h, from = h * BIG_HEAD;
	int8_t *keys   = big_keys   + head * big_room * BIG_HEAD;
	int8_t *values = big_values + head * big_room * BIG_HEAD;
	float  *kscale = big_kscale + head * big_room, *vscale = big_vscale + head * big_room;
	int8_t  b[BIG_HEAD] __attribute__((aligned(16)));

	for (int t = 0; t < big_n; t++) {
		int p = big_pos + t;
		float *k = big_tok[t].k + from, *v = big_tok[t].v + from, max;
		big_turn(big_tok[t].q + from, &big_tok[t]);
		big_turn(k, &big_tok[t]);
		max = big_largest(k, BIG_HEAD);
		kscale[p] = max / 127;
		big_bytes(b, k, BIG_HEAD, 127 / max);
		int32_t *to = (int32_t *)(keys + p / 64 * 4096) + p % 64;
		for (int c = 0; c < BIG_HEAD; c += 4) to[16 * c] = *(int32_t *)(b + c);
		max = big_largest(v, BIG_HEAD);
		vscale[p] = max / 127;
		big_bytes(b, v, BIG_HEAD, 127 / max);
		for (int c = 0; c < BIG_HEAD; c++) values[p / 4 * 256 + 4 * c + p % 4] = b[c];
	}
	for (int t = 0; t < big_n; t++) {
		int n = big_pos + t + 1, n4 = (n + 3) & ~3;
		int32_t sum[(n + 63) & ~63] __attribute__((aligned(256)));
		float   att[(n + 63) & ~63];
		int8_t  hi[n4], lo[n4];
		float  *q = big_tok[t].q + from, max = big_largest(q, BIG_HEAD);
		big_bytes(b, q, BIG_HEAD, 127 / max);
		for (int p = 0; p < n; p += 64) big_match(sum + p, keys + p * BIG_HEAD, b);
		for (int p = 0; p < n; p += 4)
			V(att + p) = __builtin_convertvector(*(i4 *)(sum + p), v4)
			             * V(kscale + p) * (max / 127 / 8);	/* 8: root of 64 */
		softmax(att, n);
		for (int p = 0; p < n; p += 4) V(att + p) *= V(vscale + p);
		for (int p = n; p < n4; p++) att[p] = 0;
		max = big_largest(att, n4);
		for (int p = 0; p < n; p += 4) {
			i4 a = big_whole(V(att + p) * (16383 / max));
			for (int j = 0; j < 4; j++) {
				hi[p + j] = (int8_t)(a[j] >> 7);
				lo[p + j] = (int8_t)(a[j] & 127);
			}
		}
		big_mix(sum, values, hi, lo, n);
		for (int c = 0; c < BIG_HEAD; c += 4)
			V(big_tok[t].out + from + c) =
				__builtin_convertvector(*(i4 *)(sum + c), v4) * (max / 16383);
	}
}

/* gate = gate * sigmoid(gate) * up, a quarter of it */
static void big_part_gate(int part)
{
	int n = (int)big->ffn / 4;
	for (int t = 0; t < big_n; t++) {
		float *g = big_tok[t].gate + part * n, *u = big_tok[t].up + part * n;
		for (int i = 0; i < n; i += 4)
			V(g + i) = V(g + i) / (v4_exp(-V(g + i)) + 1.0f) * V(u + i);
	}
}

/* ---- The model ----------------------------------------------------- */

/* The numbers a token starts with are its row of the matrix. */
static void big_embedding(float *out, int token)
{
	int lane = token % 256, cols = big_embed.cols;
	const uint8_t *w = big_embed.w + (long)(token / 256) * cols * 136 + 4 * lane;
	for (int c = 0; c < cols; c += 128, w += 1024 + 16384)
		for (int g = 0; g < 4; g++) {
			float scale = big_embed.scale[token] * w[g];
			for (int s = 0; s < 4; s++)
				for (int j = 0; j < 4; j++) {
					int b = w[1024 + 1024 * (4 * g + s) + j];
					out[c + 32 * g + 8 * s + j]     = scale * (float)((b & 15) - 8);
					out[c + 32 * g + 8 * s + j + 4] = scale * (float)((b >> 4) - 8);
				}
		}
}

/* sin and cos for 0 <= a < 1e5: reduce to |r| <= pi/4, then Taylor. */
static void big_sincos(double a, float *s, float *c)
{
	int    n = (int)(a * 0.63661977236758134 + 0.5);
	double r = a - n * 1.5707963267948966, z = r * r;
	double sn = r * (1 + z * (-1.0/6 + z * (1.0/120 + z * (-1.0/5040
	              + z * (1.0/362880)))));
	double cs = 1 + z * (-1.0/2 + z * (1.0/24 + z * (-1.0/720
	              + z * (1.0/40320 + z * (-1.0/3628800)))));
	*s = (float)(n & 1 ? cs : sn);
	*c = (float)(n & 1 ? sn : cs);
	if (n & 2) *s = -*s;
	if ((n + 1) & 2) *c = -*c;
}

/* Run n tokens, 1 or BIG_BATCH, that come after the first pos. */
static void big_read(const int *token, int n, int pos)
{
	if (big_remote) {
		struct model_req r = { .op = MODEL_READ, .at = pos, .n = n };
		struct model_ans a;
		memcpy(r.token, token, (size_t)n * sizeof(*token));
		big_remote(&r, &a);
		big_n   = n;
		big_pos = pos;
		return;
	}
	big_wake();
	big_n   = n;
	big_pos = pos;
	for (int t = 0; t < n; t++) {
		struct big_token *k = &big_tok[t];
		big_embedding(k->x, token[t]);
		for (int i = 0; i < BIG_HEAD / 2; i++)
			big_sincos((double)(pos + t) * big_speed[i], &k->sin[i], &k->cos[i]);
	}
	for (int l = 0; l < (int)big->layers; l++) {
		const struct big_layer *a = &big_layer[l];
		struct big_token *k = big_tok;
		int d = (int)big->dim;
		big_now_layer = l;
		for (int t = 0; t < n; t++) big_norm_to(k[t].in, k[t].x, a->norm1);
		big_input(offsetof(struct big_token, in), d);
		big_multiply(&a->q, k->q, &a->k, k->k, &a->v, k->v);
		big_run(big_part_attend, (int)big->heads);
		big_input(offsetof(struct big_token, out), d);
		big_multiply(&a->o, k->in, 0, 0, 0, 0);
		for (int t = 0; t < n; t++) {
			for (int i = 0; i < d; i += 4) V(k[t].x + i) += V(k[t].in + i);
			big_norm_to(k[t].in, k[t].x, a->norm2);
		}
		big_input(offsetof(struct big_token, in), d);
		big_multiply(&a->gate, k->gate, &a->up, k->up, 0, 0);
		big_run(big_part_gate, 4);
		big_input(offsetof(struct big_token, gate), (int)big->ffn);
		big_multiply(&a->down, k->out, 0, 0, 0, 0);
		for (int t = 0; t < n; t++)
			for (int i = 0; i < d; i += 4) V(k[t].x + i) += V(k[t].out + i);
	}
}

/* What comes after token t of those that big_read() has just read?  Fills big_logits and
 * returns the most likely token.  For more than one t, go up from 0: it needs
 * the place of the first. */
static int big_after(int t)
{
	int n = big_n, best = 0;
	if (t) memcpy(big_tok[0].x, big_tok[t].x, sizeof(big_tok[0].x));
	big_n = 1;
	big_norm_to(big_tok[0].in, big_tok[0].x, big_norm);
	big_input(offsetof(struct big_token, in), (int)big->dim);
	big_multiply(&big_embed, big_logits, 0, 0, 0, 0);
	big_n = n;
	for (int i = 1; i < (int)big->vocab; i++)
		if (big_logits[i] > big_logits[best]) best = i;
	return best;
}

/* The natural logarithm, for a >= 1e-300. */
static double big_log(double a)
{
	int e = 0;
	while (a > 1.4142135623730951) { a *= 0.5; e++; }
	while (a < 0.7071067811865476) { a *= 2; e--; }
	double s = (a - 1) / (a + 1), z = s * s;
	return e * 0.6931471805599453 + 2 * s * (1 + z * (1.0/3 + z * (1.0/5
	       + z * (1.0/7 + z * (1.0/9 + z * (1.0/11))))));
}

/* The same as big_after(), and how likely that token and `wanted` are, as logarithms. */
static int big_rate(int t, int wanted, float *score, float *wanted_score)
{
	if (big_remote) {
		struct model_req r = { .op = MODEL_NEXT, .at = big_pos + t, .n = wanted };
		struct model_ans a;
		big_remote(&r, &a);
		*score = a.score;
		*wanted_score = a.wanted;
		return a.best;
	}
	int   b = big_after(t);
	float top = big_logits[b];
	v4    all = v4_all(0);
	for (int i = 0; i < (int)big->vocab; i += 4) all += v4_exp(V(big_logits + i) - top);
	float rest = (float)big_log((double)v4_sum(all));
	*score = -rest;
	*wanted_score = big_logits[wanted] - top - rest;
	return b;
}

/* The most likely token after the last one that was read. */
static int big_next(void)
{
	float score, other;
	return big_remote ? big_rate(big_n - 1, 0, &score, &other) : big_after(big_n - 1);
}

/* ---- Text to tokens ------------------------------------------------ */

static int big_kind(int c)	/* of a character: 0 space, 1 letter, 2 digit, 3 other */
{
	if (c == ' ' || (c >= 9 && c <= 13)) return 0;
	if ((c | 32) >= 'a' && (c | 32) <= 'z') return 1;
	return c >= '0' && c <= '9' ? 2 : c >= 128 ? 1 : 3;
}

/* How long is the word that starts at s?  Only the pieces of a word are joined. */
static int big_word(const char *s)
{
	const unsigned char *u = (const unsigned char *)s;
	int n = 0;
	if (s[0] == '\'') {
		static const char *const ends[] = { "'s", "'t", "'re", "'ve", "'m", "'ll", "'d" };
		for (int i = 0; i < 7; i++)
			if (!strncmp(s, ends[i], strlen(ends[i]))) return (int)strlen(ends[i]);
	}
	if (big_kind(u[0]) == 2) return 1;
	if (big_kind(u[0]) == 0) {
		while (u[n] && big_kind(u[n]) == 0) n++;
		if (!u[n]) return n;
		if (n > 1) return n - 1;	/* the last one belongs to the next word */
		if (u[0] != ' ' || big_kind(u[1]) == 2) return 1;
	}
	int kind = big_kind(u[n]);
	while (u[n] && big_kind(u[n]) == kind) n++;
	return n;
}

/* Which token do a and b make, and how early was that learned? */
static int big_join(int a, int b, uint32_t *rank)
{
	uint64_t want = (uint64_t)a << 32 | (uint32_t)b;
	int lo = 0, hi = (int)big->pairs;
	while (lo < hi) {
		int mid = (lo + hi) / 2;
		const uint32_t *p = big_pair + 4L * mid;
		uint64_t have = (uint64_t)p[0] << 32 | p[1];
		if (have == want) { *rank = p[2]; return (int)p[3]; }
		if (have < want) lo = mid + 1; else hi = mid;
	}
	return -1;
}

/* Add the tokens of a text; returns how many there are then. */
static int big_encode(const char *s, int *token, int n, int most)
{
	while (*s) {
		int len = big_word(s), first = n;
		if (n + len > most) die("that is too long");
		for (int i = 0; i < len; i++) token[n++] = big_byte[(unsigned char)s[i]];
		s += len;
		for (;;) {
			uint32_t best = ~0u, rank;
			int at = -1, to = 0;
			for (int i = first; i + 1 < n; i++) {
				int t = big_join(token[i], token[i + 1], &rank);
				if (t >= 0 && rank < best) { best = rank; at = i; to = t; }
			}
			if (at < 0) break;
			token[at] = to;
			n--;
			memmove(token + at + 1, token + at + 2, (size_t)(n - at - 1) * sizeof(*token));
		}
	}
	return n;
}

/* A question as the model learned to expect one.  Returns the number of tokens. */
static int big_ask(const char *rules, const char *ask, int *token, int most)
{
	int n = 0;
	token[n++] = TOK_START;
	n = big_encode("system\n", token, n, most - 9);
	n = big_encode(rules, token, n, most - 8);
	token[n++] = TOK_END;
	n = big_encode("\n", token, n, most - 7);
	token[n++] = TOK_START;
	n = big_encode("user\n", token, n, most - 6);
	if (!ask) return n;
	n = big_encode(ask, token, n, most - 5);
	token[n++] = TOK_END;
	n = big_encode("\n", token, n, most - 4);
	token[n++] = TOK_START;
	return big_encode("assistant\n", token, n, most);
}

/* ---- What was read ahead ------------------------------------------- */

/* The rules before a question are the same each time, so the file has what the model
 * keeps after reading them.  For each: the number of tokens, the tokens, and at the
 * next 256 bytes for each head the keys, values and their scales, for a multiple of
 * 64 tokens.  A 0 ends the list. */
static size_t big_ahead_bytes(int n)
{
	size_t heads = (size_t)big->layers * big->heads, room = (size_t)((n + 63) & ~63);
	return heads * room * (2 * BIG_HEAD + 2 * sizeof(float));
}

/* Copy between the cache and such a record, either way. */
static void big_ahead_copy(char *p, int n, int save)
{
	size_t room = (size_t)((n + 63) & ~63);
	for (long h = 0; h < (long)big->layers * (long)big->heads; h++) {
		struct { void *at; size_t bytes; } a[4] = {
			{ big_keys   + h * big_room * BIG_HEAD, room * BIG_HEAD },
			{ big_values + h * big_room * BIG_HEAD, room * BIG_HEAD },
			{ big_kscale + h * big_room, room * sizeof(float) },
			{ big_vscale + h * big_room, room * sizeof(float) } };
		for (int i = 0; i < 4; p += a[i++].bytes)
			memcpy(save ? p : a[i].at, save ? a[i].at : p, a[i].bytes);
	}
}

/* How many of these n tokens need not be read, because the file has them?  At
 * least one is left, for big_next(). */
static int big_ahead(const int *token, int n)
{
	if (!big->ahead) return 0;
	const char *p = (const char *)big + (size_t)big->ahead * 4096;
	for (int k, number = 0; (k = *(const int *)p) != 0; number++) {
		const int *t = (const int *)p + 1;
		p += (4 * ((size_t)k + 1) + 255) & ~(size_t)255;
		if (k < n && k <= big_room && !memcmp(t, token, (size_t)k * sizeof(*t))) {
			struct model_req r = { .op = MODEL_AHEAD, .n = number };
			struct model_ans a;
			if (big_remote) big_remote(&r, &a);
			else big_ahead_copy((char *)p, k, 0);
			return k;
		}
		p += big_ahead_bytes(k);
	}
	return 0;
}

/* ---- Opening it ---------------------------------------------------- */

static const void *big_at;

static const void *big_take_bytes(size_t bytes)
{
	const void *p = big_at;
	big_at = (const char *)p + ((bytes + 255) & ~(size_t)255);
	return p;
}

static struct big_matrix big_take_matrix(int rows, int cols)
{
	/* 128 columns are 64 bytes of weights and 4 of scales */
	size_t bytes = 4 * (size_t)rows + (size_t)rows * (size_t)cols / 128 * 68;
	const char *p = big_take_bytes(bytes);
	return (struct big_matrix){ (const float *)p, (const uint8_t *)p + 4 * rows, rows, cols };
}

/* file is the mapped model.  Working memory for that many tokens. */
static void big_open(const void *file, int tokens)
{
	big = file;
	int d = (int)big->dim, f = (int)big->ffn, v = (int)big->vocab;
	if (memcmp(big->magic, "KAPMODEL", 8) || !d || d > BIG_DIM_MAX || f > BIG_FFN_MAX
	 || d != (int)big->heads * BIG_HEAD)
		die("I cannot use this model");
	big_at      = (const char *)file + 4096;
	big_text_at = big_take_bytes(4 * ((size_t)v + 1));
	big_text    = big_take_bytes(big->text);
	big_pair    = big_take_bytes(16 * (size_t)big->pairs);
	big_norm    = big_take_bytes(4 * (size_t)d);
	big_embed   = big_take_matrix(v, d);
	big_layer   = need(big->layers * sizeof(*big_layer));
	for (int i = 0; i < (int)big->layers; i++) {
		struct big_layer *l = &big_layer[i];
		l->norm1 = big_take_bytes(4 * (size_t)d);
		l->norm2 = big_take_bytes(4 * (size_t)d);
		l->q    = big_take_matrix(d, d);
		l->k    = big_take_matrix(d, d);
		l->v    = big_take_matrix(d, d);
		l->o    = big_take_matrix(d, d);
		l->gate = big_take_matrix(f, d);
		l->up   = big_take_matrix(f, d);
		l->down = big_take_matrix(d, f);
	}
	for (int i = 0; i < v; i++)
		if (big_text_at[i + 1] - big_text_at[i] == 1)
			big_byte[(unsigned char)big_text[big_text_at[i]]] = i;
	for (int i = 0; i < BIG_HEAD / 2; i++)
		big_speed[i] = exp1(-(float)i / (BIG_HEAD / 2) * big->log_theta);

	big_room   = (tokens + 63) & ~63;
	if (big_remote) return;		/* the machine has all that follows */
	size_t cache = (size_t)big->layers * big->heads * (size_t)big_room;
	big_tok    = need(BIG_BATCH * sizeof(*big_tok));
	big_logits = need((size_t)v * sizeof(float));
	big_in     = need(BIG_FFN_MAX / 64 * 76 * BIG_BATCH);
	big_keys   = need_big(cache * BIG_HEAD);
	big_values = need_big(cache * BIG_HEAD);
	big_kscale = need_big(cache * sizeof(float));
	big_vscale = need_big(cache * sizeof(float));
}

#endif /* CMD_BIGMODEL_H */
