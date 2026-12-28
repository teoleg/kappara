/*
 * cmd/bigmodel.h -- run the language model of /dev/weights (ADR-0014)
 *
 * Gemma 4 E2B with 4-bit weights.  tools/convert-model.py writes the file, tools/ask-model.c
 * runs this code on the machine that builds kappara, and tellme uses it to word its answers.
 *
 * A text becomes tokens, a token becomes 1536 numbers, 35 layers change them, and the last
 * layer's numbers say which token comes next:
 *
 *   A layer first looks back (attention): the token asks a question, a query, and every earlier
 *   token has left a key and a value.  It takes the values of the tokens whose keys fit its
 *   query.  Then it thinks: two big multiplications, with a soft switch between them.  And it
 *   is told what the token itself is, since after many layers the numbers have moved far from it.
 *
 *   Only the first 15 layers leave keys and values.  The other 20 read those of layers 13 and
 *   14.  So a token that is only read, not answered, needs the first 15 layers and no more:
 *   big_read() runs those, and big_after() runs the rest for the token whose successor is wanted.
 *
 * Speed decides the design.  Nearly all the time goes into multiplying weights by inputs, and
 * the weights come from memory as fast as it gives them.  So they are 4 bits each and stand in
 * the order in which one loop reads them:
 *
 *   A matrix is cut into panels of 16 rows.  For each 16 columns a panel has 128 bytes: 16 rows
 *   of 4 bytes, with columns 0-3 in the low halves and 4-7 in the high halves, and the same for
 *   columns 8-15.  A stored 8 is 0.  A row of 8 bits is two rows: 16 times its upper half - 8,
 *   plus its lower half.
 *
 *   The inputs are rounded to 1 byte each.  Some are a hundred times larger than others, and
 *   one step for all would lose the small ones.  So the columns are sorted into classes by the
 *   usual size of their inputs, the largest first.  An input of class k is divided by 2^k before
 *   it is rounded, and the sums are doubled between the classes to make up for it.
 *
 * Keys and values are kept in 1 byte per number, 9 KB per token, in the same kind of order.
 */
#ifndef CMD_BIGMODEL_H
#define CMD_BIGMODEL_H

#include "maths.h"
#include "../include/kappara/io/model_req.h"

#define BIG_BATCH	4		/* tokens read at the same time */
#define BIG_DIM_MAX	1536
#define BIG_FFN_MAX	12288
#define BIG_HEAD_MAX	512		/* numbers per attention head */
#define BIG_LAYERS_MAX	48
#define BIG_PER_MAX	256		/* numbers a layer is told about a token */
#define BIG_RUNS	12		/* classes of columns */
#define BIG_WORKERS	3
#define BIG_EPS		1e-6f

#define TOK_BOS		2		/* <bos> */
#define TOK_TURN	105		/* <|turn> */
#define TOK_END		106		/* <turn|> */

struct big_file {			/* the first page of the file */
	char     magic[8];		/* "KAPMODEL" */
	uint64_t size;
	uint32_t shape_sum, zero, sum, zero2;
	uint32_t version;		/* 2 */
	uint32_t dim, layers, own;	/* own: layers that keep keys and values */
	uint32_t heads, head_near, head_far;	/* numbers per head, in the two kinds of layer */
	uint32_t ffn_low, ffn_high;	/* width of the thinking, in layers with keys and without */
	uint32_t per, window, vocab;
	uint32_t turn_far;		/* pairs that turn in a far layer */
	uint32_t pairs, text, chars, first_byte;	/* for the tokens, see big_open() */
	uint32_t record;		/* bytes of what the file has for one token */
	uint64_t far;			/* bit l: layer l looks back as far as the text goes */
	uint64_t records;		/* where they start */
	uint32_t told_bits, emb_bits;
	float    cap;			/* scores stay below this */
	uint32_t zero3;
};

struct big_mul {			/* matrices with the same input, as one */
	uint32_t rows4, rows8, inputs, cols, runs;
	uint16_t run[BIG_RUNS][2];	/* 16s of columns in a class, doublings after it */
	const uint16_t *at;		/* where each input is in the order of the columns */
	const float    *by;		/* an input times this is rounded to a byte */
	const float    *scale, *add;	/* for each row: its scale, and a constant */
	const uint8_t  *w;
};

struct big_layer {
	struct big_mul qkv, o, ffn, down, ig, proj;
	const float *q_norm, *k_norm, *attn_norm, *ffw_norm, *post_norm;
	float   scalar;
	int     head, far, ffn_rows;
	int     src;			/* the layer whose keys and values it reads */
	int8_t *keys, *values;		/* of the tokens so far, if it keeps them */
	float  *kscale, *vscale;
};

static const struct big_file *big;
static struct big_layer      *big_layer;
static struct big_mul         big_scores;
static const float           *big_theta[2];	/* how fast each pair turns: near, far */
static const float           *big_told_book, *big_told_by, *big_emb_book, *big_sizes;
static const uint8_t         *big_records;

/* What the file has for one token.  A program that keeps the records elsewhere sets this. */
static const uint8_t *big_record_in_file(int token)
{
	return big_records + (size_t)token * big->record;
}
static const uint8_t *(*big_record)(int token) = big_record_in_file;

/* Working memory for one of the tokens that are read at the same time. */
struct big_token {
	float x[BIG_DIM_MAX];
	float in[BIG_FFN_MAX];		/* the input of a multiplication */
	float out[2 * BIG_FFN_MAX];	/* and what it gives */
	float told[BIG_LAYERS_MAX][BIG_PER_MAX];
	float sin[2][BIG_HEAD_MAX / 2], cos[2][BIG_HEAD_MAX / 2];	/* near, far */
	int   pos;
};
static struct big_token *big_tok;	/* BIG_BATCH of them, and one for big_after() */
static int     big_n, big_pos;		/* how many were read last, and where the first is */
static float  *big_logits;
static int     big_room;		/* tokens that fit in the cache */

/* The tokens that are computed now, and the input of their multiplication: bytes in the order
 * of the columns, what a 1 in them stands for, and 8 * their sum, since a stored 8 is 0. */
static struct big_token *big_t[BIG_BATCH];
static int      big_nt;
static int8_t  *big_in[BIG_BATCH];
static float    big_unit[BIG_BATCH];
static uint32_t big_less[BIG_BATCH];
static float   *big_scaled;

/* Set when the machine under kappara computes the model (ADR-0007).  Then big_read(),
 * big_next() and big_rate() only ask it; it runs the same code. */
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

typedef uint32_t u4 __attribute__((vector_size(16), aligned(4), may_alias));
typedef uint64_t big_u64 __attribute__((may_alias));

/* Three loops take nearly all the time, and each kind of CPU has its own way to write them.
 * They add whole numbers, so every way gives the same sums:
 *
 *   big_rows   sum[t][r]: 256 rows of weights times the inputs of each token
 *   big_match  sum[p]: a query times the keys of 64 positions
 *   big_mix    hi[c], lo[c]: the values of some positions, each times the two digits of its weight
 */

