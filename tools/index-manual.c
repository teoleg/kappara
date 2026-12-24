/*
 * tools/index-manual.c -- pack the manual pages for tellme and man
 *
 *   index-manual models/minilm/model.q8 OUT man/A.txt man/B.txt ...
 *
 * Runs where kappara is built.  It works out the meaning of each paragraph with
 * the code that tellme uses for the question (cmd/meaning.h), so the phone only
 * has to do that for the question.  Three texts go into it: the paragraph, the
 * title, and both together.
 */
#include <fcntl.h>

#include "../cmd/meaning.h"
#include "../cmd/manual.h"

/* The paragraph as one reads it: "$free_mb" as "free". */
static int plain(char *out, const char *s, int len)
{
	int n = 0;
	for (int i = 0; i < len; i++) {
		if (s[i] == '$') continue;
		if (s[i] == '_') {
			while (i + 1 < len && s[i + 1] >= 'a' && s[i + 1] <= 'z') i++;
			continue;
		}
		out[n++] = s[i];
	}
	return n;
}

int main(int argc, char **argv)
{
	static char all[1 << 20], text[1 << 16], both[1 << 17];
	static int8_t list[2000][MEANING_DIM];
	float a[MEANING_DIM] __attribute__((aligned(16)));
	float b[MEANING_DIM] __attribute__((aligned(16)));
	float c[MEANING_DIM] __attribute__((aligned(16)));
	size_t used = 0;
	int n = 0;

	prog = "index-manual";
	if (argc < 4) die("usage: index-manual MODEL OUT PAGE...");
	meaning_load(argv[1]);
	for (int i = 3; i < argc; i++) {
		char *page = all + used;
		FILE *f = fopen(argv[i], "r");
		if (!f) { perror(argv[i]); return 1; }
		used += fread(page, 1, sizeof(all) - 1 - used, f);
		fclose(f);
		all[used++] = 0;
		if (used >= sizeof(all) - 1) die("too much text");

		/* The page must have the name of its file. */
		const char *name = strrchr(argv[i], '/');
		name = name ? name + 1 : argv[i];
		size_t len = strcspn(name, ".");
		int title = line_len(page);
		if (strncmp(page, name, len) || strncmp(page + len, " - ", 3)) {
			fprintf(stderr, "%s: must start with \"%.*s - \"\n", argv[i], (int)len, name);
			return 1;
		}
		meaning(b, page, title);
		const char *s = page + title;
		struct paragraph p;
		while ((s = next_paragraph(s, &p))) {
			if (n == 2000 || p.len > (int)sizeof(text)) die("too much text");
			int t = plain(text, p.text, p.len);
			meaning(a, text, t);
			int m = snprintf(both, sizeof(both), "%.*s. %.*s", title, page, t, text);
			meaning(c, both, m);
			for (int j = 0; j < MEANING_DIM; j++)
				list[n][j] = (int8_t)__builtin_rintf(127
				           * (0.4f * a[j] + 0.2f * b[j] + 0.4f * c[j]));
			n++;
		}
	}

	struct manual_header h = { .dim = MEANING_DIM, .paragraphs = n,
	                           .text_bytes = (int32_t)used };
	memcpy(h.magic, "KKH1", 4);
	FILE *f = fopen(argv[2], "wb");
	if (!f || fwrite(&h, sizeof(h), 1, f) != 1
	 || fwrite(list, MEANING_DIM, (size_t)n, f) != (size_t)n
	 || fwrite(all, 1, used, f) != used || fclose(f)) die("cannot write");
	printf("manual: %d pages, %d paragraphs\n", argc - 3, n);
	return 0;
}
