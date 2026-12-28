/*
 * cmd/wording.h -- what tellme asks the language model (ADR-0028, ADR-0029)
 *
 * Every question goes one way, and nothing but the model reads what the person typed.  The
 * model is asked twice:
 *
 *   1. For the words to search by.  It reads the question as it was typed and is asked for
 *      the one most important word; kept are the tokens that it finds most likely to begin
 *      that word, with its scores: big_likely().  Every piece of kappara's texts went the
 *      same way when kappara was built (cmd/manual.h), and tellme takes the pieces that
 *      share the most with the question: near() in tellme.c.  That is arithmetic.
 *   2. For the answer.  It reads these pieces, as its notes about kappara, and then the
 *      question, and answers: big_notes(), big_answer_pieces().  No step in between says
 *      whether the pieces are used, or which of them.
 *
 * Until ADR-0029 there was such a step: the model named the pieces that help, and answered
 * without any when it named none.  The owner had it switched off and nothing deleted, so
 * its code is at the end of this file: PICKING.
 *
 * All that it writes as an answer is shown as it comes.  Nothing here checks, cuts or
 * replaces a word of it, and there is no answer in here and no list of questions.  A wrong
 * answer is repaired in kappara's texts or in what the model is told (rules.h).
 *
 * Part of cmd/tellme.c, which has thinking(), value() and the rest.
 */
#ifndef CMD_WORDING_H
#define CMD_WORDING_H

#include <stddef.h>

#include "devmodel.h"
#include "manual.h"
#include "rules.h"

#define BIG_ROOM	MODEL_ROOM	/* tokens: the pieces, the question and the answer */
#define NEAREST		6		/* pieces that the model gets for a question */
#define EXCERPT_MAX	3200		/* characters of a piece as the model reads it */
#define ANSWER_MOST	170		/* tokens of an answer */
#define ALONE_MOST	150		/* of the model alone: tellme -m */
#define PICKING		0		/* the model first says which pieces help: switched off */
#define CHOICE_MOST	32		/* tokens of that */

enum {
	NOT_ASKED,	/* there is no model, or it wrote nothing */
	ANSWERED,	/* it answered, with pieces of kappara's texts */
	LEARNED,	/* it answered without: this kappara has no index of its texts */
};

static int  big_state;		/* 0: not looked yet, 1: ready, -1: none */
static long big_stats[4];	/* tokens and ms: read, written */
static int  big_asked;		/* what the last question came to, for tellme -v */
static char big_chose[80];	/* what the model wrote when it was asked which pieces help */

/* Is there a model, and can this CPU run it? */
static int big_start(void)
{
	if (big_state) return big_state > 0;
	big_state = -1;
	const struct big_file *f = big_from_kernel();
	if (!f) return 0;
	thinking();
	long before = free_kb();
	big_open(f, BIG_ROOM);
	own_kb += before - free_kb();
	if (!big_helpers((int)number("/proc/cpuload", "cores online:"))) return 0;
	big_state = 1;
	return 1;
}

/* ---- Reading and writing ------------------------------------------- */

/* What the model is asked, as tokens.  With room for the longest text that tellme can make,
 * a token for every letter: a long text must not end tellme. */
#define BIG_TOKENS	(NEAREST * EXCERPT_MAX + 4096)
static int big_tokens[BIG_TOKENS];

/* Read the tokens.  What was read before and is the same is still there. */
static void big_read_all(const int *token, int n)
{
	static int before[BIG_ROOM], n_before;
	int at = 0;
	while (at < n_before && at < n - 1 && before[at] == token[at]) at++;
	long start = now_ms();
	big_stats[0] += n - at;
	while (at < n) {
		int k = n - at >= BIG_BATCH ? BIG_BATCH : 1;
		big_read(token + at, k, at);
		at += k;
		thinking();
	}
	memcpy(before, token, (size_t)n * sizeof(*token));
	n_before = n;
	big_stats[1] += now_ms() - start;
}

/* The model has written a token: it reads it, at this place. */
static void big_write(int token, int at)
{
	big_read(&token, 1, at);
	big_stats[2]++;
}

/* The words that are complete go to the terminal.  The last one may still grow. */
static void show_words(void)
{
	paper_set(PEN_PLAIN);
	fflush(stdout);
}

