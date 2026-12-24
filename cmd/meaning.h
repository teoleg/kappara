/*
 * cmd/meaning.h -- turn a text into a direction that stands for its meaning
 *
 * The model is all-MiniLM-L6-v2 (models/minilm): a transformer that reads a
 * whole text at once and gives a list of 384 numbers.  Others trained it on a
 * billion pairs of English sentences, so that texts which mean the same point
 * in the same direction, whatever their words.  It knows nothing about kappara
 * and cannot write.
 *
 * Unlike the story model it lets every token look at all the others, adds a
 * learned shift after each matrix, and normalizes after each step.
 *
 * tools/index-manual.c runs this same code when kappara is built.
 */
#ifndef CMD_MEANING_H
#define CMD_MEANING_H

#include "maths.h"

#define MEANING_DIM	384
#define MEANING_TOKENS	128	/* longer texts are cut off */

struct meaning_header {
	char    magic[4];	/* "KKM1": see tools/convert-minilm.py */
	int32_t dim, hidden, layers, heads, vocab, positions, text_bytes;
};

struct step { const float *shift; struct qmat mat; };
struct meaning_layer {
	const float *att_norm, *ffn_norm;	/* dim scales, then dim shifts */
	struct step q, k, v, o, w1, w2;
};

static struct meaning_header mh;
static struct meaning_layer *mlayer;
static const float  *m_place, *m_norm, *m_escale;
static const int8_t *m_embed;
static const char  **m_token;		/* in the order of strcmp() */
static const uint16_t *m_rank;		/* smaller for more common words */
static int m_cls, m_sep, m_unk;
static float *m_state, *m_q, *m_k, *m_v, *m_mix, *m_wide;	/* one row a token */

/* Called often while it works, if set. */
static void (*meaning_tick)(void);

static struct step next_step(int rows, int cols)
{
	struct step s;
	s.shift = next(4L * rows);
	s.mat   = next_matrix(rows, cols);
	return s;
}

/* The token spelled exactly s[0..len), or -1. */
static int find_token(const char *s, int len)
{
	int lo = 0, hi = mh.vocab - 1;
	while (lo <= hi) {
		int mid = (lo + hi) / 2, c = strncmp(m_token[mid], s, (size_t)len);
		if (!c) c = m_token[mid][len] != 0;
		if (!c) return mid;
		if (c < 0) lo = mid + 1; else hi = mid - 1;
	}
	return -1;
}

static void meaning_load(const char *path)
{
	open_model(path);
	memcpy(&mh, next(sizeof(mh)), sizeof(mh));
	if (memcmp(mh.magic, "KKM1", 4) || mh.dim != MEANING_DIM
	 || mh.hidden <= 0 || mh.hidden > 8192 || mh.hidden % 4
	 || mh.layers <= 0 || mh.layers > 64 || mh.vocab <= 0 || mh.vocab > 65536
	 || mh.heads <= 0 || mh.dim % mh.heads || mh.dim / mh.heads % 4
	 || mh.positions != MEANING_TOKENS || mh.text_bytes <= 0)
		die("not a model of meaning");
	int d = mh.dim, h = mh.hidden;
	m_place = next(4L * mh.positions * d);
	m_norm  = next(8L * d);
	mlayer  = need((size_t)mh.layers * sizeof(*mlayer));
	for (int i = 0; i < mh.layers; i++) {
		struct meaning_layer *l = &mlayer[i];
		l->att_norm = next(8L * d);
		l->ffn_norm = next(8L * d);
		l->q  = next_step(d, d);
		l->k  = next_step(d, d);
		l->v  = next_step(d, d);
		l->o  = next_step(d, d);
		l->w1 = next_step(h, d);
		l->w2 = next_step(d, h);
	}
	m_escale = next(4L * mh.vocab);
	m_embed  = next((long)mh.vocab * d);
	m_rank   = next(2L * mh.vocab);
	const char *text = next(mh.text_bytes), *end = text + mh.text_bytes;
	if (end[-1]) die("the model is damaged");
	m_token = need((size_t)mh.vocab * sizeof(*m_token));
	for (int i = 0; i < mh.vocab; i++) {
		if (text >= end) die("the model is damaged");
		m_token[i] = text;
		text += strlen(text) + 1;
	}
	m_cls = find_token("[CLS]", 5);
	m_sep = find_token("[SEP]", 5);
	m_unk = find_token("[UNK]", 5);
	if (m_cls < 0 || m_sep < 0 || m_unk < 0) die("the model is damaged");

	size_t row = MEANING_TOKENS * (size_t)d * sizeof(float);
	m_state = need_big(row);
	m_q = need_big(row); m_k = need_big(row); m_v = need_big(row);
	m_mix  = need((size_t)d * sizeof(float));
	m_wide = need((size_t)h * sizeof(float));
	in8    = need((size_t)(d > h ? d : h));
}

/* Split into tokens: words and single signs, and a word that is no token into
 * the longest ones that fit, written "##like" after the first. */
