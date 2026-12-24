/*
 * cmd/story.c -- write a short story with a tiny language model
 *
 *   story                      a random story
 *   story Tom had a red car    continue these words
 *   story -g ...               greedy: the same story every time
 *   story -n 50 -s 7 ...       at most 50 tokens, random seed 7
 *
 * The model is Andrej Karpathy's stories15M, a Llama-2 style transformer
 * with 15 million weights (see models/stories15m/README.md).  The maths is
 * the usual one: per layer, attention over all earlier tokens and then a
 * gated feed-forward network, each added to a running vector.
 *
 * The design goal is speed under an emulator without a JIT (the iPhone),
 * where the cost is per instruction, whatever the instruction does.  So the
 * weights are 1 byte each and the big multiplications use SDOT, which does
 * 16 multiply-adds at once; measured there, that is 11 times faster than
 * NEON floats.  The rest works on 4 floats at a time through GCC vector
 * types.  The key/value cache is stored component by component,
 * [layer][head][component][position], so that attention walks along
 * positions and never sums across a vector.
 */

#include <arm_neon.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/auxv.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define MODEL	"/usr/share/story/model.q8"
#define TOKENS	"/usr/share/story/tokens.bin"

#define TOK_BOS		1	/* starts every story, and ends the last one */
#define TOK_EOS		2
#define TOK_BYTE0	3	/* tokens 3..258 are the raw bytes 0..255 */
#define PROMPT_MAX	256

typedef float   v4 __attribute__((vector_size(16), aligned(4)));
typedef int32_t i4 __attribute__((vector_size(16), aligned(4)));

static inline v4 v4_all(float f)   { return (v4){ f, f, f, f }; }
static inline float v4_sum(v4 a)   { return (a[0] + a[1]) + (a[2] + a[3]); }
#define V(p)	(*(v4 *)(p))

/* ---- Model ------------------------------------------------------- */

struct header {
	char    magic[4];	/* "KKQ8": see tools/quantize-model.py */
	int32_t dim, hidden, layers, heads, kv_heads, vocab, seq;
};

/* A matrix of 1-byte weights with one scale per row.  Row r, column c is
 * scale[r] * w[c/4 * 4*rows + 4*r + c%4]. */
struct qmat {
	const float  *scale;
	const int8_t *w;
	int rows, cols;
};

struct layer { struct qmat q, k, v, o, w1, w2, w3; };

static struct header m;
static int head_size, kv_dim;
static int has_sdot;

static struct qmat   embed;	/* also the output layer */
static struct layer *layer;
static const float  *w_rms_att, *w_rms_ffn, *w_rms_final;

/* Working memory. */
static float *x, *xb, *xb2, *h1, *h2, *q, *k, *v, *att, *logits;
static float *kcache, *vcache;
static int8_t *in8;		/* matvec input as 1-byte values */

static const char **piece;		/* text of each token */
static int    *piece_len;
static float  *piece_score;