/* The model writes its answer after the n tokens that it has read, and every letter is shown
 * as it comes.  Returns how many letters that were. */
static int big_writes(int n)
{
	int shown = 0, space = 1;
	long start = now_ms();
	paper.pen = PEN_BOLD;
	for (int i = 0; i < ANSWER_MOST; i++) {
		int next = big_next();
		if (big_ends(next)) break;
		const char *p = big_text + big_text_at[next];
		for (int k = (int)(big_text_at[next + 1] - big_text_at[next]); k > 0; k--, p++) {
			char c = *p == '\n' ? ' ' : *p;		/* the terminal breaks the lines */
			if (c == ' ' && space) continue;
			space = c == ' ';
			if (!shown++) thought();
			put_char(c);
		}
		if (shown) show_words();
		else thinking();
		big_write(next, n + i);
	}
	thought();
	if (shown) put_char('\n');
	paper.pen = PEN_PLAIN;
	big_stats[3] += now_ms() - start;
	return shown;
}

/* ---- 1. The words to search by ------------------------------------- */

/* The tokens that the model finds most likely to begin the one word to search by, the most
 * likely first, with its scores.  `ask` is what it is asked: question_words or passage_words
 * of rules.h, filled in.  0 when that is too long for it to read. */
static int big_likely(const char *ask, int32_t *token, float *score)
{
	int n = index_tokens(ask, big_tokens, BIG_TOKENS);
	if (n > BIG_ROOM) return 0;
	big_read_all(big_tokens, n);
	big_top(big_n - 1, token, score, MODEL_LIKELY);
	return 1;
}

/* ---- 2. The answer ------------------------------------------------- */

/* What the model reads for an answer: what it is told, the pieces, each with its number and
 * where it is from, and the question. */
static int big_ready;		/* tokens up to there */

/* Add what the model shall do, and the end of the turn as big_ask() writes it.  Returns the
 * number of tokens of all of it. */
static int big_tail(const char *tail)
{
	int n = big_encode(tail, big_tokens, big_ready, BIG_TOKENS - 8);
	big_tokens[n++] = TOK_END;
	n = big_encode("\n", big_tokens, n, BIG_TOKENS - 4);
	big_tokens[n++] = TOK_TURN;
	return big_encode("model\n", big_tokens, n, BIG_TOKENS);
}

/* Make the tokens: what the model is told, these pieces as its notes, and the question in a
 * turn of its own.  excerpt[0] is the nearest piece and comes last, right before the question:
 * the model holds on to what it read last.  The farthest piece is left out as long as there
 * is no room for all of it and the answer.  Returns how many pieces the model gets. */
static int big_notes(char (*excerpt)[EXCERPT_MAX], int have, const char *question)
{
	static char asked[400];
	big_tokens[0] = TOK_BOS;
	big_tokens[1] = TOK_TURN;
	int rules = big_encode("system\n", big_tokens, 2, BIG_TOKENS - 600);
	rules = big_encode(tellme_rules, big_tokens, rules, BIG_TOKENS - 600);
	snprintf(asked, sizeof(asked), "user\n%s", question);
	for (;; have--) {
		int n = rules;
		for (int k = have; k-- > 0; )
			n = big_encode(excerpt[k], big_tokens, n, BIG_TOKENS - 600);
		big_tokens[n++] = TOK_END;
		n = big_encode("\n", big_tokens, n, BIG_TOKENS - 590);
		big_tokens[n++] = TOK_TURN;
		big_ready = big_encode(asked, big_tokens, n, BIG_TOKENS - 300);
		if (!have || big_tail("") <= BIG_ROOM - ANSWER_MOST) return have;
	}
}

/* The model reads all of that and answers. */
static int big_answer_pieces(void)
{
	int n = big_tail(PICKING ? answer_words : "");
	big_read_all(big_tokens, n);
	return big_writes(n) ? ANSWERED : NOT_ASKED;
}

/* ---- Switched off by ADR-0029: PICKING ----------------------------- */

/* Make the tokens for these pieces, the nearest first, and the question.  After that comes
 * one of two things to do, choose_words or answer_words.  Up to there the two are the same
 * tokens, so what the model read for the first is still there for the second.  The farthest
 * piece is left out as long as there is no room for all of it and the answer.  Returns how
 * many pieces the model gets. */
