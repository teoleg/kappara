/*
 * tools/loop-speed.c -- how many weights a second can an ARM chip multiply?
 *
 *     loop-speed
 *
 * The big model reads as fast as its innermost loop.  This tries ways to write that loop, with
 * weights that are in the cache and with weights that come from memory, on 1 CPU, 2, and so on.
 * It decides nothing in kappara; the numbers are for docs/BENCHMARK.md.
 *
 * "now" is big_rows() of cmd/bigmodel.h, which is "4 bits" with all that the model needs around
 * it.  In the others, too, the weights of 16 rows (8 for SMMLA) stand together in the order in
 * which they are read.  Each is compared with the plain sum first.
 */
#include <arm_neon.h>
#include <fcntl.h>
#include <pthread.h>
#include <stddef.h>
#include "../cmd/bigmodel.h"
#ifdef __APPLE__
#define ACCELERATE_NEW_LAPACK
#include <Accelerate/Accelerate.h>
#include <pthread/qos.h>
#include <sys/sysctl.h>
#else
#include <sys/auxv.h>
#endif

enum { COLS = 2048, NOW_ROWS = 256, MOST = 8 };

#define NEON_IN static inline __attribute__((always_inline))

/* ---- 4 bits, SDOT: 64 bytes are 16 rows * (4 columns in the low half, 4 in the high half) ---- */

NEON_IN void panel4(int32_t *out, const uint8_t *w, const int8_t *const *x, const int n)
{
	const uint8x16_t half = vdupq_n_u8(15);
	int32x4_t s[4][4];
	for (int t = 0; t < n; t++) for (int i = 0; i < 4; i++) s[t][i] = vdupq_n_s32(0);
	for (int c = 0; c < COLS; c += 16, w += 128) {
		uint8x16_t a[4], b[4];
		int8x16_t  y[4];
		for (int t = 0; t < n; t++) y[t] = vld1q_s8(x[t] + c);
		for (int i = 0; i < 4; i++) { a[i] = vld1q_u8(w + 16 * i); b[i] = vld1q_u8(w + 64 + 16 * i); }
		for (int i = 0; i < 4; i++) {
			int8x16_t l0 = vreinterpretq_s8_u8(vandq_u8(a[i], half)), h0 = vreinterpretq_s8_u8(vshrq_n_u8(a[i], 4));
			int8x16_t l1 = vreinterpretq_s8_u8(vandq_u8(b[i], half)), h1 = vreinterpretq_s8_u8(vshrq_n_u8(b[i], 4));
			for (int t = 0; t < n; t++) {
				s[t][i] = vdotq_laneq_s32(s[t][i], l0, y[t], 0);
				s[t][i] = vdotq_laneq_s32(s[t][i], h0, y[t], 1);
				s[t][i] = vdotq_laneq_s32(s[t][i], l1, y[t], 2);
				s[t][i] = vdotq_laneq_s32(s[t][i], h1, y[t], 3);
			}
		}
	}
	for (int t = 0; t < n; t++) for (int i = 0; i < 4; i++) vst1q_s32(out + 16 * t + 4 * i, s[t][i]);
}

/* ---- 2 bits, SDOT: 64 bytes are 16 rows * 16 columns ---- */

NEON_IN void panel2(int32_t *out, const uint8_t *w, const int8_t *const *x, const int n)
{
	const uint8x16_t three = vdupq_n_u8(3);
	int32x4_t s[4][4];
	for (int t = 0; t < n; t++) for (int i = 0; i < 4; i++) s[t][i] = vdupq_n_s32(0);
	for (int c = 0; c < COLS; c += 16, w += 64) {
		int8x16_t y[4];
		for (int t = 0; t < n; t++) y[t] = vld1q_s8(x[t] + c);
		for (int i = 0; i < 4; i++) {
			uint8x16_t a = vld1q_u8(w + 16 * i);
			int8x16_t p0 = vreinterpretq_s8_u8(vandq_u8(a, three));
			int8x16_t p1 = vreinterpretq_s8_u8(vandq_u8(vshrq_n_u8(a, 2), three));
			int8x16_t p2 = vreinterpretq_s8_u8(vandq_u8(vshrq_n_u8(a, 4), three));
			int8x16_t p3 = vreinterpretq_s8_u8(vshrq_n_u8(a, 6));
			for (int t = 0; t < n; t++) {
				s[t][i] = vdotq_laneq_s32(s[t][i], p0, y[t], 0);
				s[t][i] = vdotq_laneq_s32(s[t][i], p1, y[t], 1);
				s[t][i] = vdotq_laneq_s32(s[t][i], p2, y[t], 2);
				s[t][i] = vdotq_laneq_s32(s[t][i], p3, y[t], 3);
			}
		}
	}
	for (int t = 0; t < n; t++) for (int i = 0; i < 4; i++) vst1q_s32(out + 16 * t + 4 * i, s[t][i]);
}

