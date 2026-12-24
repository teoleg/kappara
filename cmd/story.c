/*
 * cmd/story.c -- write a short story with a tiny language model
 *
 *   story                      a random story
 *   story Tom had a red car    continue these words
 *   story -g ...               greedy: the same story every time
 *   story -n 50 -s 7 ...       at most 50 tokens, random seed 7
 *
 * The model is Andrej Karpathy's stories260K, a Llama-2 style transformer
 * with 260 thousand weights (see models/story260k/README.md).  The maths is
 * the usual one: per layer, attention over all earlier tokens and then a
 * gated feed-forward network, each added to a running vector.
 *
 * Everything works on 4 floats at a time through GCC vector types, which
 * become NEON instructions.  That matters most where kappara is emulated
 * without a JIT (the iPhone): the cost there is per instruction, so doing 4
 * floats in one is close to 4 times faster.  The key/value cache is stored
 * component by component, [layer][head][component][position], so that
 * attention walks along positions and never sums across a vector.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MODEL	"/usr/share/story/model.bin"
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
	int32_t dim, hidden, layers, heads, kv_heads, vocab, seq;
};

static struct header m;
static int head_size, kv_dim;

/* Weights: all inside one block, in file order. */
static const float *w_embed, *w_rms_att, *w_q, *w_k, *w_v, *w_o;
static const float *w_rms_ffn, *w_1, *w_2, *w_3, *w_rms_final;

/* Working memory. */
static float *x, *xb, *xb2, *h1, *h2, *q, *k, *v, *att, *logits;
static float *kcache, *vcache;

static char  **piece;		/* text of each token */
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

static void *read_all(const char *path, long *size)
{
	FILE *f = fopen(path, "rb");
	if (!f || fseek(f, 0, SEEK_END) < 0) die("cannot open the model");
	*size = ftell(f);
	fseek(f, 0, SEEK_SET);
	char *buf = need((size_t)*size);
	long got = 0;
	while (got < *size) {
		size_t n = fread(buf + got, 1, (size_t)(*size - got), f);
		if (n == 0) die("cannot read the model");
		got += (long)n;
	}
	fclose(f);
	return buf;
}