static int meaning_tokens(const char *s, int len, int *tok)
{
	int n = 0;
	tok[n++] = m_cls;
	for (int i = 0; i < len && n < MEANING_TOKENS - 1; ) {
		char w[2 + 48] = "##";
		int l = 0, first = n;
		while (i < len && l < 48) {
			char c = s[i];
			if (c >= 'A' && c <= 'Z') c = (char)(c + 'a' - 'A');
			if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) break;
			w[2 + l++] = c;
			i++;
		}
		if (!l) {
			char c = s[i++];
			if (c <= ' ' || c > '~') continue;
			int t = find_token(&c, 1);
			tok[n++] = t < 0 ? m_unk : t;
			continue;
		}
		for (int at = 0; at < l && n < MEANING_TOKENS - 1; ) {
			int end = l, t = -1;
			char keep[2] = { w[at], w[at + 1] };
			if (at) w[at] = w[at + 1] = '#';
			for (; end > at && t < 0; end--)
				t = at ? find_token(w + at, end - at + 2)
				       : find_token(w + 2, end);
			w[at] = keep[0]; w[at + 1] = keep[1];
			if (t < 0) { n = first; tok[n++] = m_unk; break; }
			tok[n++] = t;
			at = end + 1;
		}
	}
	tok[n++] = m_sep;
	return n;
}

static void layernorm(float *a, const float *w)
{
	int d = mh.dim;
	v4 sum = v4_all(0), ss = v4_all(0);
	for (int i = 0; i < d; i += 4) sum += V(a + i);
	v4 mean = v4_all(v4_sum(sum) / (float)d);
	for (int i = 0; i < d; i += 4) {
		v4 e = V(a + i) - mean;
		ss += e * e;
	}
	float s = 1.0f / __builtin_sqrtf(v4_sum(ss) / (float)d + 1e-12f);
	for (int i = 0; i < d; i += 4)
		V(a + i) = (V(a + i) - mean) * s * V(w + i) + V(w + d + i);
}

static void run_step(float *out, const struct step *s, const float *in)
{
	matvec(out, &s->mat, in);
	for (int i = 0; i < s->mat.rows; i += 4) V(out + i) += V(s->shift + i);
}

/* a * P(a), with P the normal distribution: Abramowitz and Stegun 7.1.26. */
static inline v4 gelu(v4 a)
{
	const v4 one = v4_all(1);
	i4 below = a < v4_all(0);
	v4 b = (v4)((i4)a & 0x7fffffff) * 0.70710678f;
	v4 t = one / (one + b * 0.3275911f);
	v4 p = t * (0.254829592f + t * (-0.284496736f + t * (1.421413741f
	     + t * (-1.453152027f + t * 1.061405429f))));
	v4 half = p * v4_exp(-b * b) * 0.5f;	/* the part beyond |a| */
	return a * (v4)(((i4)half & below) | ((i4)(one - half) & ~below));
}

/* The meaning of s[0..len): out[MEANING_DIM], of length 1. */
static void meaning(float *out, const char *s, int len)
{
	static int tok[MEANING_TOKENS];
	static float att[MEANING_TOKENS];
	int n = meaning_tokens(s, len, tok), d = mh.dim, size = d / mh.heads;
	float scale = 1.0f / __builtin_sqrtf((float)size);

	for (int t = 0; t < n; t++) {
		float *x = m_state + t * d;
		const int8_t *e = m_embed + (long)tok[t] * d;
		for (int i = 0; i < d; i++)
			x[i] = (float)e[i] * m_escale[tok[t]] + m_place[t * d + i];
		layernorm(x, m_norm);
	}
	for (int l = 0; l < mh.layers; l++) {
		const struct meaning_layer *y = &mlayer[l];
		for (int t = 0; t < n; t++) {
			run_step(m_q + t * d, &y->q, m_state + t * d);
			run_step(m_k + t * d, &y->k, m_state + t * d);
			run_step(m_v + t * d, &y->v, m_state + t * d);
			if (meaning_tick) meaning_tick();
		}
		for (int t = 0; t < n; t++) {
			float *x = m_state + t * d;
			memset(m_mix, 0, (size_t)d * sizeof(float));
			for (int h = 0; h < d; h += size) {
				const float *q = m_q + t * d + h;
				for (int u = 0; u < n; u++) {
					const float *k = m_k + u * d + h;
					v4 dot = v4_all(0);
					for (int i = 0; i < size; i += 4)
						dot += V(q + i) * V(k + i);
					att[u] = v4_sum(dot) * scale;
				}
				softmax(att, n);
				for (int u = 0; u < n; u++) {
					const float *v = m_v + u * d + h;
					for (int i = 0; i < size; i += 4)
						V(m_mix + h + i) += V(v + i) * att[u];
				}
			}
			run_step(out, &y->o, m_mix);
			for (int i = 0; i < d; i += 4) V(x + i) += V(out + i);
			layernorm(x, y->att_norm);

			run_step(m_wide, &y->w1, x);
			for (int i = 0; i < mh.hidden; i += 4)
				V(m_wide + i) = gelu(V(m_wide + i));
			run_step(out, &y->w2, m_wide);
			for (int i = 0; i < d; i += 4) V(x + i) += V(out + i);
			layernorm(x, y->ffn_norm);
			if (meaning_tick) meaning_tick();
		}
	}
	memset(out, 0, (size_t)d * sizeof(float));
	for (int t = 0; t < n; t++)
		for (int i = 0; i < d; i += 4) V(out + i) += V(m_state + t * d + i);
	v4 ss = v4_all(0);
	for (int i = 0; i < d; i += 4) ss += V(out + i) * V(out + i);
	float one = 1.0f / __builtin_sqrtf(v4_sum(ss) + 1e-12f);
	for (int i = 0; i < d; i += 4) V(out + i) *= one;
}

#endif /* CMD_MEANING_H */
