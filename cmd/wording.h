/*
 * cmd/wording.h -- let the big model word what tellme found (ADR-0005)
 *
 * The model at /dev/model gets the question and the text that tellme found, and
 * answers from that.  One text: from several it made up connections between them.
 * The text follows the answer, unless that has all of it.  It knows a lot about computers and next to nothing about
 * kappara, so left alone it would make things up.  So it never answers without
 * a text, and nothing it writes is shown unchecked: each sentence waits until it
 * is complete, and one with a number, a name, an option or a quoted word that is not in
 * the text or the question ends the answer there.  When nothing is left, or most words
 * are new, or the model says that it does not know, tellme shows the text itself.
 *
 * A page with live numbers, such as the free memory, is not worded at all: it is as
 * short as an answer, and the model may take the wrong one of two numbers.
 *
 * There are no answers in here and no list of questions.
 *
 * Part of cmd/tellme.c, which has thinking(), value() and the rest.
 */
#ifndef CMD_WORDING_H
#define CMD_WORDING_H

#include <stddef.h>

#include "bigmodel.h"
#include "rules.h"
#include "../user/syscall.h"

#define BIG_ROOM	640	/* tokens: the text, the question and the answer */
#define BIG_CHARS	900	/* of the text; the rest is cut off */

enum { WORDED, NOT_KNOWN, NOT_WORDED };

static int  big_state;		/* 0: not looked yet, 1: ready, -1: none */
static long big_stats[4];	/* tokens and ms: read, written */

static void big_thread(long unused)
{
	(void)unused;
	close(big_pipe[1]);
	big_worker();
	_exit(0);
}

/* Is there a model, and can this CPU run it? */
static int big_start(void)
{
	static char names[1024];
	if (big_state) return big_state > 0;
	big_state = -1;
	long n = ls("/dev", names, sizeof(names) - 1);	/* the kernel logs a failed open */
	names[n > 0 ? n : 0] = 0;
	if (!strstr(names, "model") || !big_can_run()) return 0;

	int fd = open("/dev/model", 0);
	const struct big_file *f = mmap(0, 4096, PROT_READ, MAP_SHARED, fd, 0);
	if (fd < 0 || f == MAP_FAILED) return 0;
	f = mmap(0, f->size, PROT_READ, MAP_SHARED, fd, 0);
	close(fd);
	if (f == MAP_FAILED) return 0;
	thinking();
	long before = free_kb();
	big_open(f, BIG_ROOM);
	own_kb += before - free_kb();
	int cpus = (int)number("/proc/cpuload", "cores online:");
	if (pipe(big_pipe) < 0) return 0;
	for (int i = 1; i < cpus && i <= BIG_WORKERS; i++)
		if (sys_spawn(big_thread, 0) < 0) break;
	big_state = 1;
	return 1;
}

/* ---- May this be shown? -------------------------------------------- */

static int is_wordy(int c)
{
	return c == '_' || c == '/' || (c >= '0' && c <= '9')
	    || ((c | 32) >= 'a' && (c | 32) <= 'z');
}

/* Is s[0..len) a word of the text, whatever its case?  With `start`, only its
 * first len letters have to agree: "deletes" for "deleting". */
static int has_text(const char *text, const char *s, int len, int start)
{
	for (const char *p = text; *p; p++) {
		if (p > text && is_wordy(p[-1])) continue;
		int i = 0;
		while (i < len && p[i] && ((p[i] | 32) == (s[i] | 32))) i++;
		if (i == len && (start || !is_wordy(p[i]))) return 1;
	}
	return 0;
}

static int is_plain(const char *s, int len)	/* a word that says nothing by itself */
{
	static const char plain[] =
		" a an the is are was were be been do does did i me my it its to of in on for"
		" with and or not no yes how what which who where when why can could would"
		" should this that these those there here if so have has had you your we"
		" they them he she as at by from about into than then also any some all"
		" more most only just use used using run running command system computer"
		" will may might one two kappara tellme s t ";
	char w[12] = " ";
	if (len > 9) return 0;
	for (int i = 0; i < len; i++) w[1 + i] = (char)(s[i] | 32);
	w[1 + len] = ' ';
	w[2 + len] = 0;
	return strstr(plain, w) != 0;
}

/* Does the sentence stay within the text and the question?  Counts its words, and
 * those that are new, for all sentences together. */
