/*
 * cmd/maths.h -- vectors, e^x, memory and mapped files, for running the
 * language model (cmd/bigmodel.h)
 *
 * tools/index-manual.c and tools/ask-model.c run the model on the machine that
 * builds kappara, which may not be ARM.  The loops for that give the same
 * results.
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

static int has_sve;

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

static float max_of(const float *a, int n)
{
	float32x4_t max = vld1q_f32(a);
	for (int i = 4; i < n; i += 4) max = vmaxq_f32(max, vld1q_f32(a + i));
	return vmaxvq_f32(max);
}

#else	/* the same on another CPU */

static float max_of(const float *a, int n)
{
	float max = a[0];
	for (int i = 1; i < n; i++) if (a[i] > max) max = a[i];
	return max;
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
