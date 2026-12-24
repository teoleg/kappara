/*
 * cmd/story.c -- write a short story with a tiny language model
 *
 *   story                      a random story
 *   story Tom had a red car    continue these words
 *   story -g ...               greedy: the same story every time
 *   story -n 50 -s 7 ...       at most 50 tokens, random seed 7
 *
 * The model is Andrej Karpathy's stories15M, a Llama-2 style transformer
 * with 15 million weights (see models/stories15m/README.md).  cmd/model.h
 * runs it; this file picks the words.
 */

#include <sys/auxv.h>
#include <time.h>

#include "model.h"

#define MODEL	"/usr/share/story/model.q8"
#define TOKENS	"/usr/share/story/tokens.bin"

/* ---- Model ------------------------------------------------------- */

static struct qmat embed;	/* also the output layer */
static float *logits;

static void load_model(void)
{
	open_model(MODEL);
	memcpy(&m, next(sizeof(m)), sizeof(m));
	check_shape();
	next_norms();
	embed = next_matrix(m.vocab, m.dim);
	next_layers();
	need_memory();
	logits = need(m.vocab * sizeof(float));
}

/* Run one token at position pos.  Leaves a score per token in logits[],
 * unless the caller has no use for them (inside the prompt). */
static void forward(int token, int pos, int want_logits)
{
	for (int i = 0; i < m.dim; i++)
		x[i] = embed.scale[token]
		     * embed.w[(long)(i / 4) * 4 * m.vocab + 4 * token + i % 4];
	run_layers(pos);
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

	prog = "story";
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
	load_tokens(TOKENS);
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