static int big_show(char (*excerpt)[EXCERPT_MAX], int have, const char *question)
{
	static char asked[400];
	int end[NEAREST + 1];
	end[0] = big_ask(who_rules, NULL, big_tokens, BIG_TOKENS - 600);
	end[0] = big_encode(excerpts_words, big_tokens, end[0], BIG_TOKENS - 600);
	for (int k = 0; k < have; k++)
		end[k + 1] = big_encode(excerpt[k], big_tokens, end[k], BIG_TOKENS - 600);
	int n = snprintf(asked, sizeof(asked) - 2, asked_words, question);
	memcpy(asked + (n < (int)sizeof(asked) - 3 ? n : (int)sizeof(asked) - 3), "\n\n", 3);
	for (; have > 0; have--) {
		big_ready = big_encode(asked, big_tokens, end[have], BIG_TOKENS - 300);
		if (big_tail(answer_words) <= BIG_ROOM - ANSWER_MOST
		 && big_tail(choose_words) <= BIG_ROOM - CHOICE_MOST) break;
	}
	return have;
}

/* Ask the model which of the `shown` pieces help to answer the question.  It writes their
 * numbers.  Of what it writes, a token counts that is one digit from 1 to `shown`, and
 * nothing else: no word of it is read (ADR-0028, point 7).  Sets named[k] for piece k,
 * counted from 1, and returns how many pieces it named. */
static int big_choose(int shown, int *named)
{
	int n = big_tail(choose_words), count = 0, len = 0;
	big_read_all(big_tokens, n);
	long start = now_ms();
	for (int i = 0; i < CHOICE_MOST; i++) {
		int next = big_next();
		if (big_ends(next)) break;
		const char *p = big_text + big_text_at[next];
		int k = (int)(big_text_at[next + 1] - big_text_at[next]);
		int number = k == 1 ? *p - '0' : 0;
		if (number >= 1 && number <= shown && !named[number]) {
			named[number] = 1;
			count++;
		}
		for (; k > 0 && len < (int)sizeof(big_chose) - 1; k--, p++)
			big_chose[len++] = *p == '\n' ? ' ' : *p;	/* for tellme -v */
		thinking();
		big_write(next, n + i);
	}
	big_chose[len] = 0;
	big_stats[3] += now_ms() - start;
	return count;
}

/* The model answers from what it learned when it was trained, without a text of kappara. */
static int big_answer_learned(const char *question)
{
	static char asked[400];
	snprintf(asked, sizeof(asked), asked_words, question);
	int n = big_ask(no_notes_rules, asked, big_tokens, BIG_TOKENS);
	if (n > BIG_ROOM - ANSWER_MOST) return NOT_ASKED;
	big_read_all(big_tokens, n);
	return big_writes(n) ? LEARNED : NOT_ASKED;
}

/* ---- What it took --------------------------------------------------- */

static void big_times(void)
{
	static const char *const came_to[] = { "", "the model answered, with kappara's texts",
		"the model answered from what it learned, without kappara's texts" };
	print("[read %ld tokens in %ld ms, wrote %ld in %ld ms]\n",
	       big_stats[0], big_stats[1], big_stats[2], big_stats[3]);
	if (big_asked) print("[%s]\n", came_to[big_asked]);
}

/* The model alone, from what it learned and without a text of kappara: whatever it says.
 * For the tests in docs/TELLME.md, and for a question that is not about kappara. */
static void big_alone(const char *question)
{
	int n = big_ask(alone_rules, question, big_tokens, BIG_TOKENS), next;
	if (n > BIG_ROOM - ALONE_MOST) die("that is too long");
	memset(big_stats, 0, sizeof(big_stats));
	big_read_all(big_tokens, n);
	thought();
	long start = now_ms();
	for (int i = 0; i < ALONE_MOST && !big_ends(next = big_next()); i++) {
		char copy[256];		/* the kernel does not read from the model */
		size_t k = big_text_at[next + 1] - big_text_at[next];
		if (k > sizeof(copy)) k = sizeof(copy);
		memcpy(copy, big_text + big_text_at[next], k);
		put(copy, (int)k);
		paper_flush();
		big_write(next, n + i);
	}
	big_stats[3] = now_ms() - start;
	put_char('\n');
	big_asked = 0;
	big_times();
}

#endif /* CMD_WORDING_H */