/* ---- 4 bits, SMMLA: 64 bytes are 4 pairs of rows * (8 columns low, 8 high); x: pairs of tokens ---- */

__attribute__((target("arch=armv8.6-a+i8mm")))
static void pairs4(int32_t *out, const uint8_t *w, const int8_t *x, int n)
{
	const uint8x16_t half = vdupq_n_u8(15);
	int32x4_t s[4][4];
	const int p = n / 2;
	for (int t = 0; t < 4; t++) for (int i = 0; i < 4; i++) s[t][i] = vdupq_n_s32(0);
	for (int c = 0; c < COLS; c += 16, w += 64, x += 32 * p) {
#define PAIR(i) { \
		uint8x16_t a = vld1q_u8(w + 16 * i); \
		int8x16_t l = vreinterpretq_s8_u8(vandq_u8(a, half)), h = vreinterpretq_s8_u8(vshrq_n_u8(a, 4)); \
		s[0][i] = vmmlaq_s32(vmmlaq_s32(s[0][i], l, y0), h, z0); \
		s[1][i] = vmmlaq_s32(vmmlaq_s32(s[1][i], l, y1), h, z1); \
		if (p == 4) { \
			s[2][i] = vmmlaq_s32(vmmlaq_s32(s[2][i], l, y2), h, z2); \
			s[3][i] = vmmlaq_s32(vmmlaq_s32(s[3][i], l, y3), h, z3); \
		} }
		int8x16_t y0 = vld1q_s8(x), y1 = vld1q_s8(x + 16), y2 = y0, y3 = y0;
		int8x16_t z0 = vld1q_s8(x + 16 * p), z1 = vld1q_s8(x + 16 * p + 16), z2 = z0, z3 = z0;
		if (p == 4) {
			y2 = vld1q_s8(x + 32); y3 = vld1q_s8(x + 48);
			z2 = vld1q_s8(x + 96); z3 = vld1q_s8(x + 112);
		}
		PAIR(0) PAIR(1) PAIR(2) PAIR(3)
#undef PAIR
	}
	/* s[pair of tokens][pair of rows] = r0t0 r0t1 r1t0 r1t1 */
	for (int t = 0; t < p; t++)
		for (int i = 0; i < 4; i++) {
			int32_t v[4];
			vst1q_s32(v, s[t][i]);
			out[8 * (2 * t) + 2 * i] = v[0];     out[8 * (2 * t + 1) + 2 * i] = v[1];
			out[8 * (2 * t) + 2 * i + 1] = v[2]; out[8 * (2 * t + 1) + 2 * i + 1] = v[3];
		}
}

/* ---- what is measured ---- */

static int8_t input[MOST][COLS], paired4[4 * COLS], paired8[8 * COLS];
static const int8_t *const tokens[4] = { input[0], input[1], input[2], input[3] };
static volatile int32_t sink;

/* Each goes over `bytes` of weights once and returns how many weights * tokens that was. */
static double now(const uint8_t *w, size_t bytes)
{
	static const struct big_mul m = { .rows4 = NOW_ROWS, .cols = COLS, .inputs = COLS,
	                                  .runs = 1, .run = { { COLS / 16, 0 } } };
	static __thread int32_t sum[BIG_BATCH][256];
	const size_t one = COLS * NOW_ROWS / 2;
	size_t parts = bytes / one;
	for (size_t i = 0; i < parts; i++) { big_rows(sum, w + i * one, &m); sink += sum[0][0]; }
	return (double)parts * NOW_ROWS * COLS * big_nt;
}