static void load_model(void)
{
	long size;
	char *file = read_all(MODEL, &size);
	if (size < (long)sizeof(m)) die("model file is too short");
	memcpy(&m, file, sizeof(m));
	if (m.dim <= 0 || m.hidden <= 0 || m.layers <= 0 || m.heads <= 0
	 || m.kv_heads <= 0 || m.vocab <= TOK_BYTE0 + 255 || m.seq <= 0
	 || m.dim > 4096 || m.hidden > 16384 || m.layers > 64
	 || m.vocab > 65536 || m.seq > 4096
	 || m.dim % m.heads || m.heads % m.kv_heads
	 || m.dim % 4 || m.hidden % 4 || m.vocab % 4 || m.seq % 4
	 || (m.dim / m.heads) % 2)
		die("unsupported model shape");
	head_size = m.dim / m.heads;
	kv_dim    = head_size * m.kv_heads;

	long L = m.layers, d = m.dim, h = m.hidden;
	const float *p = (const float *)(file + sizeof(m));
	const float *p0 = p;
	w_embed     = p; p += m.vocab * d;
	w_rms_att   = p; p += L * d;
	w_q         = p; p += L * d * d;
	w_k         = p; p += L * d * kv_dim;
	w_v         = p; p += L * d * kv_dim;
	w_o         = p; p += L * d * d;
	w_rms_ffn   = p; p += L * d;
	w_1         = p; p += L * d * h;
	w_2         = p; p += L * d * h;
	w_3         = p; p += L * d * h;
	w_rms_final = p; p += d;
	/* The output layer shares the embedding table.  Precomputed rotation
	 * tables follow in the file; we compute our own. */
	if (size - (long)sizeof(m) < (long)((p - p0) * 4))
		die("model file is too short");

	size_t f = sizeof(float);
	x = need(d * f); xb = need(d * f); xb2 = need(d * f);
	q = need(d * f); k = need(kv_dim * f); v = need(kv_dim * f);
	h1 = need(h * f); h2 = need(h * f);
	att = need(m.seq * f); logits = need(m.vocab * f);
	kcache = need(L * kv_dim * m.seq * f);
	vcache = need(L * kv_dim * m.seq * f);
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
	char *file = read_all(TOKENS, &size);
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

/* out[rows] = w[rows][cols] * in[cols].  Nearly all the time goes here.
 * Four rows at once share each load of `in`. */
static void matvec(float *restrict out, const float *restrict w,
		   const float *restrict in, int rows, int cols)
{
	for (int r = 0; r < rows; r += 4, w += 4 * cols) {
		const float *a = w, *b = w + cols;
		const float *c = b + cols, *d = c + cols;
		v4 sa = v4_all(0), sb = sa, sc = sa, sd = sa;
		for (int j = 0; j < cols; j += 4) {
			v4 xj = V(in + j);
			sa += V(a + j) * xj;
			sb += V(b + j) * xj;
			sc += V(c + j) * xj;
			sd += V(d + j) * xj;
		}
		out[r]     = v4_sum(sa);
		out[r + 1] = v4_sum(sb);
		out[r + 2] = v4_sum(sc);
		out[r + 3] = v4_sum(sd);
	}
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
 * 4 long, so the last vector may run past n; those lanes are pushed to a
 * score so low that they weigh nothing. */
static void softmax(float *a, int n)
{
	float max = a[0];
	for (int i = 1; i < n; i++) if (a[i] > max) max = a[i];
	int n4 = (n + 3) & ~3;
	for (int i = n; i < n4; i++) a[i] = max - 1000.0f;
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

	memcpy(x, w_embed + (long)token * d, d * sizeof(float));

	for (int l = 0; l < m.layers; l++) {
		rmsnorm(xb, x, w_rms_att + l * d);
		matvec(q, w_q + l * d * d,      xb, d,      d);
		matvec(k, w_k + l * d * kv_dim, xb, kv_dim, d);
		matvec(v, w_v + l * d * kv_dim, xb, kv_dim, d);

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
		matvec(xb2, w_o + l * d * d, xb, d, d);
		for (int i = 0; i < d; i += 4) V(x + i) += V(xb2 + i);

		rmsnorm(xb, x, w_rms_ffn + l * d);
		matvec(h1, w_1 + l * d * m.hidden, xb, m.hidden, d);
		matvec(h2, w_3 + l * d * m.hidden, xb, m.hidden, d);
		for (int i = 0; i < m.hidden; i += 4) {
			v4 a = V(h1 + i);
			V(h1 + i) = a / (v4_exp(-a) + 1.0f) * V(h2 + i);
		}
		matvec(xb2, w_2 + l * d * m.hidden, h1, d, m.hidden);
		for (int i = 0; i < d; i += 4) V(x + i) += V(xb2 + i);
	}

	if (want_logits) {
		rmsnorm(x, x, w_rms_final);
		matvec(logits, w_embed, x, m.vocab, d);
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
	int best = 0;
	for (int i = 1; i < m.vocab; i++)
		if (logits[i] > logits[best]) best = i;
	if (greedy) return best;

	/* Tokens less than 5% as likely as the best one are nonsense more
	 * often than surprises, so leave them out. */
	softmax(logits, m.vocab);
	float floor = logits[best] * 0.05f, total = 0;
	for (int i = 0; i < m.vocab; i++)
		if (logits[i] >= floor) total += logits[i];
	float r = random01() * total;
	for (int i = 0; i < m.vocab; i++) {
		if (logits[i] < floor) continue;
		r -= logits[i];
		if (r < 0) return i;
	}
	return best;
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

int main(int argc, char **argv)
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

	load_model();
	load_tokens();
	if (limit <= 0 || limit > m.seq) limit = m.seq;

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
