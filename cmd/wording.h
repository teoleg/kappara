/*
 * cmd/wording.h -- let the big model answer a question (ADR-0014, ADR-0027)
 *
 * The language model gets the question and notes: the part of the page around the
 * best paragraph, the other close paragraphs, and two texts from the source, with the
 * live values filled in (make_notes() in tellme.c).  It writes the answer itself, in two
 * to four sentences, once for every question, and all that it writes is shown.
 *
 * It knows a lot about computers and next to nothing about kappara.  So:
 *
 *   - For everything about kappara it is told to use the notes, and to copy commands,
 *     keys, file names and numbers from them exactly (rules.h).
 *   - When the search found nothing near the question it gets no notes and answers from
 *     what it learned.  tellme says so under the answer.
 *   - A wrong answer about kappara is repaired in the manual: the page gets the sentence
 *     that was missing.  Nothing here cuts an answer.  Until ADR-0027 a sentence with a
 *     number, a name, an option or a quoted word that is in no note ended the answer;
 *     of the seven sentences that this stopped in 105 answers, six were true.  tellme -v
 *     still remarks on the first such sentence.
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
	NOT_ASKED,	/* there is no model, or it wrote nothing */
	ANSWERED,	/* it answered, with the notes */
	LEARNED,	/* it answered from what it learned: the search found nothing near */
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

/* ---- A remark for tellme -v ---------------------------------------- */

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

/* For tellme -v: the first sentence of the answer with a word that is in no note, and that
 * word.  The answer is shown whole all the same. */
static char doubted[240], doubted_at[40];

static int doubts(const char *s, int len, const char *word, int n)
{
	if (len > (int)sizeof(doubted) - 1) len = (int)sizeof(doubted) - 1;
	if (n > (int)sizeof(doubted_at) - 1) n = (int)sizeof(doubted_at) - 1;
	memcpy(doubted, s, (size_t)len);
	doubted[len] = 0;
	memcpy(doubted_at, word, (size_t)n);
	doubted_at[n] = 0;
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
			if (!strstr(known, option)) return doubts(s, len, s + i, 2);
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
		if ((name || number || quoted) && !has_text(known, w, n)) return doubts(s, len, w, n);
	}
	return 1;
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

/* Let the model answer the question: with the notes when the search found something near,
 * and from what it learned when the notes are empty.  Prints the answer as it comes, sentence
 * by sentence, all of it.  Returns ANSWERED or LEARNED, and NOT_ASKED when nothing was shown. */
static int big_answer(const char *question, const char *notes)
{
	static char ask[NOTES_MAX + 800], known[NOTES_MAX + 400], out[2048];
	size_t q = strlen(question);
	const char *mark = q && question[q - 1] == '?' ? "" : "?";
	snprintf(known, sizeof(known), "%s %s", notes, question);
	memset(big_stats, 0, sizeof(big_stats));
	doubted[0] = 0;

	/* The question stands before the notes too, so that the model reads them with it in
	 * mind.  Tried on 50 questions: docs/BENCHMARK.md. */
	if (notes[0])
		snprintf(ask, sizeof(ask), "Question: %s%s\n\n"
		         "Excerpts from kappara's manual and source:\n%s\n\nQuestion: %s%s",
		         question, mark, notes, question, mark);
	else
		snprintf(ask, sizeof(ask), "%s%s", question, mark);
	int n = big_ask(notes[0] ? answer_rules : no_notes_rules, ask, big_tokens, 4 * BIG_ROOM);
	if (n > BIG_ROOM - ANSWER_MOST) return NOT_ASKED;
	big_read_all(big_tokens, n);

	int len = 0, done = 0, shown = 0;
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
				if (notes[0] && !doubted[0]) stays(out + done, len - done, known);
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
		/* The last sentence, also when the room ran out in the middle of it. */
		out[len] = 0;
		if (len > done) {
			if (notes[0] && !doubted[0]) stays(out + done, len - done, known);
			if (!shown++) thought();
			put(out + done, len - done);
		}
		break;
	}
	big_stats[3] = now_ms() - start;
	if (shown) put_char('\n');
	paper.pen = PEN_PLAIN;
	return !shown ? NOT_ASKED : notes[0] ? ANSWERED : LEARNED;
}

static void big_times(void)
{
	static const char *const came_to[] = { "", "the model answered, with the notes",
		"the model answered from what it learned, without notes" };
	print("[read %ld tokens in %ld ms, wrote %ld in %ld ms]\n",
	       big_stats[0], big_stats[1], big_stats[2], big_stats[3]);
	if (big_asked) print("[%s]\n", came_to[big_asked]);
	if (doubted[0]) print("[a remark: \"%s\" is in no note: %s]\n", doubted_at, doubted);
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
