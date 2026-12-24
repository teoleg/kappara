/*
 * cmd/model.h -- run a small language model that writes: used by story
 *
 * A Llama-2 style transformer: per layer, attention over all earlier tokens
 * and then a gated feed-forward network, each added to a running vector.
 *
 * The design goal is speed under an emulator without a JIT (the iPhone),
 * where the cost is per instruction, whatever the instruction does.  So the
 * weights are 1 byte each and the big multiplications use SDOT, which does
 * 16 multiply-adds at once; measured there, that is 11 times faster than
 * NEON floats (cmd/maths.h).  The rest works on 4 floats at a time through
 * GCC vector types.  The key/value cache is stored component by component,
 * [layer][head][component][position], so that attention walks along
 * positions and never sums across a vector.
 *
 * Everything is static: each program is one .c file that includes this.
 * It sets `prog` and has_sdot, loads a model, and calls run_layers().
 */
#ifndef CMD_MODEL_H
#define CMD_MODEL_H

#include "maths.h"

#define TOK_BOS		1	/* starts every story, and ends the last one */
#define TOK_EOS		2
#define TOK_BYTE0	3	/* tokens 3..258 are the raw bytes 0..255 */
#define PROMPT_MAX	256

/* ---- Model ------------------------------------------------------- */

struct header {
	char    magic[4];	/* "KKQ8": see tools/quantize-model.py */
	int32_t dim, hidden, layers, heads, kv_heads, vocab, seq;
};

struct layer { struct qmat q, k, v, o, w1, w2, w3; };

static struct header m;
static int head_size, kv_dim;

static struct layer *layer;
static const float  *w_rms_att, *w_rms_ffn, *w_rms_final;

/* Working memory. */
static float *x, *xb, *xb2, *h1, *h2, *q, *k, *v, *att;
static float *kcache, *vcache;

static const char **piece;		/* text of each token */
static int    *piece_len;
static float  *piece_score;

/* m is filled in: check it, and work out what follows from it. */
static void check_shape(void)
{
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
}

static void next_norms(void)
{
	long L = m.layers;
	w_rms_att   = next(4 * L * m.dim);
	w_rms_ffn   = next(4 * L * m.dim);
	w_rms_final = next(4L * m.dim);
}

static void next_layers(void)
{
	int d = m.dim, h = m.hidden;
	layer = need(m.layers * sizeof(*layer));
	for (int i = 0; i < m.layers; i++) {
		layer[i].q  = next_matrix(d, d);
		layer[i].k  = next_matrix(kv_dim, d);
		layer[i].v  = next_matrix(kv_dim, d);
		layer[i].o  = next_matrix(d, d);
		layer[i].w1 = next_matrix(h, d);
		layer[i].w2 = next_matrix(d, h);
		layer[i].w3 = next_matrix(h, d);
	}
}

/* Working memory for texts of up to m.seq tokens. */
static void need_memory(void)
{
	size_t f = sizeof(float), cache = (size_t)m.layers * kv_dim * m.seq * f;
	int d = m.dim, h = m.hidden;
	x = need(d * f); xb = need(d * f); xb2 = need(d * f);
	q = need(d * f); k = need(kv_dim * f); v = need(kv_dim * f);
	h1 = need(h * f); h2 = need(h * f);
	att = need(m.seq * f);
	in8 = need(d > h ? d : h);
	kcache = need_big(cache);
	vcache = need_big(cache);
}

/* The token spelled exactly s[0..len), or -1. */
static int find_text(const char *s, int len)
{
	for (int i = TOK_BYTE0 + 256; i < m.vocab; i++)
		if (piece_len[i] == len && !memcmp(piece[i], s, len)) return i;
	return -1;
}

static void load_tokens(const char *path)
{
	long size, at = 4;	/* skip the longest-token length */
	const char *file = map_file(path, &size);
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

/* Scale to unit root-mean-square, then by the learned weights. */
static void rmsnorm(float *out, const float *in, const float *w)
{
	v4 ss = v4_all(0);
	for (int i = 0; i < m.dim; i += 4) ss += V(in + i) * V(in + i);
	float s = 1.0f / __builtin_sqrtf(v4_sum(ss) / (float)m.dim + 1e-5f);
	for (int i = 0; i < m.dim; i += 4) V(out + i) = V(in + i) * V(w + i) * s;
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

/* Run the token whose embedding is in x[] through the layers, as the one at
 * position pos.  Leaves its state in x[], before the final rmsnorm. */
static void run_layers(int pos)
{
	int d = m.dim;
	float rs[head_size / 2], rc[head_size / 2];

	/* Position is encoded by rotating pairs of components, each pair at
	 * its own speed: 10000^(-i/head_size). */
	for (int i = 0; i < head_size / 2; i++) {
		float speed = exp1(-9.21034037f * (float)(2 * i) / (float)head_size);
		sincos1((double)pos * speed, &rs[i], &rc[i]);
	}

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

#endif /* CMD_MODEL_H */
