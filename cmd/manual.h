/*
 * cmd/manual.h -- the manual pages, for tools/index-manual.c (which packs them)
 * and cmd/tellme.c (which shows them)
 *
 * A page is a file man/NAME.txt: "NAME - what it is about", an empty line, and
 * paragraphs with empty lines between them.  Each paragraph should make sense
 * alone, because tellme shows one as its answer.  Its last line may be
 * "? word word ...": then a question must have one of those words.
 *
 * The packed file is a header, one list of MEANING_DIM signed bytes for each
 * paragraph, and the pages in a row, each with a NUL at the end.
 */
#ifndef CMD_MANUAL_H
#define CMD_MANUAL_H

struct manual_header {
	char    magic[4];	/* "KKH1" */
	int32_t dim, paragraphs, text_bytes;
};

struct paragraph {
	const char *page;	/* the page it is on; its first line is the title */
	const char *text;	/* not NUL-terminated */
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

#endif /* CMD_MANUAL_H */