static int stays(const char *s, int len, const char *known, int *words, int *new)
{
	int quoted = 0, first = 1;
	for (int i = 0; i < len; ) {
		if (s[i] == '"' || s[i] == '`') quoted = !quoted;
		if (s[i] == '-' && i && s[i - 1] == ' ' && i + 1 < len && is_wordy(s[i + 1])) {
			char option[4] = { ' ', '-', s[i + 1], 0 };	/* as in ls -l */
			if (!strstr(known, option)) return 0;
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
		if (is_plain(w, n)) continue;
		if ((name || number || quoted) && !has_text(known, w, n, 0)) return 0;
		++*words;
		if (!has_text(known, w, n > 5 ? n - 3 : n > 4 ? n - 1 : n, n > 4)) ++*new;
	}
	return 1;
}

static int says_unknown(const char *s)
{
	static const char *const ways[] = { "do not know", "don't know", "does not mention",
		"does not provide", "does not say", "does not contain", "does not specify",
		"does not answer", "not specified", "not mentioned", "not provided",
		"no information" };
	for (size_t i = 0; i < sizeof(ways) / sizeof(ways[0]); i++)
		if (strstr(s, ways[i])) return 1;
	return 0;
}

/* ---- Asking -------------------------------------------------------- */

/* Read the tokens.  What was read before and is the same is still there. */
static void big_read_all(const int *token, int n)
{
	static int before[BIG_ROOM], n_before;
	int at = 0;
	while (at < n_before && at < n - 1 && before[at] == token[at]) at++;
	long start = now_ms();
	int ahead = big_ahead(token, n);
	if (ahead) at = ahead;		/* it also cleared some that came after */
	big_stats[0] = n - at;
	while (at < n) {
		int k = n - at >= BIG_BATCH ? BIG_BATCH : 1;
		big_read(token + at, k, at);
		at += k;
		thinking();
	}
	memcpy(before, token, (size_t)n * sizeof(*token));
	n_before = n;
	big_stats[1] = now_ms() - start;
}

/* Does a sentence end before the last of these letters, a space? */
static int ends_here(const char *s, int len)
{
	if (len < 4 || s[len - 1] != ' ') return 0;
	char c = s[len - 2];
	if (c != '.' && c != '!' && c != '?') return 0;
	return s[len - 4] != '.' && s[len - 4] != ' ';	/* e.g. and 1. */
}

/* Does the answer have nearly all that the text says? */
static int has_all(const char *answer, const char *text)
{
	int words = 0, missing = 0, n;
	for (const char *p = text; *p; p += n ? n : 1) {
		for (n = 0; is_wordy(p[n]); ) n++;
		if (!n || is_plain(p, n)) continue;
		words++;
		missing += !has_text(answer, p, n > 5 ? n - 3 : n, n > 5);
	}
	return 5 * missing <= words;
}

/* Answer from the text.  Prints the answer, unless it is not WORDED. */
static int big_word_it(const char *question, const char *text, int how, int *all)
{
	static char ask[2048], known[2048], out[1024];
	static int token[BIG_ROOM];
	snprintf(ask, sizeof(ask), "Text: %s\n\nQuestion: %s?", text, question);
	snprintf(known, sizeof(known), "%s %s", text, question);

	int n = big_ask(how ? how_rules : use_rules, ask, token, BIG_ROOM);
	big_read_all(token, n);

	int len = 0, done = 0, shown_any = 0, words = 0, new = 0, most = how ? 110 : 50;
	long start = now_ms();
	for (int i = 0; ; i++) {
		int next = i < most && n < BIG_ROOM ? big_next() : -1;
		if (next >= 0 && next != TOK_END) {
			const char *p = big_text + big_text_at[next];
			int k = (int)(big_text_at[next + 1] - big_text_at[next]);
			for (; k > 0 && len < (int)sizeof(out) - 2; k--, p++) {
				char c = *p == '\n' ? ' ' : *p;
				if (c == ' ' && (len == done || out[len - 1] == ' ')) continue;
				out[len++] = c;
				if (!ends_here(out + done, len - done)) continue;
				out[len] = 0;
				if (says_unknown(out + done)
				 || !stays(out + done, len - done, known, &words, &new)
				 || 2 * new > words) goto end;
				if (!shown_any++) thought();
				fwrite(out + done, 1, (size_t)(len - done), stdout);
				fflush(stdout);
				done = len;
			}
			if (!shown_any) thinking();
			big_read(&next, 1, n++);
			big_stats[2] = i + 1;
			continue;
		}
		/* The last sentence, unless it was cut off. */
		out[len] = 0;
		if (next == TOK_END && len > done && !says_unknown(out + done)
		 && stays(out + done, len - done, known, &words, &new) && 2 * new <= words) {
			if (!shown_any++) thought();
			fwrite(out + done, 1, (size_t)(len - done), stdout);
		}
		break;
	}
end:
	big_stats[3] = now_ms() - start;
	if (shown_any) putchar('\n');
	*all = has_all(out, text);
	return shown_any ? WORDED : says_unknown(out + done) ? NOT_KNOWN : NOT_WORDED;
}

static void big_times(void)
{
	printf("[read %ld tokens in %ld ms, wrote %ld in %ld ms]\n",
	       big_stats[0], big_stats[1], big_stats[2], big_stats[3]);
}

/* The model alone, for the tests in docs/TELLME.md: whatever it says. */
static void big_alone(const char *question)
{
	static int token[BIG_ROOM];
	int n = big_ask("You are a helpful AI assistant named SmolLM, trained by Hugging Face",
	                question, token, BIG_ROOM), next;
	big_read_all(token, n);
	thought();
	long start = now_ms();
	for (big_stats[2] = 0; big_stats[2] < 60 && (next = big_next()) != TOK_END; big_stats[2]++) {
		char copy[256];		/* the kernel does not read from the model */
		size_t k = big_text_at[next + 1] - big_text_at[next];
		if (k > sizeof(copy)) k = sizeof(copy);
		memcpy(copy, big_text + big_text_at[next], k);
		fwrite(copy, 1, k, stdout);
		fflush(stdout);
		big_read(&next, 1, n++);
	}
	big_stats[3] = now_ms() - start;
	putchar('\n');
	big_times();
}

#endif /* CMD_WORDING_H */
