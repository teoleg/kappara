/*
 * cmd/maths.h -- vectors, 1-byte matrices and model files, for running the
 * language model of tellme (cmd/meaning.h)
 *
 * tools/index-manual.c runs cmd/meaning.h on the machine that builds kappara,
 * which may not be ARM.  The loops for that give the same results.
 */
#ifndef CMD_MATHS_H
#define CMD_MATHS_H

#ifdef __aarch64__
#include <arm_neon.h>
#endif
#if defined(__aarch64__) && !defined(BIG_NEON)	/* BIG_NEON: an ARM chip that is not QEMU */
#define HAS_SVE_CODE
#include <arm_sve.h>
#endif
#ifdef __AVX2__
#include <immintrin.h>
#endif
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

typedef float   v4 __attribute__((vector_size(16), aligned(4)));
typedef int32_t i4 __attribute__((vector_size(16), aligned(4)));

static inline v4 v4_all(float f)   { return (v4){ f, f, f, f }; }
static inline float v4_sum(v4 a)   { return (a[0] + a[1]) + (a[2] + a[3]); }
#define V(p)	(*(v4 *)(p))

/* A matrix of 1-byte weights with one scale per row.  Row r, column c is
 * scale[r] * w[c/4 * 4*rows + 4*r + c%4]. */
struct qmat {
	const float  *scale;
	const int8_t *w;
	int rows, cols;
};

static int has_sve;
static int has_sdot;		/* set it before the first matvec */
static int8_t *in8;		/* matvec input as 1-byte values */

static const char *prog = "model";	/* for error messages */

static void die(const char *what)
{
	printf("%s: %s\n", prog, what);
	exit(1);
}

static void *need(size_t bytes)
{
	void *p = calloc(1, bytes);
	if (!p) die("out of memory");
	return p;
}