#define OVER(name, call, one, macs)							\
static double name(const uint8_t *w, size_t bytes)					\
{											\
	int32_t out[16 * 8];								\
	size_t parts = bytes / (one);							\
	for (size_t i = 0; i < parts; i++, w += (one)) { call; sink += out[0]; }	\
	return (double)parts * (macs);							\
}
OVER(sdot4_1, panel4(out, w, tokens, 1), COLS * 8, 16.0 * COLS)
OVER(sdot4_4, panel4(out, w, tokens, 4), COLS * 8, 64.0 * COLS)
OVER(sdot2_1, panel2(out, w, tokens, 1), COLS * 4, 16.0 * COLS)
OVER(sdot2_4, panel2(out, w, tokens, 4), COLS * 4, 64.0 * COLS)
OVER(mmla4_4, pairs4(out, w, paired4, 4), COLS * 4, 32.0 * COLS)
OVER(mmla4_8, pairs4(out, w, paired8, 8), COLS * 4, 64.0 * COLS)

#ifdef __APPLE__
/* Floats with Apple's own library: 512 rows at a time, 64 tokens. */
static double floats(const uint8_t *w, size_t bytes)
{
	static __thread float *x, *y;
	if (!x) { x = calloc(64 * COLS, 4); y = calloc(64 * 512, 4); }
	const size_t one = 512 * COLS * 4, parts = bytes / one;
	for (size_t i = 0; i < parts; i++)
		cblas_sgemm(CblasRowMajor, CblasNoTrans, CblasTrans, 512, 64, COLS, 1,
		            (const float *)(w + i * one), COLS, x, COLS, 0, y, 64);
	sink += (int32_t)y[0];
	return (double)parts * 512 * COLS * 64;
}
static int has(const char *what)
{
	int v = 0;
	size_t n = sizeof v;
	return !sysctlbyname(what, &v, &n, NULL, 0) && v;
}
static int has_i8mm(void) { return has("hw.optional.arm.FEAT_I8MM"); }
#else
static int has_i8mm(void) { return (getauxval(AT_HWCAP2) >> 13) & 1; }
#endif

struct run { double (*f)(const uint8_t *, size_t); const uint8_t *w; size_t bytes; int times; double work; };

static void *runner(void *p)
{
	struct run *r = p;
	for (int i = 0; i < r->times; i++) r->work += r->f(r->w, r->bytes);
	return NULL;
}

static double go(double (*f)(const uint8_t *, size_t), const uint8_t *w, size_t bytes, int threads, int times)
{
	struct run r[16];
	pthread_t t[16];
	pthread_attr_t a;
	pthread_attr_init(&a);
#ifdef __APPLE__
	pthread_attr_set_qos_class_np(&a, QOS_CLASS_USER_INITIATED, 0);
#endif
	pthread_attr_setstacksize(&a, 1 << 20);
	struct timespec s, e;
	clock_gettime(CLOCK_MONOTONIC, &s);
	for (int i = 0; i < threads; i++) {
		r[i] = (struct run){ f, w + (bytes / threads & ~4095ul) * i, bytes / threads & ~4095ul, times, 0 };
		pthread_create(&t[i], &a, runner, &r[i]);
	}
	double work = 0;
	for (int i = 0; i < threads; i++) { pthread_join(t[i], NULL); work += r[i].work; }
	clock_gettime(CLOCK_MONOTONIC, &e);
	return work / ((double)(e.tv_sec - s.tv_sec) * 1e9 + (double)(e.tv_nsec - s.tv_nsec));
}

static void one(const char *name, double (*f)(const uint8_t *, size_t), const uint8_t *w, size_t big_bytes, int cpus, double per_byte)
{
	const size_t small = 1 << 20;			/* for each thread, in its cache */
	printf("%-22s", name);
	for (int t = 1; t <= cpus; t++) {
		double probe = go(f, w, small * (size_t)t, t, 4);
		int times = (int)(probe * 0.15e9 / ((double)small * per_byte * t)) + 1;
		printf(" %6.0f", go(f, w, small * (size_t)t, t, times));
	}
	printf("  |");
	for (int t = 1; t <= cpus; t++) {
		double g = go(f, w, big_bytes, t, 1);
		printf(" %6.0f (%2.0f GB/s)", g, g / per_byte);
	}
	printf("\n");
	fflush(stdout);
}

