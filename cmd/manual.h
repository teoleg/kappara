/*
 * cmd/manual.h -- the file that tellme and man search: the manual pages and
 * what the documents and source comments explain
 *
 * tools/index-manual.c writes it when kappara is built and cmd/tellme.c reads
 * it.  Both use the functions here, so that they agree on what a word is.
 *
 * A manual page is a file man/NAME.txt: "NAME, NAME - what it is about", an
 * empty line, and paragraphs with empty lines between them.  Each paragraph
 * should make sense alone, because tellme shows one as its answer.  Its last
 * line may be "? word word ...": then a question must have one of those words.
 * The paragraphs after a line "How it works" are for questions about that, and
 * so are those after "Why it is made this way" and "In the source".
 *
 * In the packed file these follow each other:
 *
 *   struct manual_header
 *   struct entry   [passages]      paragraphs of the pages, then the others
 *   struct word    [words]         sorted by strcmp()
 *   struct part    [parts]         of the paragraphs of pages, in this order
 *   int8_t         [passages + 1][dim]   meanings; the last is a direction,
 *                                  from "how do I use it" to "how is it made"
 *   int8_t         [parts][dim]    meanings of the first sentences of the parts
 *   uint16_t       [refs]          which words each passage has
 *   char           [text_bytes]    the pages, a NUL after each; other texts
 */
#ifndef CMD_MANUAL_H
#define CMD_MANUAL_H

#include <stdint.h>
#include <string.h>

struct manual_header {
	char    magic[4];	/* "KKH3" */
	int32_t dim;
	int32_t passages, from_pages;	/* the first ones are from pages */
	int32_t pages, commands;	/* the first ones are of commands */
	int32_t words, refs, parts, text_bytes;
};

struct entry {			/* offsets into the text */
	int32_t place;		/* the page, or "uts/os/fs/vfs.c, line 12" */
	int32_t text;		/* not NUL-terminated */
	int32_t only;		/* the words after "?", or -1, or one of these: */
	int32_t refs;		/* the first of its words */
	uint16_t len, n_refs;
};

/* The meaning is that of the page's title, the text its first paragraph.  This
 * does not help to choose a page: see broad() in cmd/tellme.c. */
#define ONLY_TITLE	(-2)

/* It says how something works, not how to use it. */
#define EXPLAINS	(-3)
static const char *const explains_from[] = {
	"How it works", "Why it is made this way", "In the source",
};

#define WORD_PAGES	1	/* a manual page has it */
#define WORD_LISTED	2	/* man/tech-words or man/proc-words has it */
#define WORD_OFTEN	4	/* it is in several passages */
#define WORD_RARE	8	/* it is in a few */

struct word {
	int32_t  text;
	uint16_t uses;		/* passages with this word, without its ending */
	uint16_t flags;
};

/* A sentence, with those after it that make no sense without it.  An answer can
 * start with any part of its paragraph: see show_page_text() in cmd/tellme.c. */
struct part {
	int32_t text;
	int32_t len;		/* up to the next part, with the space between */
};

struct paragraph {
	const char *text;
	const char *only;	/* the words after "?", up to the end of the line, or 0 */
	int len;
};

static int line_len(const char *s)
{
	int n = 0;
	while (s[n] && s[n] != '\n' && s[n] != '\r') n++;
	return n;
}

/* Fills in *p with the paragraph at or after s; returns where to go on, or 0
 * when the page has no more. */
static const char *next_paragraph(const char *s, struct paragraph *p)
{
	while (*s == '\n') s++;
	if (!*s) return 0;
	p->text = s;
	p->only = 0;
	p->len  = 0;
	while (*s && *s != '\n') {
		int n = line_len(s);
		if (*s == '?') p->only = s + 1;
		else p->len = (int)(s + n - p->text);
		s += n + (s[n] == '\n');
	}
	return s;
}

/* The next name in the title of a page, "head, tail - show ...", or 0. */
static const char *next_name(const char **s, int *len)
{
	while (**s == ',' || **s == ' ') (*s)++;
	const char *from = *s;
	while ((**s >= 'a' && **s <= 'z') || (**s >= '0' && **s <= '9')) (*s)++;
	*len = (int)(*s - from);
	return *len ? from : 0;
}

/* ---- Words -------------------------------------------------------- */

/* Small letters, digits and single spaces. */
static void tidy(char *out, size_t size, const char *in, int len)
{
	size_t n = 0;
	int gap = 0;
	for (int i = 0; i < len; i++) {
		unsigned char c = (unsigned char)in[i];
		if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
		if (c == '\'') continue;
		if (c == 0xE2 && i + 2 < len && (unsigned char)in[i + 1] == 0x80) {
			/* Curly quotes and long dashes, which phones type. */
			unsigned char d = (unsigned char)in[i += 2];
			if (d != 0x98 && d != 0x99) gap = 1;
			continue;
		}
		if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c >= 0x80)) {
			gap = 1;
			continue;
		}
		if (n + 3 > size) break;
		if (gap && n) out[n++] = ' ';
		gap = 0;
		out[n++] = (char)c;
	}
	out[n] = 0;
}

/* The next word of a tidied text, or 0. */
static const char *next_word(const char **s, int *len)
{
	while (**s == ' ') (*s)++;
	const char *from = *s;
	while (**s && **s != ' ') (*s)++;
	*len = (int)(*s - from);
	return *len ? from : 0;
}

/* Words that say nothing about the subject. */
static const char skip[] =
	" a the an is are was do does did you i me my it its to of in on for with"
	" and or how what which who where when why can could would should this that"
	" there here if so be been have has not no use get please want need know"
	" tell show see one some any from at as by about right now am will ";

/* The next word that says something, without its ending, or 0. */
static const char *next_stem(const char **s, int *out_len)
{
	const char *w;
	for (int len; (w = next_word(s, &len)); ) {
		char t[26];
		if (len <= 23) {
			t[0] = ' ';
			memcpy(t + 1, w, (size_t)len);
			t[len + 1] = ' ';
			t[len + 2] = 0;
			if (strstr(skip, t)) continue;
		}
		if (len > 4) {
			if (!memcmp(w + len - 3, "ing", 3)) len -= 3;
			else if (!memcmp(w + len - 2, "ed", 2)
			      || !memcmp(w + len - 2, "es", 2)) len -= 2;
			else if (w[len - 1] == 's') len--;
		}
		*out_len = len;
		return w;
	}
	return 0;
}

#endif /* CMD_MANUAL_H */