/* Too big for the 4 MB heap. */
static void *need_big(size_t bytes)
{
	void *p = mmap(0, bytes, PROT_READ | PROT_WRITE,
	               MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (p == MAP_FAILED) die("out of memory");
	return p;
}

static const char *map_file(const char *path, long *size)
{
	int fd = open(path, 0);
	if (fd < 0) die("cannot open the model");
	*size = lseek(fd, 0, SEEK_END);
	if (*size <= 0) die("cannot read the model");
	void *p = mmap(0, (size_t)*size, PROT_READ, MAP_PRIVATE, fd, 0);
	if (p == MAP_FAILED) die("out of memory for the model");
	close(fd);
	return p;
}

static const char *file_at, *file_end;	/* where load_model has got to */

static const void *next(long bytes)
{
	const char *p = file_at;
	if (bytes > file_end - p) die("model file is too short");
	file_at += bytes;
	return p;
}

static struct qmat next_matrix(int rows, int cols)
{
	struct qmat a = { .rows = rows, .cols = cols };
	a.scale = next(4L * rows);
	a.w     = next((long)rows * cols);
	return a;
}

static void open_model(const char *path)
{
	long size;
	file_at  = map_file(path, &size);
	file_end = file_at + size;
}

/* ---- Maths -------------------------------------------------------- */

/* e^a: a = n*ln2 + r with |r| <= ln2/2, a polynomial for e^r, and 2^n made
 * by writing n into the exponent bits.  Good to about 1e-7 relative. */
static inline v4 v4_exp(v4 a)
{
	const v4 lo = v4_all(-87.0f), hi = v4_all(88.0f);
	const v4 magic = v4_all(12582912.0f);	/* 1.5 * 2^23: rounds */
	i4 below = a < lo, above = a > hi;
	a = (v4)(((i4)a & ~below) | ((i4)lo & below));
	a = (v4)(((i4)a & ~above) | ((i4)hi & above));

	v4 t = a * 1.44269504f + magic;
	v4 n = t - magic;
	v4 r = a - n * 0.693359375f + n * 2.12194440e-4f;
	v4 p = v4_all(1.9875691500e-4f);
	p = p * r + 1.3981999507e-3f;
	p = p * r + 8.3334519073e-3f;
	p = p * r + 4.1665795894e-2f;
	p = p * r + 1.6666665459e-1f;
	p = p * r + 5.0000001201e-1f;
	p = p * r * r + r + 1.0f;
	i4 e = ((i4)t - (i4)magic + 127) << 23;
	return p * (v4)e;
}

static inline float exp1(float a) { return v4_exp(v4_all(a))[0]; }

#ifdef HAS_SVE_CODE

/* out = a * in8, for 4*N rows starting at r.  Nearly all the time goes here.
 * Each step takes 4 columns: x repeats the 4 inputs, and every vector of
 * weights holds those columns for 4 rows. */
#define ROWS(N, ADD)							\
	for (; r + 4 * (N) <= a->rows; r += 4 * (N)) {			\
		const int8_t *w = a->w + 4L * r;			\
		int32x4_t sum[N];					\
		for (int n = 0; n < (N); n++) sum[n] = vdupq_n_s32(0);	\
		for (int c = 0; c < a->cols; c += 4, w += 4L * a->rows) { \
			int8x16_t x4 = vreinterpretq_s8_s32(		\
				vld1q_dup_s32((const int32_t *)(in8 + c))); \
			for (int n = 0; n < (N); n++)			\
				sum[n] = ADD(sum[n], x4, vld1q_s8(w + 16 * n)); \
		}							\
		for (int n = 0; n < (N); n++)				\
			vst1q_f32(out + r + 4 * n, vmulq_f32(		\
				vcvtq_f32_s32(sum[n]), vmulq_n_f32(	\
				vld1q_f32(a->scale + r + 4 * n), scale))); \
	}

__attribute__((target("arch=armv8.2-a+dotprod")))
static void mul_sdot(float *out, const struct qmat *a, float scale)
{
	int r = 0;
	ROWS(16, vdotq_s32)
	ROWS(4,  vdotq_s32)
	ROWS(1,  vdotq_s32)
}

/* The same with vectors as wide as the CPU has.  The weights are loaded as 64-bit
 * numbers, two rows each: an emulator such as the phone's loads one number at a
 * time, so that fewer and longer ones are faster. */
__attribute__((target("arch=armv8.2-a+sve+dotprod")))
static void mul_sve(float *out, const struct qmat *a, float scale)
{
	long lanes = (long)svcntw(), rows = a->rows, step = 4L * rows;
	for (long r = 0; r < rows; r += 4 * lanes) {
		svbool_t p0 = svwhilelt_b32(r, rows), p1 = svwhilelt_b32(r + lanes, rows),
		         p2 = svwhilelt_b32(r + 2 * lanes, rows), p3 = svwhilelt_b32(r + 3 * lanes, rows);
		long two = lanes / 2, at = r / 2, end = (rows + 1) / 2;
		svbool_t d0 = svwhilelt_b64(at, end), d1 = svwhilelt_b64(at + two, end),
		         d2 = svwhilelt_b64(at + 2 * two, end), d3 = svwhilelt_b64(at + 3 * two, end);
		svint32_t s0 = svdup_s32(0), s1 = s0, s2 = s0, s3 = s0;
		const int64_t *w = (const int64_t *)(a->w + 4 * r);
#define S8(p, n) svreinterpret_s8(svld1_vnum_s64(p, w, n))
		for (int c = 0; c < a->cols; c += 4, w = (const int64_t *)((const char *)w + step)) {
			svint8_t x4 = svreinterpret_s8(svdup_s32(*(const int32_t *)(in8 + c)));
			s0 = svdot_s32(s0, x4, S8(d0, 0));
			if (r + lanes < rows) {
				s1 = svdot_s32(s1, x4, S8(d1, 1));
				s2 = svdot_s32(s2, x4, S8(d2, 2));
				s3 = svdot_s32(s3, x4, S8(d3, 3));
			}
		}
#define OUT(p, s, n) svst1_vnum_f32(p, out + r, n, svmul_x(p, svcvt_f32_x(p, s), \
			svmul_x(p, svld1_vnum_f32(p, a->scale + r, n), scale)))
		OUT(p0, s0, 0); OUT(p1, s1, 1); OUT(p2, s2, 2); OUT(p3, s3, 3);
	}
}

/* The same sum on a CPU without SDOT.  Two products of values up to 127 fit
 * in 16 bits, so add in pairs there before widening. */
static inline int32x4_t add4(int32x4_t sum, int8x16_t p, int8x16_t q)
{
	int16x8_t lo = vmull_s8(vget_low_s8(p), vget_low_s8(q));
	int16x8_t hi = vmull_high_s8(p, q);
	return vpadalq_s16(sum, vpaddq_s16(lo, hi));
}

static void mul_plain(float *out, const struct qmat *a, float scale)
{
	int r = 0;
	ROWS(4, add4)
	ROWS(1, add4)
}

static float max_of(const float *a, int n)
{
	float32x4_t max = vld1q_f32(a);
	for (int i = 4; i < n; i += 4) max = vmaxq_f32(max, vld1q_f32(a + i));
	return vmaxvq_f32(max);
}