static void die(const char *what)
{
	printf("story: %s\n", what);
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

static void load_model(void)
{
	long size;
	file_at  = map_file(MODEL, &size);
	file_end = file_at + size;
	memcpy(&m, next(sizeof(m)), sizeof(m));
	if (memcmp(m.magic, "KKQ8", 4)) die("not a model file");
	if (m.dim <= 0 || m.hidden <= 0 || m.layers <= 0 || m.heads <= 0
	 || m.kv_heads <= 0 || m.vocab <= TOK_BYTE0 + 255 || m.seq <= 0
	 || m.dim > 4096 || m.hidden > 16384 || m.layers > 64
	 || m.vocab > 65536 || m.seq > 4096
	 || m.dim % m.heads || m.heads % m.kv_heads
	 || m.dim % 4 || m.hidden % 4 || m.vocab % 4 || m.seq % 4
	 || (m.dim / m.heads) % 4)
		die("unsupported model shape");
	head_size = m.dim / m.heads;
	kv_dim    = head_size * m.kv_heads;

	long L = m.layers;
	int  d = m.dim, h = m.hidden;
	w_rms_att   = next(4 * L * d);
	w_rms_ffn   = next(4 * L * d);
	w_rms_final = next(4L * d);
	embed = next_matrix(m.vocab, d);
	layer = need(L * sizeof(*layer));
	for (int i = 0; i < L; i++) {
		layer[i].q  = next_matrix(d, d);
		layer[i].k  = next_matrix(kv_dim, d);
		layer[i].v  = next_matrix(kv_dim, d);
		layer[i].o  = next_matrix(d, d);
		layer[i].w1 = next_matrix(h, d);
		layer[i].w2 = next_matrix(d, h);
		layer[i].w3 = next_matrix(h, d);
	}

	size_t f = sizeof(float);
	x = need(d * f); xb = need(d * f); xb2 = need(d * f);
	q = need(d * f); k = need(kv_dim * f); v = need(kv_dim * f);
	h1 = need(h * f); h2 = need(h * f);
	att = need(m.seq * f); logits = need(m.vocab * f);
	in8 = need(d > h ? d : h);
	kcache = need_big(L * kv_dim * m.seq * f);
	vcache = need_big(L * kv_dim * m.seq * f);
}

/* The token spelled exactly s[0..len), or -1. */
static int find_text(const char *s, int len)
{
	for (int i = TOK_BYTE0 + 256; i < m.vocab; i++)
		if (piece_len[i] == len && !memcmp(piece[i], s, len)) return i;
	return -1;
}

static void load_tokens(void)
{
	long size, at = 4;	/* skip the longest-token length */
	const char *file = map_file(TOKENS, &size);
	piece       = need(m.vocab * sizeof(*piece));
	piece_len   = need(m.vocab * sizeof(*piece_len));
	piece_score = need(m.vocab * sizeof(*piece_score));
	for (int i = 0; i < m.vocab; i++) {
		int32_t len;
		if (at + 8 > size) die("token file is too short");
		memcpy(&piece_score[i], file + at, 4);
		memcpy(&len, file + at + 4, 4);
		at += 8;
		if (len < 0 || len > size - at) die("token file is damaged");
		piece[i]     = file + at;
		piece_len[i] = len;
		at += len;
	}
	if (find_text(" ", 1) < 0) die("token file has no space");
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

static float exp1(float a) { return v4_exp(v4_all(a))[0]; }

/* sin and cos for 0 <= a < 1e5: reduce to |r| <= pi/4, then Taylor. */
static void sincos1(double a, float *s, float *c)
{
	int    n = (int)(a * 0.63661977236758134 + 0.5);
	double r = a - n * 1.5707963267948966, z = r * r;
	double sn = r * (1 + z * (-1.0/6 + z * (1.0/120 + z * (-1.0/5040
	              + z * (1.0/362880)))));
	double cs = 1 + z * (-1.0/2 + z * (1.0/24 + z * (-1.0/720
	              + z * (1.0/40320 + z * (-1.0/3628800)))));
	switch (n & 3) {
	case 0: *s = (float) sn; *c = (float) cs; break;
	case 1: *s = (float) cs; *c = (float)-sn; break;
	case 2: *s = (float)-sn; *c = (float)-cs; break;
	case 3: *s = (float)-cs; *c = (float) sn; break;
	}
}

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
	(has_sdot ? mul_sdot : mul_plain)(out, a, top / 127.0f);
}

/* Scale to unit root-mean-square, then by the learned weights. */
static void rmsnorm(float *out, const float *in, const float *w)
{
	v4 ss = v4_all(0);
	for (int i = 0; i < m.dim; i += 4) ss += V(in + i) * V(in + i);
	float s = 1.0f / __builtin_sqrtf(v4_sum(ss) / (float)m.dim + 1e-5f);
	for (int i = 0; i < m.dim; i += 4) V(out + i) = V(in + i) * V(w + i) * s;
}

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

/* One head: compare the query with every earlier key, and mix the earlier
 * values by how well they matched. */
static void attend(float *out, const float *qh, const float *keys,
		   const float *vals, int n)
{
	float scale = 1.0f / __builtin_sqrtf((float)head_size);
	int   n4 = (n + 3) & ~3;
	for (int t = 0; t < n4; t += 4) V(att + t) = v4_all(0);
	for (int c = 0; c < head_size; c++) {
		const float *kc = keys + c * m.seq;
		float qc = qh[c] * scale;
		for (int t = 0; t < n4; t += 4) V(att + t) += V(kc + t) * qc;
	}
	softmax(att, n);
	for (int c = 0; c < head_size; c++) {
		const float *vc = vals + c * m.seq;
		v4 s = v4_all(0);
		for (int t = 0; t < n4; t += 4) s += V(att + t) * V(vc + t);
		out[c] = v4_sum(s);
	}
}

/* Run one token at position pos.  Leaves a score per token in logits[],
 * unless the caller has no use for them (inside the prompt). */
static void forward(int token, int pos, int want_logits)
{
	int d = m.dim;
	float rs[head_size / 2], rc[head_size / 2];

	/* Position is encoded by rotating pairs of components, each pair at
	 * its own speed: 10000^(-i/head_size). */
	for (int i = 0; i < head_size / 2; i++) {
		float speed = exp1(-9.21034037f * (float)(2 * i) / (float)head_size);
		sincos1((double)pos * speed, &rs[i], &rc[i]);
	}

	for (int i = 0; i < d; i++)
		x[i] = embed.scale[token]
		     * embed.w[(long)(i / 4) * 4 * m.vocab + 4 * token + i % 4];

	for (int l = 0; l < m.layers; l++) {
		rmsnorm(xb, x, w_rms_att + l * d);
		matvec(q, &layer[l].q, xb);
		matvec(k, &layer[l].k, xb);
		matvec(v, &layer[l].v, xb);

		for (int i = 0; i < d; i += 2) {
			float s = rs[i % head_size / 2], c = rc[i % head_size / 2];
			float a = q[i], b = q[i + 1];
			q[i]     = a * c - b * s;
			q[i + 1] = a * s + b * c;
			if (i < kv_dim) {
				a = k[i]; b = k[i + 1];
				k[i]     = a * c - b * s;
				k[i + 1] = a * s + b * c;
			}
		}

		float *kl = kcache + (long)l * kv_dim * m.seq;
		float *vl = vcache + (long)l * kv_dim * m.seq;
		for (int i = 0; i < kv_dim; i++) {
			kl[i * m.seq + pos] = k[i];
			vl[i * m.seq + pos] = v[i];
		}

		for (int h = 0; h < m.heads; h++) {
			/* Several query heads share one key/value head. */
			long kv = (long)(h * m.kv_heads / m.heads) * head_size * m.seq;
			attend(xb + h * head_size, q + h * head_size,
			       kl + kv, vl + kv, pos + 1);
		}
		matvec(xb2, &layer[l].o, xb);
		for (int i = 0; i < d; i += 4) V(x + i) += V(xb2 + i);

		rmsnorm(xb, x, w_rms_ffn + l * d);
		matvec(h1, &layer[l].w1, xb);
		matvec(h2, &layer[l].w3, xb);
		for (int i = 0; i < m.hidden; i += 4) {
			v4 a = V(h1 + i);
			V(h1 + i) = a / (v4_exp(-a) + 1.0f) * V(h2 + i);
		}
		matvec(xb2, &layer[l].w2, h1);
		for (int i = 0; i < d; i += 4) V(x + i) += V(xb2 + i);
	}

	if (want_logits) {
		rmsnorm(x, x, w_rms_final);
		matvec(logits, &embed, x);
	}
}

/* ---- Choosing the next token ------------------------------------- */

static uint64_t seed;

static float random01(void)	/* xorshift64* */
{
	seed ^= seed >> 12; seed ^= seed << 25; seed ^= seed >> 27;
	return (float)((seed * 0x2545F4914F6CDD1DUL) >> 40) / 16777216.0f;
}

static int pick(int greedy)
{
	/* Tokens less than 5% as likely as the best one (ln 20 = 2.996 below
	 * it) are nonsense more often than surprises, so leave them out.  That
	 * also means exp() for a handful of tokens, not the whole vocabulary. */
	static int   id[256];
	static float weight[256];
	float best = max_of(logits, m.vocab), total = 0;
	float32x4_t floor = vdupq_n_f32(greedy ? best : best - 2.996f);
	int n = 0;
	for (int i = 0; i < m.vocab; i += 4) {
		uint32x4_t in = vcgeq_f32(vld1q_f32(logits + i), floor);
		if (!vmaxvq_u32(in)) continue;
		for (int j = i; j < i + 4; j++) {
			if (logits[j] < floor[0] || n == 256) continue;
			if (greedy) return j;
			id[n] = j;
			total += weight[n++] = exp1(logits[j] - best);
		}
	}
	if (n == 0) return TOK_EOS;	/* not a number: give up */
	float r = random01() * total;
	int i = 0;
	while (i < n - 1 && (r -= weight[i]) >= 0) i++;
	return id[i];
}

/* ---- Text to tokens and back ------------------------------------- */

/* The token spelled a+b, or -1. */
static int find_pair(int a, int b)
{
	int la = piece_len[a], lb = piece_len[b];
	for (int i = TOK_BYTE0 + 256; i < m.vocab; i++)
		if (piece_len[i] == la + lb
		 && !memcmp(piece[i], piece[a], la)
		 && !memcmp(piece[i] + la, piece[b], lb))
			return i;
	return -1;
}

/* Start from single characters (UTF-8, so up to 4 bytes; one the model has
 * no token for becomes its raw bytes) and keep joining the neighbours whose joined
 * token scores best.  join[i] caches the token for tok[i]+tok[i+1]. */
static int encode(const char *text, int *tok)
{
	static int join[PROMPT_MAX];
	int n = 0;
	tok[n++] = TOK_BOS;
	if (*text) tok[n++] = find_text(" ", 1);
	while (*text && n + 4 <= PROMPT_MAX) {
		int len = 1;
		while (len < 4 && (text[len] & 0xC0) == 0x80) len++;
		int t = find_text(text, len);
		if (t >= 0) tok[n++] = t;
		else for (int i = 0; i < len; i++)
			tok[n++] = TOK_BYTE0 + (unsigned char)text[i];
		text += len;
	}
	for (int i = 0; i + 1 < n; i++) join[i] = find_pair(tok[i], tok[i + 1]);

	for (;;) {
		int at = -1;
		for (int i = 0; i + 1 < n; i++)
			if (join[i] >= 0 && (at < 0
			 || piece_score[join[i]] > piece_score[join[at]]))
				at = i;
		if (at < 0) return n;
		tok[at] = join[at];
		n--;
		for (int i = at + 1; i < n; i++) {
			tok[i]  = tok[i + 1];
			join[i] = join[i + 1];
		}
		if (at > 0)     join[at - 1] = find_pair(tok[at - 1], tok[at]);
		if (at + 1 < n) join[at]     = find_pair(tok[at], tok[at + 1]);
	}
}

static int words, in_word;

static void show(int tok, int first)
{
	char byte;
	const char *s = piece[tok];
	int len = piece_len[tok];
	if (tok >= TOK_BYTE0 && tok < TOK_BYTE0 + 256) {
		byte = (char)(tok - TOK_BYTE0);
		s = &byte;
		len = 1;
	}
	if (first && len && *s == ' ') { s++; len--; }
	for (int i = 0; i < len; i++) {
		int space = s[i] == ' ' || s[i] == '\n';
		if (!space && !in_word) words++;
		in_word = !space;
	}
	fwrite(s, 1, (size_t)len, stdout);
	fflush(stdout);
}

/* ---- Main -------------------------------------------------------- */

static uint64_t now_us(void)
{
	struct timespec ts = { 0, 0 };
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000 + (uint64_t)ts.tv_nsec / 1000;
}

/* Does this token end a sentence? */
static int ends_sentence(int tok)
{
	int n = piece_len[tok];
	char c = n ? piece[tok][n - 1] : 0;
	return c == '.' || c == '!' || c == '?';
}

int main(int argc, char **argv, char **envp)
{
	static char prompt[PROMPT_MAX];
	static int  tok[PROMPT_MAX + 1];
	int greedy = 0, limit = 0, i = 1;
	uint64_t t0 = now_us();

	seed = t0;
	for (; i < argc && argv[i][0] == '-'; i++) {
		if (!strcmp(argv[i], "-g")) greedy = 1;
		else if (!strcmp(argv[i], "-n") && i + 1 < argc) limit = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-s") && i + 1 < argc) seed = (uint64_t)atol(argv[++i]);
		else {
			printf("usage: story [-g] [-n tokens] [-s seed] [first words...]\n");
			return 1;
		}
	}
	seed = (seed + 1) * 0x9E3779B97F4A7C15UL | 1;

	size_t len = 0;
	for (; i < argc; i++) {
		size_t w = strlen(argv[i]);
		if (len + w + 2 > sizeof(prompt)) die("too many first words");
		if (len) prompt[len++] = ' ';
		memcpy(prompt + len, argv[i], w);
		len += w;
	}

	has_sdot = (getauxval_from(envp, AT_HWCAP) & HWCAP_ASIMDDP) != 0;
	load_model();
	load_tokens();
	/* A model has a longest text.  Close to it, stop at a full stop. */
	int wrap_up = m.seq;
	if (limit <= 0 || limit > m.seq) {
		limit = m.seq;
		wrap_up = m.seq - 32;
	}

	int n = encode(prompt, tok);
	int cur = tok[0], pos = 0;
	uint64_t t1 = now_us();
	while (pos < limit) {
		int in_prompt = pos + 1 < n;
		forward(cur, pos, !in_prompt);
		cur = in_prompt ? tok[pos + 1] : pick(greedy);
		pos++;
		if (cur == TOK_BOS || cur == TOK_EOS) break;
		show(cur, pos == 1);
		if (!in_prompt && pos >= wrap_up && ends_sentence(cur)) break;
	}
	uint64_t us = now_us() - t1;
	if (us == 0) us = 1;
	unsigned wps = (unsigned)((uint64_t)words * 10000000 / us);
	unsigned tps = (unsigned)((uint64_t)pos * 10000000 / us);
	printf("\n\n[%d words in %u.%u s: %u.%u words/s, %u.%u tokens/s]\n", words,
	       (unsigned)(us / 1000000), (unsigned)(us / 100000 % 10),
	       wps / 10, wps % 10, tps / 10, tps % 10);
	return 0;
}