#ifdef HAS_SVE_CODE

#define SVE __attribute__((target("arch=armv8.6-a+sve2+i8mm")))

static long big_ms(void)
{
	uint64_t t, f;
	__asm__ volatile ("mrs %0, cntvct_el0; mrs %1, cntfrq_el0" : "=r"(t), "=r"(f));
	return (long)(t / (f / 1000));
}

/* QEMU takes about as long for a vector of 2048 bits as for one of 128, so here a vector is
 * 256 bytes of weights: 32 columns of a panel.  Its lanes are the 16 rows four times over, for
 * columns 0-7, 8-15, 16-23 and 24-31, and each 16 bytes of weights take their inputs from the
 * 16 bytes at the same place.  big_wide has them there: every 8 inputs four times, each time
 * with 8 bytes that are not used. */
static int8_t *big_wide[BIG_BATCH];

SVE static void big_widen(int cols)
{
	for (int t = 0; t < big_nt; t++) {
		const big_u64 *in = (const big_u64 *)big_in[t];
		big_u64 *to = (big_u64 *)big_wide[t];
		for (int c = 0; c < cols / 8; c++, to += 8)
			to[0] = to[2] = to[4] = to[6] = in[c];
	}
}

SVE static void big_rows(int32_t (*sum)[256], const uint8_t *w, const struct big_mul *m)
{
	const svbool_t all = svptrue_b8(), half = svwhilelt_b8(0, 128), rows = svwhilelt_b32(0, 16);
	const int n = big_nt;
	int32_t lanes[64];

	for (int p = 0; p < 256; p += 16) {
		svint32_t s0 = svdup_s32(0), s1 = s0, s2 = s0, s3 = s0;
		long at = 0;
		for (int r = 0; r < (int)m->runs; r++) {
			int g = m->run[r][0];
			for (; g > 0; g -= 2, w += g >= 0 ? 256 : 128, at += g >= 0 ? 256 : 128) {
				svbool_t some = g >= 2 ? all : half;
				svuint8_t b = svld1_u8(some, w);
				svuint8_t lo = svand_n_u8_x(all, b, 15), hi = svlsr_n_u8_x(all, b, 4);
#define TOKEN(s, t)	{ svint8_t x = svld1_s8(some, big_wide[t] + at);		\
			  s = svusdot_lane_s32(s, lo, x, 0); s = svusdot_lane_s32(s, hi, x, 1); }
				TOKEN(s0, 0)
				if (n > 1) { TOKEN(s1, 1) }
				if (n > 2) { TOKEN(s2, 2) }
				if (n > 3) { TOKEN(s3, 3) }
#undef TOKEN
			}
			if (m->run[r][1]) {
				svuint32_t by = svdup_u32(m->run[r][1]);
				s0 = svlsl_s32_x(svptrue_b32(), s0, by);
				s1 = svlsl_s32_x(svptrue_b32(), s1, by);
				s2 = svlsl_s32_x(svptrue_b32(), s2, by);
				s3 = svlsl_s32_x(svptrue_b32(), s3, by);
			}
		}
#define FOLD(s, t)	svst1_s32(svptrue_b32(), lanes, s);				\
			svst1_s32(rows, sum[t] + p, svadd_s32_x(rows,			\
				svadd_s32_x(rows, svld1_s32(rows, lanes), svld1_s32(rows, lanes + 16)), \
				svadd_s32_x(rows, svld1_s32(rows, lanes + 32), svld1_s32(rows, lanes + 48))));
		FOLD(s0, 0)
		if (n > 1) { FOLD(s1, 1) }
		if (n > 2) { FOLD(s2, 2) }
		if (n > 3) { FOLD(s3, 3) }
#undef FOLD
	}
}

SVE static void big_match(int32_t *sum, const int8_t *keys, const int8_t *query, int hd)
{
	svbool_t all = svptrue_b8();
	svint32_t s = svdup_s32(0);
	for (int c = 0; c < hd; c += 16, keys += 1024) {
		svint8_t q = svld1rq(all, query + c);
		s = svdot_lane(s, svld1_s8(all, keys),       q, 0);
		s = svdot_lane(s, svld1_s8(all, keys + 256), q, 1);
		s = svdot_lane(s, svld1_s8(all, keys + 512), q, 2);
		s = svdot_lane(s, svld1_s8(all, keys + 768), q, 3);
	}
	svst1(svptrue_b32(), sum, s);
}

SVE static void big_mix(int32_t *hi, int32_t *lo, const int8_t *values, const int8_t *by_hi,
			const int8_t *by_lo, int n, int hd)
{
	svbool_t all = svptrue_b8();
	for (int c = 0; c < hd; c += 64) {
		const int8_t *v = values + 4 * c;
		svint32_t h = svdup_s32(0), l = h;
		for (int p = 0; p < n; p += 4, v += 4 * hd) {
			svint8_t x = svld1_s8(all, v);
			h = svdot(h, x, svreinterpret_s8(svdup_s32(*(const int32_t *)(by_hi + p))));
			l = svdot(l, x, svreinterpret_s8(svdup_s32(*(const int32_t *)(by_lo + p))));
		}
		svst1(svptrue_b32(), hi + c, h);
		svst1(svptrue_b32(), lo + c, l);
	}
}

/* 0 when this CPU cannot run it: it needs SVE2 with 2048 bits, as QEMU has. */
static int has_sve2;		/* and USDOT: set by the program from AT_HWCAP2 */

/* In a function of its own, because the compiler may do this before the test. */
SVE static __attribute__((noinline)) int big_wide_enough(void) { return svcntb() == 256; }

static int big_can_run(void) { return has_sve2 && big_wide_enough(); }

/* Which of these ways this program was built with, for whoever shows it. */
static __attribute__((unused)) const char *big_loops(void) { return "SVE2 with vectors of 2048 bits"; }

#else	/* the same on another CPU */

#include <time.h>
static long big_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void big_widen(int cols) { (void)cols; }

#if defined(BIG_NEON) && !defined(BIG_PLAIN)	/* a real ARM chip: vectors of 128 bits, and SDOT */

#include <arm_neon.h>

#define NEON static inline __attribute__((always_inline))