/* out[rows] = a[rows][cols] * in[cols], with the input rounded to 1 byte. */
static void matvec(float *out, const struct qmat *a, const float *in)
{
	float32x4_t max = vdupq_n_f32(0);
	for (int i = 0; i < a->cols; i += 4)
		max = vmaxq_f32(max, vabsq_f32(vld1q_f32(in + i)));
	float top = vmaxvq_f32(max);
	if (!(top > 0)) top = 1;
	for (int i = 0; i < a->cols; i += 4) {
		int32x4_t n = vcvtnq_s32_f32(vmulq_n_f32(vld1q_f32(in + i),
		                                         127.0f / top));
		int8x8_t  b = vqmovn_s16(vcombine_s16(vqmovn_s32(n), vdup_n_s16(0)));
		vst1_lane_s32((int32_t *)(in8 + i), vreinterpret_s32_s8(b), 0);
	}
	(has_sve ? mul_sve : has_sdot ? mul_sdot : mul_plain)(out, a, top / 127.0f);
}

#else	/* the same sums on another CPU */

#ifdef __AVX2__
/* sum[r] for as many rows as fit in blocks of 64; returns how many.  The
 * product takes one factor without a sign, so the sign of x moves to w. */
static int sums_avx2(int32_t *sum, const struct qmat *a)
{
	const __m256i ones = _mm256_set1_epi16(1);
	int r = 0;
	for (; r + 64 <= a->rows; r += 64) {
		const int8_t *w = a->w + 4L * r;
		__m256i s[8];
		for (int n = 0; n < 8; n++) s[n] = _mm256_setzero_si256();
		for (int c = 0; c < a->cols; c += 4, w += 4L * a->rows) {
			int32_t four;
			memcpy(&four, in8 + c, 4);
			__m256i x = _mm256_set1_epi32(four), ax = _mm256_abs_epi8(x);
			for (int n = 0; n < 8; n++) {
				__m256i v = _mm256_loadu_si256((const void *)(w + 32 * n));
				v = _mm256_maddubs_epi16(ax, _mm256_sign_epi8(v, x));
				s[n] = _mm256_add_epi32(s[n], _mm256_madd_epi16(v, ones));
			}
		}
		for (int n = 0; n < 8; n++)
			_mm256_storeu_si256((void *)(sum + r + 8 * n), s[n]);
	}
	return r;
}
#endif

static float max_of(const float *a, int n)
{
	float max = a[0];
	for (int i = 1; i < n; i++) if (a[i] > max) max = a[i];
	return max;
}

static void matvec(float *out, const struct qmat *a, const float *in)
{
	float top = 0;
	for (int i = 0; i < a->cols; i++) {
		float f = in[i] < 0 ? -in[i] : in[i];
		if (f > top) top = f;
	}
	if (!(top > 0)) top = 1;
	for (int i = 0; i < a->cols; i++)
		in8[i] = (int8_t)__builtin_rintf(in[i] * (127.0f / top));
	int32_t sum[a->rows];
	int first = 0;
	memset(sum, 0, sizeof(sum));
#ifdef __AVX2__
	first = sums_avx2(sum, a);
#endif
	const int8_t *w = a->w + 4L * first;
	for (int c = 0; first < a->rows && c < a->cols; c += 4, w += 4L * first)
		for (int r = first; r < a->rows; r++, w += 4)
			sum[r] += w[0] * in8[c] + w[1] * in8[c + 1]
			        + w[2] * in8[c + 2] + w[3] * in8[c + 3];
	for (int r = 0; r < a->rows; r++)
		out[r] = (float)sum[r] * (a->scale[r] * (top / 127.0f));
}

#endif

/* Turn n scores into weights that add up to 1.  The array is a multiple of
 * 4 long, so the last vector may run past n; those lanes are given a
 * score so low that they weigh nothing. */
static void softmax(float *a, int n)
{
	int n4 = (n + 3) & ~3;
	for (int i = n; i < n4; i++) a[i] = a[0] - 1000.0f;
	float max = max_of(a, n4);
	v4 sum = v4_all(0);
	for (int i = 0; i < n4; i += 4) {
		V(a + i) = v4_exp(V(a + i) - max);
		sum += V(a + i);
	}
	float scale = 1.0f / v4_sum(sum);
	for (int i = 0; i < n4; i += 4) V(a + i) *= scale;
}

#endif /* CMD_MATHS_H */
