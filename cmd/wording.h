/*
 * cmd/wording.h -- let the big model answer from what tellme found (ADR-0014)
 *
 * The model at /dev/model gets the question and notes: the part of the page around the
 * best paragraph, the other close paragraphs, and two texts from the source, with the
 * live values filled in (notes() in tellme.c).  It writes the answer itself, in two to
 * four sentences.
 *
 * It knows a lot about computers and next to nothing about kappara.  So:
 *
 *   - It never answers without notes.
 *   - It answers only when the notes hold the answer: when the search is sure of its
 *     text, or when the model, asked first, says that the notes answer the question.
 *     All its false answers were to questions that the notes did not answer.
 *   - Nothing it writes is shown unchecked.  Each sentence waits until it is complete,
 *     and one with a number, a name, an option or a quoted word that is in no note and
 *     not in the question ends the answer there.
 *
 * Otherwise tellme shows the text it found.
 *
 * There are no answers in here and no list of questions.
 *
 * Part of cmd/tellme.c, which has thinking(), value() and the rest.
 */
#ifndef CMD_WORDING_H
#define CMD_WORDING_H

#include <stddef.h>

#include "devmodel.h"
#include "rules.h"

#define BIG_ROOM	MODEL_ROOM	/* tokens: the notes, the question and the answer */
#define NOTES_MAX	5000		/* characters of the notes */
#define ANSWER_MOST	170		/* tokens of an answer */
#define ALONE_MOST	150		/* of the model alone: tellme -m */

enum {
	NOT_ASKED,	/* there is no model, or nothing to ask it about */
	ANSWERED,	/* all of its answer was shown */
	CUT,		/* the first part of it was */
	NOT_HELD,	/* it says that the notes do not answer the question */
	NOT_KNOWN,	/* it starts by saying that it does not know */
	NOT_WORDED,	/* its first sentence did not pass the check */
};

static int  big_state;		/* 0: not looked yet, 1: ready, -1: none */
static long big_stats[4];	/* tokens and ms: read, written */
static int  big_asked;		/* what the last question came to, for tellme -v */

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

/* ---- May this be shown? -------------------------------------------- */

static int is_wordy(int c)
{
	return c == '_' || c == '/' || (c >= '0' && c <= '9')
	    || ((c | 32) >= 'a' && (c | 32) <= 'z');
}

/* Is s[0..len) a word of the text, whatever its case? */
static int has_text(const char *text, const char *s, int len)
{
	for (const char *p = text; *p; p++) {
		if (p > text && is_wordy(p[-1])) continue;
		int i = 0;
		while (i < len && p[i] && ((p[i] | 32) == (s[i] | 32))) i++;
		if (i == len && !is_wordy(p[i])) return 1;
	}
	return 0;
}

/* For tellme -v: the sentence that was not shown, and the word in it that is in no note. */
static char stopped[240], stopped_at[40];

static int stops(const char *s, int len, const char *word, int n)
{
	if (len > (int)sizeof(stopped) - 1) len = (int)sizeof(stopped) - 1;
	if (n > (int)sizeof(stopped_at) - 1) n = (int)sizeof(stopped_at) - 1;
	memcpy(stopped, s, (size_t)len);
	stopped[len] = 0;
	memcpy(stopped_at, word, (size_t)n);
	stopped_at[n] = 0;
	return 0;
}

/* Does the sentence stay within the notes and the question?  A number, a name, an
 * option and a quoted word have to be in them. */