/* One panel for n tokens: 4 vectors of sums each. */
NEON const uint8_t *big_panel(int32_t (*sum)[256], int p, const uint8_t *w,
			      const struct big_mul *m, const int n)
{
	const uint8x16_t half = vdupq_n_u8(15);
	int32x4_t s[BIG_BATCH][4];
	int col = 0;

	for (int t = 0; t < n; t++) for (int i = 0; i < 4; i++) s[t][i] = vdupq_n_s32(0);
	for (int r = 0; r < (int)m->runs; r++) {
		for (int g = 0; g < m->run[r][0]; g++, w += 128, col += 16) {
			uint8x16_t a[4], b[4];
			int8x16_t  y[BIG_BATCH];
			for (int t = 0; t < n; t++) y[t] = vld1q_s8(big_in[t] + col);
			for (int i = 0; i < 4; i++) { a[i] = vld1q_u8(w + 16 * i); b[i] = vld1q_u8(w + 64 + 16 * i); }
			for (int i = 0; i < 4; i++) {
				int8x16_t l0 = vreinterpretq_s8_u8(vandq_u8(a[i], half));
				int8x16_t h0 = vreinterpretq_s8_u8(vshrq_n_u8(a[i], 4));
				int8x16_t l1 = vreinterpretq_s8_u8(vandq_u8(b[i], half));
				int8x16_t h1 = vreinterpretq_s8_u8(vshrq_n_u8(b[i], 4));
				for (int t = 0; t < n; t++) {
					s[t][i] = vdotq_laneq_s32(s[t][i], l0, y[t], 0);
					s[t][i] = vdotq_laneq_s32(s[t][i], h0, y[t], 1);
					s[t][i] = vdotq_laneq_s32(s[t][i], l1, y[t], 2);
					s[t][i] = vdotq_laneq_s32(s[t][i], h1, y[t], 3);
				}
			}
		}
		if (m->run[r][1]) {
			int32x4_t by = vdupq_n_s32(m->run[r][1]);
			for (int t = 0; t < n; t++)
				for (int i = 0; i < 4; i++) s[t][i] = vshlq_s32(s[t][i], by);
		}
	}
	for (int t = 0; t < n; t++)
		for (int i = 0; i < 4; i++) vst1q_s32(sum[t] + p + 4 * i, s[t][i]);
	return w;
}

static void big_rows(int32_t (*sum)[256], const uint8_t *w, const struct big_mul *m)
{
	if (big_nt == 1)      for (int p = 0; p < 256; p += 16) w = big_panel(sum, p, w, m, 1);
	else if (big_nt == 4) for (int p = 0; p < 256; p += 16) w = big_panel(sum, p, w, m, 4);
	else                  for (int p = 0; p < 256; p += 16) w = big_panel(sum, p, w, m, big_nt);
}

