/*
 * cmd/manual.h -- the two files that man and tellme read: kappara's texts, and the index of them
 *
 * tools/index-manual.c writes both when kappara is built, and cmd/tellme.c reads them.  Both
 * use what is here, so that they ask the model the same words and make the same keys.
 *
 * The texts are the manual pages (man/), README.md and the documents (docs/, docs/adr/).
 * A manual page is a file man/NAME.txt: "NAME, NAME - what it is about", an empty line,
 * and paragraphs with empty lines between them.  `man` shows the pages.
 *
 * For tellme every text is cut into pieces by its length alone (ADR-0028): about 800
 * characters, cut at the end of a line, and the last two lines of a piece are the first two
 * of the next.  Nothing looks at what a line says.  The language model has read each piece
 * once: it was asked for the one word to search the piece by (cmd/rules.h), and the
 * MODEL_LIKELY tokens that are most likely to begin that word, with the model's scores,
 * are the piece's entry in the index.  A question gets its tokens the same way, when it
 * is asked, and the pieces that share the most with it are the nearest: see find_nearest()
 * in cmd/tellme.c.
 *
 * The texts, /usr/share/man/manual:
 *
 *   struct manual_header
 *   struct manual_piece [pieces]
 *   char                [text_bytes]   the pages, a NUL after each, those of commands first;
 *                                      then the names of the files and the other texts
 *
 * The index, /usr/share/man/index:
 *
 *   struct index_header
 *   struct index_entry  [entries]      in the order of their keys
 *
 * An entry does not say which piece it belongs to.  It has a key: a checksum of the model
 * and of every word that the model read for it.  So an entry stays right as long as the
 * piece, the model and the words of cmd/rules.h stay as they are, wherever the piece moves,
 * and a build takes over each entry that still fits and lets the model read only the pieces
 * that are new.  The index is not in the repository: docs/TELLME.md says where it is kept.
 */
#ifndef CMD_MANUAL_H
#define CMD_MANUAL_H

#include <stdint.h>
#include <string.h>

#include "bigmodel.h"
#include "rules.h"

struct manual_header {
	char     magic[4];		/* "KKH4" */
	int32_t  pages, commands;	/* of the manual; the first ones are of commands */
	int32_t  pieces;
	int32_t  text_bytes;
	uint32_t spare;
	uint64_t model;			/* a checksum that stands for the model file */
};

struct manual_piece {
	uint64_t key;		/* of its entry in the index */
	int32_t  file;		/* the name of its file, "man/vi.txt": an offset into the text */
	int32_t  text;		/* an offset too; not NUL-terminated */
	int32_t  len;
	int32_t  line;		/* its first line in the file, counted from 1 */
};

struct index_header {
	char     magic[8];	/* "KAPINDEX" */
	uint32_t version;	/* INDEX_VERSION */
	uint32_t likely;	/* MODEL_LIKELY */
	uint32_t entries;
	uint32_t spare;
};

/* Another way to choose the tokens of an entry is another version: old entries are of no
 * use then. */
#define INDEX_VERSION	1

struct index_entry {
	uint64_t key;
	int32_t  token[MODEL_LIKELY];	/* the most likely first */
	float    score[MODEL_LIKELY];	/* the model's own scores */
};

/* ---- Pages --------------------------------------------------------- */

struct paragraph {
	const char *text;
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
	p->len  = 0;
	while (*s && *s != '\n') {
		int n = line_len(s);
		p->len = (int)(s + n - p->text);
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

/* ---- The index ----------------------------------------------------- */

/* FNV-1a, 64 bits.  The 0 at the end of a text counts, so two texts are never one. */
#define INDEX_KEY	0xcbf29ce484222325ull

static uint64_t index_key_add(uint64_t key, const char *s)
{
	do key = (key ^ (unsigned char)*s) * 0x100000001b3ull; while (*s++);
	return key;
}

/* The key of the entry for what the model is asked in `ask`. */
static uint64_t index_key(uint64_t model, const char *ask)
{
	return index_key_add(index_key_add(index_key_add(model, search_rules), ask), search_begins);
}

/* What the model reads for an entry, as tokens: its rules, `ask`, and how its answer begins.
 * The MODEL_LIKELY most likely tokens after the last of them are the entry: big_top(). */
static int index_tokens(const char *ask, int *token, int most)
{
	int n = big_ask(search_rules, ask, token, most - 32);
	return big_encode(search_begins, token, n, most);
}

#endif /* CMD_MANUAL_H */