static int stays(const char *s, int len, const char *known)
{
	int quoted = 0, first = 1;
	for (int i = 0; i < len; ) {
		if (s[i] == '"' || s[i] == '`') quoted = !quoted;
		if (s[i] == '-' && i && s[i - 1] == ' ' && i + 1 < len && is_wordy(s[i + 1])) {
			char option[4] = { ' ', '-', s[i + 1], 0 };	/* as in ls -l */
			if (!strstr(known, option)) return stops(s, len, s + i, 2);
		}
		if (!is_wordy(s[i])) { i++; continue; }
		const char *w = s + i;
		int n = 0, name = 0, number = 0;
		while (i + n < len && is_wordy(w[n])) {
			if (w[n] >= '0' && w[n] <= '9') number = 1;
			if (w[n] == '_' || w[n] == '/' || (w[n] >= 'A' && w[n] <= 'Z' && (n || !first)))
				name = 1;
			n++;
		}
		i += n;
		first = 0;
		if ((name || number || quoted) && !has_text(known, w, n)) return stops(s, len, w, n);
	}
	return 1;
}

static int says_unknown(const char *s)
{
	static const char *const ways[] = { "do not know", "don't know", "does not mention",
		"does not provide", "does not say", "does not contain", "does not specify",
		"does not answer", "not specified", "not mentioned", "not provided",
		"no information", "do not mention", "do not provide", "do not say",
		"do not contain", "do not specify", "do not answer" };
	for (size_t i = 0; i < sizeof(ways) / sizeof(ways[0]); i++)
		if (strstr(s, ways[i])) return 1;
	return 0;
}

/* ---- Asking -------------------------------------------------------- */

/* What the model is asked, as tokens.  With room to spare: a long text must not end tellme. */
static int big_tokens[4 * BIG_ROOM];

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

/* Does a sentence end before the last of these letters, a space? */
static int ends_here(const char *s, int len)
{
	if (len < 4 || s[len - 1] != ' ') return 0;
	char c = s[len - 2];
	if (c != '.' && c != '!' && c != '?') return 0;
	if (s[len - 4] == '.') return 0;				/* e.g. */
	return s[len - 4] != ' ' || s[len - 3] < '0' || s[len - 3] > '9';	/* 1. of a list; "in C." ends one */
}

/* Is the token the word yes, whatever its case? */
static int is_yes(int token)
{
	const char *p = big_text + big_text_at[token];
	int k = (int)(big_text_at[token + 1] - big_text_at[token]);
	while (k && *p == ' ') { p++; k--; }
	return k == 3 && (p[0] | 32) == 'y' && (p[1] | 32) == 'e' && (p[2] | 32) == 's';
}

/* Ask the model first: do the notes answer the question?  One word, yes or no. */
static int big_holds(const char *ask)
{
	static char with[NOTES_MAX + 600];
	snprintf(with, sizeof(with), "%s\n\n%s", ask, holds_ask);
	int n = big_ask(holds_rules, with, big_tokens, 4 * BIG_ROOM);
	if (n >= BIG_ROOM) return 0;
	big_read_all(big_tokens, n);
	long start = now_ms();
	int yes = is_yes(big_next());
	big_stats[1] += now_ms() - start;
	return yes;
}

/* Let the model answer the question from the notes, if they hold the answer: sure says
 * that the search is sure of that.  Prints what may be shown of the answer. */