static void big_match(int32_t *sum, const int8_t *keys, const int8_t *query, int hd)
{
	for (int t = 0; t < 64; t += 16) {
		int32x4_t s[4] = { vdupq_n_s32(0), vdupq_n_s32(0), vdupq_n_s32(0), vdupq_n_s32(0) };
		for (int c = 0; c < hd; c += 16) {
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

static void big_mix(int32_t *hi, int32_t *lo, const int8_t *values, const int8_t *by_hi,
		    const int8_t *by_lo, int n, int hd)
{
	for (int c = 0; c < hd; c += 32) {
		const int8_t *v = values + 4 * c;
		int32x4_t h[8], l[8];
		for (int i = 0; i < 8; i++) h[i] = l[i] = vdupq_n_s32(0);
		for (int p = 0; p < n; p += 4, v += 4 * hd) {
			int8x16_t x = vreinterpretq_s8_s32(vld1q_dup_s32((const int32_t *)(by_hi + p)));
			int8x16_t y = vreinterpretq_s8_s32(vld1q_dup_s32((const int32_t *)(by_lo + p)));
			for (int i = 0; i < 8; i++) {
				int8x16_t b = vld1q_s8(v + 16 * i);
				h[i] = vdotq_s32(h[i], b, x);
				l[i] = vdotq_s32(l[i], b, y);
			}
		}
		for (int i = 0; i < 8; i++) {
			vst1q_s32(hi + c + 4 * i, h[i]);
			vst1q_s32(lo + c + 4 * i, l[i]);
		}
	}
}

#elif defined(__AVX512VNNI__) && !defined(BIG_PLAIN)	/* a PC: vectors of 512 bits */

static void big_rows(int32_t (*sum)[256], const uint8_t *w, const struct big_mul *m)
{
	const __m512i half = _mm512_set1_epi8(15);
	const int n = big_nt;

	for (int p = 0; p < 256; p += 16) {
		__m512i s[BIG_BATCH];
		int col = 0;
		for (int t = 0; t < n; t++) s[t] = _mm512_setzero_si512();
		for (int r = 0; r < (int)m->runs; r++) {
			for (int g = 0; g < m->run[r][0]; g++, w += 128, col += 16) {
				__m512i a = _mm512_loadu_si512(w), b = _mm512_loadu_si512(w + 64);
				__m512i a_hi = _mm512_and_si512(_mm512_srli_epi16(a, 4), half);
				__m512i b_hi = _mm512_and_si512(_mm512_srli_epi16(b, 4), half);
				a = _mm512_and_si512(a, half);
				b = _mm512_and_si512(b, half);
				for (int t = 0; t < n; t++) {
					int32_t x[4];
					memcpy(x, big_in[t] + col, 16);
					s[t] = _mm512_dpbusd_epi32(s[t], a,    _mm512_set1_epi32(x[0]));
					s[t] = _mm512_dpbusd_epi32(s[t], a_hi, _mm512_set1_epi32(x[1]));
					s[t] = _mm512_dpbusd_epi32(s[t], b,    _mm512_set1_epi32(x[2]));
					s[t] = _mm512_dpbusd_epi32(s[t], b_hi, _mm512_set1_epi32(x[3]));
				}
			}
			if (m->run[r][1])
				for (int t = 0; t < n; t++) s[t] = _mm512_sll_epi32(s[t], _mm_cvtsi32_si128(m->run[r][1]));
		}
		for (int t = 0; t < n; t++) _mm512_storeu_si512(sum[t] + p, s[t]);
	}
}

/* The product takes one factor without a sign: the keys + 128, and the rest is taken off. */
static void big_match(int32_t *sum, const int8_t *keys, const int8_t *query, int hd)
{
	const __m512i flip = _mm512_set1_epi8((char)0x80);
	__m512i s[4] = { _mm512_setzero_si512(), _mm512_setzero_si512(),
	                 _mm512_setzero_si512(), _mm512_setzero_si512() };
	int all = 0;
	for (int c = 0; c < hd; c += 4, keys += 256) {
		int32_t x;
		memcpy(&x, query + c, 4);
		__m512i q = _mm512_set1_epi32(x);
		for (int i = 0; i < 4; i++)
			s[i] = _mm512_dpbusd_epi32(s[i], _mm512_xor_si512(_mm512_loadu_si512(keys + 64 * i), flip), q);
		all += query[c] + query[c + 1] + query[c + 2] + query[c + 3];
	}
	for (int i = 0; i < 4; i++)
		_mm512_storeu_si512(sum + 16 * i, _mm512_sub_epi32(s[i], _mm512_set1_epi32(128 * all)));
}

static void big_mix(int32_t *hi, int32_t *lo, const int8_t *values, const int8_t *by_hi,
		    const int8_t *by_lo, int n, int hd)
{
	for (int c = 0; c < hd; c += 64) {
		const int8_t *v = values + 4 * c;
		__m512i h[4], l[4];
		for (int i = 0; i < 4; i++) h[i] = l[i] = _mm512_setzero_si512();
		for (int p = 0; p < n; p += 4, v += 4 * hd) {
			int32_t a, b;
			memcpy(&a, by_hi + p, 4);
			memcpy(&b, by_lo + p, 4);
			__m512i x = _mm512_set1_epi32(a), y = _mm512_set1_epi32(b);
			for (int i = 0; i < 4; i++) {
				__m512i k = _mm512_loadu_si512(v + 64 * i);
				h[i] = _mm512_dpbusd_epi32(h[i], x, k);
				l[i] = _mm512_dpbusd_epi32(l[i], y, k);
			}
		}
		for (int i = 0; i < 4; i++) {
			_mm512_storeu_si512(hi + c + 16 * i, h[i]);
			_mm512_storeu_si512(lo + c + 16 * i, l[i]);
		}
	}
}

#else	/* any CPU */

static void big_rows(int32_t (*sum)[256], const uint8_t *w, const struct big_mul *m)
{
	for (int p = 0; p < 256; p += 16) {
		uint32_t s[BIG_BATCH][16];
		int col = 0;
		memset(s, 0, sizeof(s));
		for (int r = 0; r < (int)m->runs; r++) {
			for (int g = 0; g < m->run[r][0]; g++, w += 128, col += 16)
				for (int t = 0; t < big_nt; t++) {
					const int8_t *x = big_in[t] + col;
					for (int i = 0; i < 16; i++) {
						const uint8_t *b = w + 4 * i;
						int one = 0;
						for (int j = 0; j < 4; j++)
							one += (b[j] & 15) * x[j] + (b[j] >> 4) * x[4 + j]
							     + (b[64 + j] & 15) * x[8 + j] + (b[64 + j] >> 4) * x[12 + j];
						s[t][i] += (uint32_t)one;
					}
				}
			for (int t = 0; t < big_nt; t++)
				for (int i = 0; i < 16; i++) s[t][i] <<= m->run[r][1];
		}
		for (int t = 0; t < big_nt; t++) memcpy(sum[t] + p, s[t], sizeof(s[t]));
	}
}

static void big_match(int32_t *sum, const int8_t *keys, const int8_t *query, int hd)
{
	memset(sum, 0, 64 * sizeof(*sum));
	for (int c = 0; c < hd; c += 4)
		for (int p = 0; p < 64; p++, keys += 4)
			for (int j = 0; j < 4; j++) sum[p] += keys[j] * query[c + j];
}

static void big_mix(int32_t *hi, int32_t *lo, const int8_t *values, const int8_t *by_hi,
		    const int8_t *by_lo, int n, int hd)
{
	memset(hi, 0, (size_t)hd * sizeof(*hi));
	memset(lo, 0, (size_t)hd * sizeof(*lo));
	for (int p = 0; p < n; p += 4)
		for (int c = 0; c < hd; c++, values += 4)
			for (int j = 0; j < 4; j++) {
				hi[c] += values[j] * by_hi[p + j];
				lo[c] += values[j] * by_lo[p + j];
			}
}

#endif

static int big_can_run(void) { return 1; }

/* Which of these ways this program was built with, for whoever shows it. */
static __attribute__((unused)) const char *big_loops(void)
{
#if defined(BIG_NEON) && !defined(BIG_PLAIN)
	return "NEON and dot product";
#elif defined(__AVX512VNNI__) && !defined(BIG_PLAIN)
	return "AVX-512 and VNNI";
#else
	return "plain C, without vectors";
#endif
}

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

/* What to multiply n numbers by, so that their mean square is 1. */
static float big_even(const float *a, int n)
{
	v4 ss = v4_all(0);
	for (int i = 0; i < n; i += 4) ss += V(a + i) * V(a + i);
	return 1.0f / __builtin_sqrtf(v4_sum(ss) / (float)n + BIG_EPS);
}

/* The soft switch: nearly 0 for a negative number, nearly the number for a positive one. */
static inline v4 big_gelu(v4 a)
{
	v4 u = a + a * a * a * 0.044715f;
	return a / (v4_exp(u * -1.5957691216f) + 1.0f);
}

/* ---- The parts of a layer ------------------------------------------ */

/* Prepare the input of a multiplication from the array at this offset in each token.  normed:
 * the input is that array made even, which only changes what a byte stands for. */
static void big_input(size_t from, const struct big_mul *m, int normed)
{
	int n = (int)m->inputs;
	float *v = big_scaled;

	for (int t = 0; t < big_nt; t++) {
		const float *x = (const float *)((const char *)big_t[t] + from);
		int8_t *b = big_in[t];
		const int8_t *q = b;
		uint32_t sum = 0;

		for (int i = 0; i < n; i += 4) V(v + i) = V(x + i) * V(m->by + i);
		float top = big_largest(v, n), by = 127.0f / top;
		memset(b, 0, m->cols);
		for (int i = 0; i < n; i += 4) {
			i4 w = big_whole(V(v + i) * by);
			for (int j = 0; j < 4; j++) b[m->at[i + j]] = (int8_t)w[j];
		}
		for (int r = 0; r < (int)m->runs; r++) {
			int one = 0;
			for (int i = 0; i < 16 * m->run[r][0]; i++) one += *q++;
			sum = (sum + (uint32_t)one) << m->run[r][1];
		}
		big_less[t] = 8 * sum;
		big_unit[t] = top / 127.0f;
		if (normed) big_unit[t] *= big_even(x, n);
	}
	big_widen((int)m->cols);
}

static const struct big_mul *big_mul_now;
static size_t big_mul_to;		/* the result goes to this offset in each token, */
static float *big_mul_out;		/* or here */

/* 256 rows of 4 bits, or 128 of 8 bits. */
static void big_part_multiply(int part)
{
	int32_t sum[BIG_BATCH][256] __attribute__((aligned(64)));
	const struct big_mul *m = big_mul_now;
	int four = (int)m->rows4 / 256;

	big_rows(sum, m->w + (size_t)part * m->cols * 128, m);
	for (int t = 0; t < big_nt; t++) {
		float *out = big_mul_out ? big_mul_out : (float *)((char *)big_t[t] + big_mul_to);
		v4 unit = v4_all(big_unit[t]);
		u4 less = { big_less[t], big_less[t], big_less[t], big_less[t] };
		if (part < four) {
			const float *scale = m->scale + 256 * part, *add = m->add + 256 * part;
			out += 256 * part;
			for (int i = 0; i < 256; i += 4)
				V(out + i) = __builtin_convertvector((i4)(*(u4 *)(sum[t] + i) - less), v4)
				           * (V(scale + i) * unit) + V(add + i);
		} else {
			int r = (int)m->rows4 + 128 * (part - four);
			const float *scale = m->scale + r, *add = m->add + r;
			out += r;
			for (int i = 0; i < 128; i += 4) {
				const int32_t *hi = sum[t] + 32 * (i / 16) + i % 16;
				V(out + i) = (__builtin_convertvector((i4)(*(u4 *)hi - less), v4) * 16.0f
				              + __builtin_convertvector(*(i4 *)(hi + 16), v4))
				           * (V(scale + i) * unit) + V(add + i);
			}
		}
	}
}

static void big_multiply(const struct big_mul *m, size_t to, float *out)
{
	big_mul_now = m;
	big_mul_to  = to;
	big_mul_out = out;
	big_run(big_part_multiply, (int)(m->rows4 + 2 * m->rows8) / 256);
}

/* x += a made even, times the learned weights. */
static void big_add_even(float *x, const float *a, const float *w, int n)
{
	float s = big_even(a, n);
	for (int i = 0; i < n; i += 4) V(x + i) += V(a + i) * V(w + i) * s;
}

/* Position is told by turning pairs of numbers, each at its own speed. */
static void big_turn(float *a, const struct big_token *t, int far, int hd)
{
	const int half = hd / 2;
	for (int i = 0; i < half; i += 4) {
		v4 x = V(a + i), y = V(a + half + i), s = V(t->sin[far] + i), c = V(t->cos[far] + i);
		V(a + i)        = x * c - y * s;
		V(a + half + i) = y * c + x * s;
	}
}

static const struct big_layer *big_now;

/* For each head of each token that looks back: a number for every token it sees. */
static int32_t *big_seen_sum;
static float   *big_seen;
static int8_t  *big_seen_hi, *big_seen_lo;

/* Keep the key and the value of a new token, where later ones find them. */
static void big_keep(const struct big_layer *a, const struct big_token *t)
{
	int hd = a->head, p = t->pos;
	const float *k = t->out + (int)big->heads * hd, *v = k + hd;
	float f[BIG_HEAD_MAX], even, max;
	int8_t b[BIG_HEAD_MAX];

	even = big_even(k, hd);
	for (int i = 0; i < hd; i += 4) V(f + i) = V(k + i) * V(a->k_norm + i);
	big_turn(f, t, a->far, hd);
	max = big_largest(f, hd);
	a->kscale[p] = max / 127.0f * even;
	big_bytes(b, f, hd, 127.0f / max);
	int8_t *to = a->keys + (size_t)(p / 64) * 64 * (size_t)hd + 4 * (p % 64);
	for (int c = 0; c < hd; c += 4) memcpy(to + 64 * c, b + c, 4);

	even = big_even(v, hd);
	max = big_largest(v, hd);
	a->vscale[p] = max / 127.0f * even;
	big_bytes(b, v, hd, 127.0f / max);
	to = a->values + (size_t)(p / 4) * 4 * (size_t)hd + p % 4;
	for (int c = 0; c < hd; c++) to[4 * c] = b[c];
}

/* One head of one token: a mix of the values of the tokens up to it, by how well their keys
 * match its query.  A near layer looks at the last big->window tokens only. */
static void big_part_attend(int part)
{
	const struct big_layer *a = big_now, *kept = &big_layer[a->src];
	struct big_token *t = big_t[part / (int)big->heads];
	int h = part % (int)big->heads, hd = a->head;
	int n = t->pos + 1, first = a->far || n <= (int)big->window ? 0 : n - (int)big->window;
	int from = first & ~63, from4 = first & ~3, to4 = (n + 3) & ~3;
	int32_t *sum = big_seen_sum + (size_t)part * ((size_t)big_room + 64);
	float   *att = big_seen + (size_t)part * ((size_t)big_room + 64);
	int8_t  *by_hi = big_seen_hi + (size_t)part * ((size_t)big_room + 64);
	int8_t  *by_lo = big_seen_lo + (size_t)part * ((size_t)big_room + 64);
	int32_t hi[BIG_HEAD_MAX] __attribute__((aligned(64))), lo[BIG_HEAD_MAX] __attribute__((aligned(64)));
	float   f[BIG_HEAD_MAX], max;
	int8_t  b[BIG_HEAD_MAX] __attribute__((aligned(16)));
	const float *q = t->out + h * hd;

	float even = big_even(q, hd);
	for (int i = 0; i < hd; i += 4) V(f + i) = V(q + i) * V(a->q_norm + i);
	big_turn(f, t, a->far, hd);
	max = big_largest(f, hd);
	big_bytes(b, f, hd, 127.0f / max);
	for (int p = from; p < n; p += 64)
		big_match(sum + (p - from), kept->keys + (size_t)(p / 64) * 64 * (size_t)hd, b, hd);
	for (int p = from; p < n; p += 4)
		V(att + (p - from)) = __builtin_convertvector(*(i4 *)(sum + (p - from)), v4)
		                    * V(kept->kscale + p) * (max / 127.0f * even);
	softmax(att + (first - from), n - first);

	/* Each weight times the scale of its value, as two digits of 7 bits. */
	float *w = att + (from4 - from);
	for (int p = from4; p < first; p++) w[p - from4] = 0;
	for (int p = n; p < to4; p++) w[p - from4] = 0;
	for (int p = from4; p < to4; p += 4) V(w + (p - from4)) *= V(kept->vscale + p);
	max = big_largest(w, to4 - from4);
	for (int p = 0; p < to4 - from4; p += 4) {
		i4 x = big_whole(V(w + p) * (16383.0f / max));
		for (int j = 0; j < 4; j++) {
			by_hi[p + j] = (int8_t)(x[j] >> 7);
			by_lo[p + j] = (int8_t)(x[j] & 127);
		}
	}
	big_mix(hi, lo, kept->values + (size_t)from4 * (size_t)hd, by_hi, by_lo, to4 - from4, hd);
	float *out = t->in + h * hd;
	for (int c = 0; c < hd; c += 4)
		V(out + c) = (__builtin_convertvector(*(i4 *)(hi + c), v4) * 128.0f
		              + __builtin_convertvector(*(i4 *)(lo + c), v4)) * (max / 16383.0f);
}

/* in = switch(gate) * up, a quarter of it */
static void big_part_gate(int part)
{
	int n = big_now->ffn_rows / 4;
	for (int t = 0; t < big_nt; t++) {
		const float *g = big_t[t]->out + part * n, *u = g + big_now->ffn_rows;
		float *to = big_t[t]->in + part * n;
		for (int i = 0; i < n; i += 4) V(to + i) = big_gelu(V(g + i)) * V(u + i);
	}
}

/* ---- The model ----------------------------------------------------- */

#ifndef BIG_TRACE
#define BIG_TRACE(step)		/* tools/trace-model.c looks at the numbers after each step */
#endif

/* One layer, for the tokens in big_t. */
static void big_think(int l)
{
	const struct big_layer *a = &big_layer[l];
	const size_t x = offsetof(struct big_token, x), in = offsetof(struct big_token, in),
	             out = offsetof(struct big_token, out);
	int n = big_nt, d = (int)big->dim, per = (int)big->per;

	big_now = a;
	big_input(x, &a->qkv, 1);			/* look back */
	big_multiply(&a->qkv, out, 0);
	if (l < (int)big->own)
		for (int t = 0; t < n; t++) big_keep(a, big_t[t]);
	big_run(big_part_attend, n * (int)big->heads);
	big_input(in, &a->o, 0);
	big_multiply(&a->o, out, 0);
	for (int t = 0; t < n; t++) big_add_even(big_t[t]->x, big_t[t]->out, a->attn_norm, d);
	BIG_TRACE(4 * l + 1);

	big_input(x, &a->ffn, 1);			/* think */
	big_multiply(&a->ffn, out, 0);
	big_run(big_part_gate, 4);
	big_input(in, &a->down, 0);
	big_multiply(&a->down, out, 0);
	for (int t = 0; t < n; t++) big_add_even(big_t[t]->x, big_t[t]->out, a->ffw_norm, d);
	BIG_TRACE(4 * l + 2);

	big_input(x, &a->ig, 0);			/* what the token itself is */
	big_multiply(&a->ig, out, 0);
	for (int t = 0; t < n; t++) {
		struct big_token *k = big_t[t];
		for (int i = 0; i < per; i += 4)
			V(k->in + i) = big_gelu(V(k->out + i)) * V(k->told[l] + i);
	}
	big_input(in, &a->proj, 0);
	big_multiply(&a->proj, out, 0);
	for (int t = 0; t < n; t++) {
		struct big_token *k = big_t[t];
		big_add_even(k->x, k->out, a->post_norm, d);
		for (int i = 0; i < d; i += 4) V(k->x + i) *= a->scalar;
	}
	BIG_TRACE(4 * l + 3);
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

/* What a token starts with, and what each layer is told about it.  The file has both as
 * numbers of a few bits: each stands for one of a short list, a book, times the size
 * of the whole row, which is a byte. */
static void big_begin(struct big_token *k, int token, int pos)
{
	const uint8_t *r = big_record(token);
	int per = (int)big->per, bits = (int)big->told_bits, d = (int)big->dim;

	for (int l = 0; l < (int)big->layers; l++) {
		const float *book = big_told_book + ((size_t)l << bits), *by = big_told_by + l * per;
		float size = big_sizes[*r++], *to = k->told[l];
		uint32_t have = 0, held = 0;
		for (int i = 0; i < per; i++) {
			while (held < (uint32_t)bits) { have |= (uint32_t)*r++ << held; held += 8; }
			to[i] = book[have & ((1u << bits) - 1)] * size * by[i];
			have >>= bits;
			held -= (uint32_t)bits;
		}
	}
	bits = (int)big->emb_bits;
	float size = big_sizes[*r++];
	uint32_t have = 0, held = 0;
	for (int i = 0; i < d; i++) {
		while (held < (uint32_t)bits) { have |= (uint32_t)*r++ << held; held += 8; }
		k->x[i] = big_emb_book[have & ((1u << bits) - 1)] * size;
		have >>= bits;
		held -= (uint32_t)bits;
	}
	k->pos = pos;
	for (int far = 0; far < 2; far++) {
		int half = (int)(far ? big->head_far : big->head_near) / 2;
		for (int i = 0; i < half; i++)
			big_sincos((double)((float)pos * big_theta[far][i]), &k->sin[far][i], &k->cos[far][i]);
	}
}

/* Run n tokens, up to BIG_BATCH, that come after the first pos: the layers that keep keys and
 * values. */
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
	if (pos + n > big_room) die("that is too long");
	big_wake();
	big_n   = n;
	big_pos = pos;
	big_nt  = n;
	for (int t = 0; t < n; t++) {
		big_t[t] = &big_tok[t];
		big_begin(big_t[t], token[t], pos + t);
	}
	for (int l = 0; l < (int)big->own; l++) big_think(l);
}

/* What comes after token t of those that big_read() has just read?  Runs the other layers
 * for it, fills big_logits and returns the most likely token. */
static int big_after(int t)
{
	struct big_token *k = &big_tok[BIG_BATCH], *from = &big_tok[t];
	int best = 0;

	big_wake();
	memcpy(k->x, from->x, sizeof(k->x));
	memcpy(k->told, from->told, sizeof(k->told));
	memcpy(k->sin, from->sin, sizeof(k->sin));
	memcpy(k->cos, from->cos, sizeof(k->cos));
	k->pos   = from->pos;
	big_t[0] = k;
	big_nt   = 1;
	for (int l = (int)big->own; l < (int)big->layers; l++) big_think(l);
	big_input(offsetof(struct big_token, x), &big_scores, 1);
	big_multiply(&big_scores, 0, big_logits);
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

/* The same as big_after(), and how likely that token and `wanted` are, as logarithms.  The
 * model was trained with scores that stay below big->cap, so they are bent first. */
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
	float cap = big->cap;
	for (int i = 0; i < (int)big->vocab; i += 4) {
		v4 e = v4_exp(V(big_logits + i) * (2.0f / cap));
		V(big_logits + i) = (1.0f - 2.0f / (e + 1.0f)) * cap;
	}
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

/* The `most` most likely tokens after token t of those that big_read() has just read, the
 * most likely first, and the model's own score for each: not bent, and no logarithm.  Tokens
 * with the same score come in the order of their numbers.  A question and a text of kappara
 * are compared by these lists (ADR-0028), so a list has to be the same wherever it is made:
 * on the PC that builds the index, in the machine of the iPhone app, and in kappara. */
static void big_top(int t, int32_t *token, float *score, int most)
{
	if (big_remote) {
		for (int i = 0; i < most; i++) {
			struct model_req r = { .op = MODEL_TOP, .at = big_pos + t, .n = i };
			struct model_ans a;
			big_remote(&r, &a);
			token[i] = a.best;
			score[i] = a.score;
		}
		return;
	}
	int n = 0;
	big_after(t);
	for (int i = 0; i < (int)big->vocab; i++) {
		float s = big_logits[i];
		if (n == most && !(s > score[n - 1])) continue;
		int at = n < most ? n++ : n - 1;
		for (; at > 0 && score[at - 1] < s; at--) {
			token[at] = token[at - 1];
			score[at] = score[at - 1];
		}
		token[at] = i;
		score[at] = s;
	}
}

/* Does the model end its answer with this token? */
static int big_ends(int token) { return token == TOK_END || token == 1; }

/* ---- Text to tokens ------------------------------------------------ */

/* The tables of the file: where the text of each token starts, the text as it is shown,
 * the pairs that are joined (a, b, rank, joined: sorted by a, b), and the token of each
 * single character (code point, token: sorted). */
static const uint32_t *big_text_at, *big_pair, *big_char;
static const char     *big_text;
static uint32_t        big_pairs, big_chars;
static int             big_first_byte;		/* the token of the byte 0 */

#define BIG_PIECE	65536			/* characters that are joined together */
#define BIG_NONE	0xffffffffu

/* Which token do a and b make, and how early was that learned? */
static int big_join(int a, int b, uint32_t *rank)
{
	uint64_t want = (uint64_t)a << 32 | (uint32_t)b;
	uint32_t lo = 0, hi = big_pairs;
	while (lo < hi) {
		uint32_t mid = (lo + hi) / 2;
		const uint32_t *p = big_pair + 4 * (size_t)mid;
		uint64_t have = (uint64_t)p[0] << 32 | p[1];
		if (have == want) { *rank = p[2]; return (int)p[3]; }
		if (have < want) lo = mid + 1; else hi = mid;
	}
	*rank = BIG_NONE;
	return -1;
}

/* The token of one character, or -1. */
static int big_char_token(uint32_t c)
{
	uint32_t lo = 0, hi = big_chars;
	while (lo < hi) {
		uint32_t mid = (lo + hi) / 2;
		if (big_char[2 * mid] == c) return (int)big_char[2 * mid + 1];
		if (big_char[2 * mid] < c) lo = mid + 1; else hi = mid;
	}
	return -1;
}

/* How many bytes is the character at u, and which one is it?  0: these bytes are none. */
static int big_utf8(const unsigned char *u, uint32_t *c)
{
	if (u[0] < 0x80) { *c = u[0]; return 1; }
	if (u[0] >= 0xC2 && u[0] <= 0xDF && (u[1] & 0xC0) == 0x80) {
		*c = (uint32_t)(u[0] & 31) << 6 | (u[1] & 63);
		return 2;
	}
	if ((u[0] & 0xF0) == 0xE0 && (u[1] & 0xC0) == 0x80 && (u[2] & 0xC0) == 0x80) {
		*c = (uint32_t)(u[0] & 15) << 12 | (uint32_t)(u[1] & 63) << 6 | (u[2] & 63);
		return *c >= 0x800 && (*c < 0xD800 || *c > 0xDFFF) ? 3 : 0;
	}
	if ((u[0] & 0xF8) == 0xF0 && (u[1] & 0xC0) == 0x80 && (u[2] & 0xC0) == 0x80
	 && (u[3] & 0xC0) == 0x80) {
		*c = (uint32_t)(u[0] & 7) << 18 | (uint32_t)(u[1] & 63) << 12
		   | (uint32_t)(u[2] & 63) << 6 | (u[3] & 63);
		return *c >= 0x10000 && *c <= 0x10FFFF ? 4 : 0;
	}
	return 0;
}

/* A piece of text while its tokens are joined: the token at each place, or -1 when it
 * went into the one before; the places before and after; and for the pair that starts
 * there its rank and what it makes. */
static struct big_piece {
	int      sym[BIG_PIECE], next[BIG_PIECE], prev[BIG_PIECE], to[BIG_PIECE];
	uint32_t rank[BIG_PIECE];
	uint64_t heap[3 * BIG_PIECE];	/* rank << 32 | place: the smallest is first */
	int      n, in_heap;
} *big_piece;

static void big_heap_add(uint32_t rank, int at)
{
	uint64_t *h = big_piece->heap, v = (uint64_t)rank << 32 | (uint32_t)at;
	int i = big_piece->in_heap++;
	for (; i && h[(i - 1) / 2] > v; i = (i - 1) / 2) h[i] = h[(i - 1) / 2];
	h[i] = v;
}

static uint64_t big_heap_take(void)
{
	uint64_t *h = big_piece->heap, first = h[0], v = h[--big_piece->in_heap];
	int n = big_piece->in_heap, i = 0;
	for (;;) {
		int k = 2 * i + 1;
		if (k >= n) break;
		if (k + 1 < n && h[k + 1] < h[k]) k++;
		if (h[k] >= v) break;
		h[i] = h[k];
		i = k;
	}
	h[i] = v;
	return first;
}

/* Note the pair that starts at this place, if the two can be joined. */
static void big_pair_at(int at)
{
	struct big_piece *p = big_piece;
	p->rank[at] = BIG_NONE;
	if (p->next[at] >= p->n) return;
	p->to[at] = big_join(p->sym[at], p->sym[p->next[at]], &p->rank[at]);
	if (p->to[at] >= 0) big_heap_add(p->rank[at], at);
}

/* Join the tokens of the piece: always the pair that was learned earliest, and of those
 * the first.  Adds what is left to token[]; returns how many there are then. */
static int big_joined(int *token, int n, int most)
{
	struct big_piece *p = big_piece;
	p->in_heap = 0;
	for (int i = 0; i < p->n; i++) {
		p->next[i] = i + 1;
		p->prev[i] = i - 1;
	}
	for (int i = 0; i < p->n; i++) big_pair_at(i);
	while (p->in_heap) {
		uint64_t top = big_heap_take();
		int at = (int)(uint32_t)top, after;
		if (p->rank[at] != (uint32_t)(top >> 32)) continue;	/* no longer so */
		after = p->next[at];
		p->sym[at]     = p->to[at];
		p->sym[after]  = -1;
		p->rank[after] = BIG_NONE;
		p->next[at]    = p->next[after];
		if (p->next[at] < p->n) p->prev[p->next[at]] = at;
		if (p->prev[at] >= 0) big_pair_at(p->prev[at]);
		big_pair_at(at);
	}
	for (int i = 0; i < p->n; i++) {
		if (p->sym[i] < 0) continue;
		if (n >= most) die("that is too long");
		token[n++] = p->sym[i];
	}
	p->n = 0;
	return n;
}

/* Add the tokens of a text; returns how many there are then.  A space is the character
 * U+2581 to the model.  No token has a line end and something else, so the text is
 * taken piece by piece: what is between line ends, and the line ends. */
static int big_encode(const char *s, int *token, int n, int most)
{
	const unsigned char *u = (const unsigned char *)s;
	struct big_piece *p = big_piece;
	int ends = 0;
	p->n = 0;
	while (*u) {
		uint32_t c = 0;
		int len = big_utf8(u, &c), t = -1;
		if ((*u == '\n') != ends || p->n > BIG_PIECE - 4) {
			n = big_joined(token, n, most);
			ends = *u == '\n';
		}
		if (len) t = big_char_token(c == ' ' ? 0x2581 : c);
		if (t >= 0) p->sym[p->n++] = t;
		else for (int i = 0; i < (len ? len : 1); i++) p->sym[p->n++] = big_first_byte + u[i];
		u += len ? len : 1;
	}
	return big_joined(token, n, most);
}

/* A question as the model learned to expect one.  Returns the number of tokens. */
static int big_ask(const char *rules, const char *ask, int *token, int most)
{
	static char text[16384];
	int n = 0;
	if (strlen(rules) + 8 > sizeof(text) || (ask && strlen(ask) + 8 > sizeof(text)))
		die("that is too long");
	token[n++] = TOK_BOS;
	token[n++] = TOK_TURN;
	snprintf(text, sizeof(text), "system\n%s", rules);
	n = big_encode(text, token, n, most - 8);
	token[n++] = TOK_END;
	n = big_encode("\n", token, n, most - 7);
	token[n++] = TOK_TURN;
	if (!ask) return big_encode("user\n", token, n, most - 6);
	snprintf(text, sizeof(text), "user\n%s", ask);
	n = big_encode(text, token, n, most - 5);
	token[n++] = TOK_END;
	n = big_encode("\n", token, n, most - 4);
	token[n++] = TOK_TURN;
	return big_encode("model\n", token, n, most);
}

/* ---- Opening it ---------------------------------------------------- */

/* How much of the file a program needs that only turns text into tokens and back: the first
 * page, and the tables for that. */
static size_t big_tables(const struct big_file *f)
{
	const size_t r = 255;
	return 4096 + ((4 * ((size_t)f->vocab + 1) + r) & ~r) + (((size_t)f->text + r) & ~r)
	     + ((16 * (size_t)f->pairs + r) & ~r) + ((8 * (size_t)f->chars + r) & ~r);
}

static const void *big_at;

static const void *big_take_bytes(size_t bytes)
{
	const void *p = big_at;
	big_at = (const char *)p + ((bytes + 255) & ~(size_t)255);
	return p;
}

static struct big_mul big_take_mul(void)
{
	const uint32_t *h = big_take_bytes(256);
	struct big_mul m = { .rows4 = h[0], .rows8 = h[1], .inputs = h[2], .cols = h[3], .runs = h[4] };
	size_t rows = (size_t)m.rows4 + m.rows8;
	if (m.runs > BIG_RUNS || m.cols > BIG_FFN_MAX + 16 * BIG_RUNS || m.inputs > BIG_FFN_MAX
	 || m.rows4 % 256 || m.rows8 % 128 || m.inputs % 4)
		die("I cannot use this model");
	memcpy(m.run, h + 5, m.runs * sizeof(m.run[0]));
	m.at    = big_take_bytes(2 * (size_t)m.inputs);
	m.by    = big_take_bytes(4 * (size_t)m.inputs);
	m.scale = big_take_bytes(4 * rows);
	m.add   = big_take_bytes(4 * rows);
	m.w     = big_take_bytes(((size_t)m.rows4 + 2 * (size_t)m.rows8) * m.cols / 2);
	return m;
}

/* file is the mapped model.  Working memory for that many tokens. */
static void big_open(const void *file, int tokens)
{
	big = file;
	int d = (int)big->dim, v = (int)big->vocab, layers = (int)big->layers;
	if (memcmp(big->magic, "KAPMODEL", 8) || big->version != 2 || !d || d > BIG_DIM_MAX
	 || big->ffn_high > BIG_FFN_MAX || big->ffn_low > BIG_FFN_MAX || big->head_far > BIG_HEAD_MAX
	 || big->head_near > big->head_far || layers > BIG_LAYERS_MAX || big->own > big->layers
	 || big->per > BIG_PER_MAX || big->heads * big->head_far > BIG_FFN_MAX
	 || big->told_bits > 8 || big->emb_bits > 8)
		die("I cannot use this model");
	big_at      = (const char *)file + 4096;
	big_text_at = big_take_bytes(4 * ((size_t)v + 1));
	big_text    = big_take_bytes(big->text);
	big_pair    = big_take_bytes(16 * (size_t)big->pairs);
	big_char    = big_take_bytes(8 * (size_t)big->chars);
	big_pairs   = big->pairs;
	big_chars   = big->chars;
	big_first_byte = (int)big->first_byte;
	big_piece   = need_big(sizeof(*big_piece));
	big_room    = (tokens + 63) & ~63;
	if (big_remote) return;		/* the machine has all that follows */

	big_theta[0]  = big_take_bytes(2 * (size_t)big->head_near);
	big_theta[1]  = big_take_bytes(2 * (size_t)big->head_far);
	big_told_book = big_take_bytes(((size_t)layers << big->told_bits) * 4);
	big_told_by   = big_take_bytes((size_t)layers * big->per * 4);
	big_emb_book  = big_take_bytes((size_t)4 << big->emb_bits);
	big_sizes     = big_take_bytes(4 * 256);
	big_layer     = need((size_t)layers * sizeof(*big_layer));
	for (int i = 0; i < layers; i++) {
		struct big_layer *l = &big_layer[i];
		l->far  = (int)(big->far >> i & 1);
		l->head = (int)(l->far ? big->head_far : big->head_near);
		l->ffn_rows = (int)(i < (int)big->own ? big->ffn_low : big->ffn_high);
		l->qkv  = big_take_mul();
		l->q_norm = big_take_bytes(4 * (size_t)l->head);
		if (i < (int)big->own) l->k_norm = big_take_bytes(4 * (size_t)l->head);
		l->o    = big_take_mul();
		l->attn_norm = big_take_bytes(4 * (size_t)d);
		l->ffn  = big_take_mul();
		l->down = big_take_mul();
		l->ffw_norm = big_take_bytes(4 * (size_t)d);
		l->ig   = big_take_mul();
		l->proj = big_take_mul();
		l->post_norm = big_take_bytes(4 * (size_t)d);
		l->scalar = *(const float *)big_take_bytes(4);
		l->src = i;
		if (i < (int)big->own) {
			l->keys   = need_big((size_t)big_room * (size_t)l->head);
			l->values = need_big((size_t)big_room * (size_t)l->head);
			l->kscale = need_big(((size_t)big_room + 64) * sizeof(float));
			l->vscale = need_big(((size_t)big_room + 64) * sizeof(float));
		} else {		/* the last layer of its kind that keeps them */
			for (l->src = (int)big->own - 1; l->src > 0 && big_layer[l->src].far != l->far; ) l->src--;
		}
		if ((int)l->qkv.rows4 != (int)big->heads * l->head || (int)l->ffn.rows4 != 2 * l->ffn_rows
		 || (int)l->qkv.rows8 != (i < (int)big->own ? 2 * l->head : 0))
			die("I cannot use this model");
	}
	big_scores  = big_take_mul();
	big_records = (const uint8_t *)file + big->records;

	big_tok    = need_big((BIG_BATCH + 1) * sizeof(*big_tok));
	big_logits = need_big((size_t)v * sizeof(float));
	big_scaled = need_big(BIG_FFN_MAX * sizeof(float));
	size_t seen = (size_t)BIG_BATCH * big->heads * ((size_t)big_room + 64);
	big_seen_sum = need_big(seen * sizeof(*big_seen_sum));
	big_seen     = need_big(seen * sizeof(*big_seen));
	big_seen_hi  = need_big(seen);
	big_seen_lo  = need_big(seen);
	for (int t = 0; t < BIG_BATCH; t++) {
		big_in[t] = need_big(BIG_FFN_MAX + 16 * BIG_RUNS + 256);
#ifdef HAS_SVE_CODE
		big_wide[t] = need_big(8 * (BIG_FFN_MAX + 16 * BIG_RUNS) + 256);
#endif
	}
}

#endif /* CMD_BIGMODEL_H */