static void check(const uint8_t *w)
{
	int32_t out[16 * 8];
	int bad4 = 0, bad2 = 0, badm = 0;
	panel4(out, w, tokens, 4);
	for (int t = 0; t < 4; t++) for (int r = 0; r < 16; r++) {
		int32_t s = 0;
		for (int c = 0; c < COLS; c++) {
			uint8_t b = w[c / 8 * 64 + r * 4 + c % 4];
			s += (c % 8 < 4 ? b & 15 : b >> 4) * input[t][c];
		}
		bad4 += s != out[16 * t + r];
	}
	panel2(out, w, tokens, 4);
	for (int t = 0; t < 4; t++) for (int r = 0; r < 16; r++) {
		int32_t s = 0;
		for (int c = 0; c < COLS; c++)
			s += (w[c / 16 * 64 + r * 4 + c % 4] >> 2 * (c % 16 / 4) & 3) * input[t][c];
		bad2 += s != out[16 * t + r];
	}
	if (has_i8mm()) for (int n = 4; n <= 8; n += 4) {
		pairs4(out, w, n == 4 ? paired4 : paired8, n);
		for (int t = 0; t < n; t++) for (int r = 0; r < 8; r++) {
			int32_t s = 0;
			for (int c = 0; c < COLS; c++) {
				uint8_t b = w[c / 16 * 64 + r / 2 * 16 + r % 2 * 8 + c % 8];
				s += (c % 16 < 8 ? b & 15 : b >> 4) * input[t][c];
			}
			badm += s != out[8 * t + r];
		}
	}
	printf("the same as the plain sums: 4 bits %s, 2 bits %s, SMMLA %s\n", bad4 ? "NO" : "yes",
	       bad2 ? "NO" : "yes", !has_i8mm() ? "is not in this chip" : badm ? "NO" : "yes");
}

int main(void)
{
	const size_t big_bytes = 512 << 20;
	uint8_t *w = mmap(NULL, big_bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
	int cpus = (int)sysconf(_SC_NPROCESSORS_ONLN);
	if (cpus > 8) cpus = 8;
	uint64_t r = 88172645463325252ull;
	for (size_t i = 0; i < big_bytes / 8; i++) {
		r ^= r << 13; r ^= r >> 7; r ^= r << 17;
		((uint64_t *)(void *)w)[i] = r;
	}
	for (int t = 0; t < MOST; t++) for (int c = 0; c < COLS; c++) {
		r ^= r << 13; r ^= r >> 7; r ^= r << 17;
		input[t][c] = (int8_t)(r % 255 - 127);
	}
	/* pairs of tokens: 8 columns of one, 8 of the other */
	for (int n = 4; n <= 8; n += 4) for (int c = 0; c < COLS; c += 8) for (int t = 0; t < n; t++)
		memcpy((n == 4 ? paired4 : paired8) + c * n + t * 8, input[t] + c, 8);
	check(w);
	for (int t = 0; t < BIG_BATCH; t++) big_in[t] = input[t];
	printf("billions of weights * tokens a second, 1 to %d CPUs: from the cache | from memory\n", cpus);
	big_nt = 1; one("now, 1 token",  now, w, big_bytes, cpus, 2);
	big_nt = 4; one("now, 4 tokens", now, w, big_bytes, cpus, 8);
	one("4 bits, 1 token",     sdot4_1, w, big_bytes, cpus, 2);
	one("4 bits, 4 tokens",    sdot4_4, w, big_bytes, cpus, 8);
	one("2 bits, 1 token",     sdot2_1, w, big_bytes, cpus, 4);
	one("2 bits, 4 tokens",    sdot2_4, w, big_bytes, cpus, 16);
	if (has_i8mm()) {
		one("4 bits, SMMLA, 4", mmla4_4, w, big_bytes, cpus, 8);
		one("4 bits, SMMLA, 8", mmla4_8, w, big_bytes, cpus, 16);
	}
#ifdef __APPLE__
	memset(w, 0, big_bytes);
	one("floats, 64 tokens", floats, w, big_bytes, cpus, 16);
#endif
	return 0;
}