static int big_answer(const char *question, const char *notes, int sure)
{
	static char ask[NOTES_MAX + 800], known[NOTES_MAX + 400], out[2048];
	size_t q = strlen(question);
	const char *mark = q && question[q - 1] == '?' ? "" : "?";
	snprintf(ask, sizeof(ask), "Notes:\n%s\n\nQuestion: %s%s", notes, question, mark);
	snprintf(known, sizeof(known), "%s %s", notes, question);
	memset(big_stats, 0, sizeof(big_stats));
	stopped[0] = 0;
	if (!sure && !big_holds(ask)) return NOT_HELD;

	/* The question stands before the notes too, so that the model reads them with it in
	 * mind.  Tried on 50 questions: docs/BENCHMARK.md. */
	snprintf(ask, sizeof(ask), "Question: %s%s\n\nNotes:\n%s\n\nQuestion: %s%s",
	         question, mark, notes, question, mark);
	int n = big_ask(answer_rules, ask, big_tokens, 4 * BIG_ROOM);
	if (n > BIG_ROOM - ANSWER_MOST) return NOT_ASKED;
	big_read_all(big_tokens, n);

	int len = 0, done = 0, shown = 0, result = CUT;
	long start = now_ms();
	paper.pen = PEN_BOLD;
	for (int i = 0; ; i++) {
		int next = i < ANSWER_MOST ? big_next() : -1;
		if (next >= 0 && !big_ends(next)) {
			const char *p = big_text + big_text_at[next];
			int k = (int)(big_text_at[next + 1] - big_text_at[next]);
			for (; k > 0 && len < (int)sizeof(out) - 2; k--, p++) {
				char c = *p == '\n' ? ' ' : *p;
				if (c == ' ' && (len == done || out[len - 1] == ' ')) continue;
				if (c == '*' && len > done && out[len - 1] == '*') {	/* **bold** */
					len--;
					continue;
				}
				out[len++] = c;
				if (!ends_here(out + done, len - done)) continue;
				out[len] = 0;
				if (!shown && says_unknown(out + done)) { result = NOT_KNOWN; goto end; }
				if (!stays(out + done, len - done, known)) goto end;
				if (!shown++) thought();
				put(out + done, len - done);
				paper_flush();
				done = len;
			}
			if (!shown) thinking();
			big_read(&next, 1, n++);
			big_stats[2] = i + 1;
			continue;
		}
		/* The last sentence, unless the room ran out in the middle of it. */
		out[len] = 0;
		if (next < 0) break;
		if (len == done) {
			result = ANSWERED;
		} else if (!shown && says_unknown(out + done)) {
			result = NOT_KNOWN;
		} else if (stays(out + done, len - done, known)) {
			if (!shown++) thought();
			put(out + done, len - done);
			result = ANSWERED;
		}
		break;
	}
end:
	big_stats[3] = now_ms() - start;
	if (shown) put_char('\n');
	paper.pen = PEN_PLAIN;
	return shown ? result : result == NOT_KNOWN ? NOT_KNOWN : NOT_WORDED;
}

static void big_times(void)
{
	static const char *const came_to[] = { "", "the model answered",
		"the model answered, and a sentence did not pass the check",
		"the model says that the notes do not answer this",
		"the model says that it does not know",
		"the model's first sentence did not pass the check" };
	print("[read %ld tokens in %ld ms, wrote %ld in %ld ms]\n",
	       big_stats[0], big_stats[1], big_stats[2], big_stats[3]);
	if (big_asked) print("[%s]\n", came_to[big_asked]);
	if (stopped[0]) print("[not shown, since \"%s\" is in no note: %s]\n", stopped_at, stopped);
}

/* The model alone, from what it learned and without a text of kappara: whatever it says.
 * For the tests in docs/TELLME.md, and for a question that is not about kappara. */
static void big_alone(const char *question)
{
	int n = big_ask(alone_rules, question, big_tokens, 4 * BIG_ROOM), next;
	if (n > BIG_ROOM - ALONE_MOST) die("that is too long");
	memset(big_stats, 0, sizeof(big_stats));
	big_read_all(big_tokens, n);
	thought();
	long start = now_ms();
	for (big_stats[2] = 0; big_stats[2] < ALONE_MOST && !big_ends(next = big_next()); big_stats[2]++) {
		char copy[256];		/* the kernel does not read from the model */
		size_t k = big_text_at[next + 1] - big_text_at[next];
		if (k > sizeof(copy)) k = sizeof(copy);
		memcpy(copy, big_text + big_text_at[next], k);
		put(copy, (int)k);
		paper_flush();
		big_read(&next, 1, n++);
	}
	big_stats[3] = now_ms() - start;
	put_char('\n');
	big_asked = 0;
	big_times();
}

#endif /* CMD_WORDING_H */
