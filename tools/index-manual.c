/*
 * tools/index-manual.c -- pack what tellme and man know into one file
 *
 *   index-manual MODEL KNOWLEDGE OUT CACHE man/A.txt man/B.txt ... LIST...
 *
 * KNOWLEDGE comes from tools/collect-knowledge.py: the commands that exist, and
 * passages from the documents and the comments in the source.  A LIST is a
 * file of words that need no spelling repair, such as man/tech-words.
 *
 * Runs where kappara is built.  It works out the meaning of each passage with
 * the code that tellme uses for the question (cmd/meaning.h), so the phone only
 * has to do that for the question.  It uses all CPUs and keeps the results in
 * CACHE, so after a change only new texts take time.
 *
 * It fails when a command has no manual page.  Pages of commands come first in
 * the list that man prints, apart from those that only explain a subject.
 */
#include <fcntl.h>
#include <sys/wait.h>

#include "../cmd/meaning.h"
#include "../cmd/manual.h"

#define PASSAGES_MAX	20000
#define WORDS_MAX	65535
#define REFS_MAX	2000000
#define PARTS_MAX	5000

static char all[1 << 24];
static size_t used;

static int put(const char *s, int len)
{
	if (used + (size_t)len + 1 > sizeof(all)) die("too much text");
	memcpy(all + used, s, (size_t)len);
	all[used + (size_t)len] = 0;
	used += (size_t)len + 1;
	return (int)(used - (size_t)len - 1);
}

static char *read_all(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (!f) { perror(path); exit(1); }
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	rewind(f);
	char *s = need((size_t)n + 1);
	if (fread(s, 1, (size_t)n, f) != (size_t)n) die("cannot read");
	fclose(f);
	return s;
}

/* ---- Words -------------------------------------------------------- */

static struct { char *s; int uses, seen, last, flags, id; } word[WORDS_MAX];
static int n_words, table[1 << 18];

static int word_at(const char *s, int len)
{
	uint32_t h = 2166136261u;
	for (int i = 0; i < len; i++) h = (h ^ (unsigned char)s[i]) * 16777619u;
	for (h %= 1 << 18; table[h]; h = (h + 1) % (1 << 18)) {
		const char *w = word[table[h] - 1].s;
		if (!strncmp(w, s, (size_t)len) && !w[len]) return table[h] - 1;
	}
	if (n_words == WORDS_MAX) die("too many words");
	char *w = need((size_t)len + 1);
	memcpy(w, s, (size_t)len);
	word[n_words].s = w;
	word[n_words].last = -1;
	table[h] = ++n_words;
	return n_words - 1;
}

static int by_text(const void *a, const void *b)
{
	return strcmp(word[*(const int *)a].s, word[*(const int *)b].s);
}

/* ---- Passages ----------------------------------------------------- */

static struct entry entry[PASSAGES_MAX];
static char *job[PASSAGES_MAX][3];	/* texts whose meaning goes into it */
static int   n_entries;
static int   refs[REFS_MAX], n_refs;

static void add_entry(int place, int text, int len, int only, const char *subject)
{
	static char t[1 << 16];
	const char *s, *w;
	int n = n_entries, l;
	if (n == PASSAGES_MAX || len > 65535) die("too much text");
	entry[n] = (struct entry){ .place = place, .text = text, .only = only,
	                           .len = (uint16_t)len, .refs = n_refs };
	size_t size = strlen(subject) + (size_t)len + 2;
	char *both = need(size);
	snprintf(both, size, "%s %.*s", subject, len, all + text);
	tidy(t, sizeof(t), both, (int)strlen(both));
	for (s = t; (w = next_word(&s, &l)); ) word[word_at(w, l)].seen++;
	for (s = t; (w = next_stem(&s, &l)); ) {
		int i = word_at(w, l);
		if (word[i].last == n) continue;
		word[i].last = n;
		word[i].uses++;
		if (n_refs == REFS_MAX) die("too many words");
		refs[n_refs++] = i;
	}
	entry[n].n_refs = (uint16_t)(n_refs - entry[n].refs);
	free(both);
	n_entries++;
}

/* A paragraph as one reads it: "$free_mb" as "free". */
static char *plain(const char *before, const char *s, int len)
{
	char *out = need(strlen(before) + (size_t)len + 1);
	size_t n = strlen(before);
	memcpy(out, before, n);
	for (int i = 0; i < len; i++) {
		if (s[i] == '$') continue;
		if (s[i] == '_') {
			while (i + 1 < len && s[i + 1] >= 'a' && s[i + 1] <= 'z') i++;
			continue;
		}
		out[n++] = s[i];
	}
	return out;
}

/* ---- Sentences ---------------------------------------------------- */

/* The length of the first sentence, with the space after it. */
static int sentence_len(const char *s, int len)
{
	for (int i = 1; i < len; i++) {
		if (s[i] != ' ' && s[i] != '\n') continue;
		char end = s[i - 1], before = i > 1 ? s[i - 2] : ' ';
		/* Not the dots of "cd .. goes" or "ls . lists". */
		if ((end == '.' || end == '!' || end == '?')
		 && before != ' ' && before != '\n' && before != '.')
			return i + 1;
	}
	return len;
}

/* Does the sentence speak of something in the one before it?  Then one of its
 * first words is a word like "it". */
static int leans(const char *s, int len)
{
	static const char back[] = " it its that this these those they them their"
		" then one ones he she each both also otherwise such so therefore ";
	char t[100], w[24];
	const char *p = t, *from;
	tidy(t, sizeof(t), s, len);
	for (int i = 0, l; i < 5 && (from = next_word(&p, &l)); i++) {
		if (l > 20) continue;
		w[0] = ' ';
		memcpy(w + 1, from, (size_t)l);
		w[l + 1] = ' ';
		w[l + 2] = 0;
		if (strstr(back, w)) return 1;
	}
	return 0;
}

/* The length of the first part. */
static int part_len(const char *s, int len)
{
	int n = sentence_len(s, len);
	while (n < len) {
		int more = sentence_len(s + n, len - n);
		if (!leans(s + n, more)) break;
		n += more;
	}
	return n;
}

/* The parts of a page's paragraph.  The meaning of each is worked out like that
 * of a passage, as job n_entries + 1 + its number. */
static struct part part[PARTS_MAX];
static char *part_job[PARTS_MAX][3];
static int   n_parts;

/* A sentence with a number for each live value: "$threads threads are running"
 * must be close to "how many threads are running". */
static char *numbered(const char *s, int len)
{
	char *out = need(2 * (size_t)len + 1);
	size_t n = 0;
	for (int i = 0; i < len; i++) {
		if (s[i] != '$') {
			out[n++] = s[i];
			continue;
		}
		while (i + 1 < len && (s[i + 1] == '_' || (s[i + 1] >= 'a' && s[i + 1] <= 'z'))) i++;
		out[n++] = '1';
		out[n++] = '1';
	}
	return out;
}

static void add_parts(const char *s, int len)
{
	for (int n; len; s += n, len -= n) {
		n = part_len(s, len);
		if (n_parts == PARTS_MAX) die("too many sentences");
		part_job[n_parts][2] = numbered(s, sentence_len(s, n));
		part[n_parts++] = (struct part){ .text = (int32_t)(s - all), .len = n };
	}
}

static void add_page(const char *path, const char *text)
{
	const char *name = strrchr(path, '/');
	name = name ? name + 1 : path;
	size_t len = strcspn(name, ".");
	int title = line_len(text), place = put(text, (int)strlen(text));
	const char *page = all + place, *s = page + title;
	char *subject = need((size_t)title + 3);

	memcpy(subject, page, (size_t)title);
	if (strncmp(page, name, len) || !strchr(" ,", page[len]) || !strstr(subject, " - ")) {
		fprintf(stderr, "%s: must start with \"%.*s - \"\n", path, (int)len, name);
		exit(1);
	}
	size_t size = strlen(text) + 4;
	char *low = need(size);
	tidy(low, size, text, (int)strlen(text));
	const char *t = low, *w;
	for (int l; (w = next_word(&t, &l)); )
		word[word_at(w, l)].flags |= WORD_PAGES;
	free(low);
	struct paragraph p;
	if (next_paragraph(s, &p)) {
		job[n_entries][2] = strdup(subject);
		add_entry(place, (int)(p.text - all), p.len, ONLY_TITLE, subject);
	}
	int explains = 0;
	while ((s = next_paragraph(s, &p))) {
		int n = n_entries;
		int heading = 0;
		for (size_t i = 0; i < sizeof(explains_from) / sizeof(*explains_from); i++)
			heading |= (size_t)p.len == strlen(explains_from[i])
			        && !memcmp(p.text, explains_from[i], (size_t)p.len);
		if (heading) {
			explains = 1;
			continue;
		}
		add_parts(p.text, p.len);
		add_entry(place, (int)(p.text - all), p.len,
		          p.only ? (int)(p.only - all) : explains ? EXPLAINS : -1, subject);
		job[n][0] = plain("", p.text, p.len);
		job[n][1] = strdup(subject);
		strcat(subject, ". ");
		job[n][2] = plain(subject, p.text, p.len);
		subject[title] = 0;
	}
}

/* ---- Meanings, on all CPUs ---------------------------------------- */

struct kept { uint64_t key; int8_t list[MEANING_DIM]; };

static uint64_t key_of(char *const text[3])
{
	uint64_t h = 14695981039346656037u;
	for (int i = 0; i < 3; i++)
		for (const char *s = text[i] ? text[i] : ""; ; s++) {
			h = (h ^ (unsigned char)*s) * 1099511628211u;
			if (!*s) break;
		}
	return h;
}

static int by_key(const void *a, const void *b)
{
	uint64_t x = ((const struct kept *)a)->key, y = ((const struct kept *)b)->key;
	return x < y ? -1 : x > y;
}

static void work_out(int8_t *out, char *const text[3])
{
	/* How much the text, its subject, and both together count. */
	static const float part[3] = { 0.4f, 0.2f, 0.4f };
	float a[MEANING_DIM] __attribute__((aligned(16))), sum[MEANING_DIM] = { 0 };
	for (int i = 0; i < 3; i++) {
		if (!text[i]) continue;
		meaning(a, text[i], (int)strlen(text[i]));
		for (int j = 0; j < MEANING_DIM; j++)
			sum[j] += a[j] * (text[0] ? part[i] : 1);
	}
	for (int j = 0; j < MEANING_DIM; j++)
		out[j] = (int8_t)__builtin_rintf(127 * sum[j]);
}

/* From a question about using something to one about how it is made. */
static void direction(int8_t *out)
{
	static const char *const made[] = {
		"how is this implemented inside the kernel source code",
		"which function, struct or file does this and why was it written this way",
		"how does it work internally" };
	static const char *const usage[] = {
		"which command do i type to do this", "how do i use this",
		"show me the current state of my machine" };
	float a[MEANING_DIM] __attribute__((aligned(16))), d[MEANING_DIM] = { 0 }, ss = 0;
	for (int i = 0; i < 6; i++) {
		const char *s = i < 3 ? made[i] : usage[i - 3];
		meaning(a, s, (int)strlen(s));
		for (int j = 0; j < MEANING_DIM; j++) d[j] += i < 3 ? a[j] : -a[j];
	}
	for (int j = 0; j < MEANING_DIM; j++) ss += d[j] * d[j];
	for (int j = 0; j < MEANING_DIM; j++)
		out[j] = (int8_t)__builtin_rintf(127 * d[j] / __builtin_sqrtf(ss));
}

static void write_or_die(FILE *f, const void *p, size_t size, size_t n)
{
	if (fwrite(p, size, n, f) != n) die("cannot write");
}

/* Is `name` one of the names in the title of this page? */
static int names(const char *page, const char *name)
{
	const char *w;
	for (int l; (w = next_name(&page, &l)); )
		if ((size_t)l == strlen(name) && !strncmp(w, name, (size_t)l)) return 1;
	return 0;
}

int main(int argc, char **argv)
{
	static char *command[500], *page[1000];
	static int8_t lists[PASSAGES_MAX + 1 + PARTS_MAX][MEANING_DIM];
	static int order[WORDS_MAX];
	int n_commands = 0, n_pages = 0;
	struct manual_header h = { .dim = MEANING_DIM };

	prog = "index-manual";
	if (argc < 6) die("usage: index-manual MODEL KNOWLEDGE OUT CACHE PAGE... LIST...");
	meaning_load(argv[1]);

	char *line = strtok(read_all(argv[2]), "\n");
	for (; line && *line == '!'; line = strtok(0, "\n")) {
		if (n_commands == 500) die("too many commands");
		command[n_commands++] = line + 1;
	}

	/* The pages: first those whose first name is a command. */
	for (int i = 5; i < argc; i++)
		if (strstr(argv[i], ".txt")) {
			if (n_pages == 1000) die("too many pages");
			page[n_pages++] = read_all(argv[i]);
		}
	for (int subjects = 0; subjects < 2; subjects++)
		for (int i = 0; i < n_pages; i++) {
			const char *t = page[i];
			int l, is = 0;
			next_name(&t, &l);
			for (int c = 0; c < n_commands; c++)
				is |= (size_t)l == strlen(command[c])
				      && !strncmp(page[i], command[c], (size_t)l);
			if (is == subjects) continue;
			add_page(argv[5 + i], page[i]);
			h.pages++;
			h.commands += is;
		}
	h.from_pages = n_entries;
	for (int c = 0; c < n_commands; c++) {
		int i = 0;
		while (i < n_pages && !names(page[i], command[c])) i++;
		if (i < n_pages) continue;
		fprintf(stderr, "man/ has no page with the command \"%s\" in its title\n",
		        command[c]);
		return 1;
	}

	/* What the documents and the source say. */
	for (; line; line = strtok(0, "\n")) {
		char *subject = strchr(line, '\t');
		char *text = subject ? strchr(subject + 1, '\t') : 0;
		if (!text) die("damaged list of knowledge");
		*subject++ = 0;
		*text++ = 0;
		size_t size = strlen(subject) + strlen(text) + 3;
		char *both = need(size);
		snprintf(both, size, "%s. %s", subject, text);
		job[n_entries][2] = both;
		int place = put(line, (int)strlen(line)), len = (int)strlen(text);
		add_entry(place, put(text, len), len, -1, subject);
	}

	/* The words of the lists, which are the arguments after the pages. */
	for (int i = 5 + n_pages; i < argc; i++) {
		static char t[1 << 16];
		for (char *l = strtok(read_all(argv[i]), "\n"); l; l = strtok(0, "\n")) {
			const char *s = t, *w;
			if (*l == '#') continue;
			tidy(t, sizeof(t), l, (int)strlen(l));
			for (int k; (w = next_word(&s, &k)); )
				word[word_at(w, k)].flags |= WORD_LISTED;
		}
	}

	/* The parts come after the passages and the direction. */
	int parts_at = n_entries + 1, n_jobs = parts_at + n_parts;
	if (n_jobs > PASSAGES_MAX) die("too much text");
	memcpy(job[parts_at], part_job, (size_t)n_parts * sizeof(*part_job));

	/* Meanings: from the cache, and the others on all CPUs. */
	FILE *f = fopen(argv[4], "rb");
	struct kept *kept = 0, *hit;
	size_t n_kept = 0;
	if (f) {
		fseek(f, 0, SEEK_END);
		n_kept = (size_t)ftell(f) / sizeof(*kept);
		rewind(f);
		kept = need((n_kept + 1) * sizeof(*kept));
		n_kept = fread(kept, sizeof(*kept), n_kept, f);
		fclose(f);
	}
	/* Another model or another way to mix makes the old ones useless. */
	struct kept now = { 0 };
	work_out(now.list, (char *[3]){ "one", "two", "three" });
	direction(lists[n_entries]);
	if (n_kept && !memcmp(&kept[0], &now, sizeof(now))) kept++, n_kept--;
	else n_kept = 0;

	int cpus = (int)sysconf(_SC_NPROCESSORS_ONLN), todo = 0;
	static int missing[PASSAGES_MAX];
	for (int i = 0; i < n_jobs; i++) {
		if (i == n_entries) continue;
		struct kept key = { .key = key_of(job[i]) };
		hit = n_kept ? bsearch(&key, kept, n_kept, sizeof(key), by_key) : 0;
		if (hit) memcpy(lists[i], hit->list, MEANING_DIM);
		else missing[todo++] = i;
	}
	if (cpus < 1) cpus = 1;
	if (cpus > 16) cpus = 16;
	if (todo < cpus) cpus = 1;
	int8_t (*shared)[MEANING_DIM] = mmap(0, (size_t)(todo + 1) * MEANING_DIM,
		PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (shared == MAP_FAILED) die("out of memory");
	for (int c = 0; c < cpus; c++) {
		pid_t pid = cpus > 1 ? fork() : 0;
		if (pid < 0) die("cannot fork");
		if (pid) continue;
		for (int i = c; i < todo; i += cpus) work_out(shared[i], job[missing[i]]);
		if (cpus > 1) _exit(0);
	}
	for (int c = 0; cpus > 1 && c < cpus; c++) {
		int status;
		if (wait(&status) < 0 || status) die("a worker failed");
	}
	for (int i = 0; i < todo; i++) memcpy(lists[missing[i]], shared[i], MEANING_DIM);

	/* Write the file. */
	for (int i = 0; i < n_words; i++) order[i] = i;
	qsort(order, (size_t)n_words, sizeof(*order), by_text);
	struct word *out = need((size_t)n_words * sizeof(*out));
	for (int i = 0; i < n_words; i++) {
		int w = order[i];
		word[w].id = i;
		out[i].text  = put(word[w].s, (int)strlen(word[w].s));
		out[i].uses  = (uint16_t)word[w].uses;
		out[i].flags = (uint16_t)(word[w].flags | (word[w].seen >= 5 ? WORD_OFTEN
		                          : word[w].seen ? WORD_RARE : 0));
	}
	uint16_t *ref = need((size_t)n_refs * sizeof(*ref));
	for (int i = 0; i < n_refs; i++) ref[i] = (uint16_t)word[refs[i]].id;
	memcpy(h.magic, "KKH3", 4);
	h.passages = n_entries;
	h.words = n_words;
	h.refs = n_refs;
	h.parts = n_parts;
	h.text_bytes = (int32_t)used;
	f = fopen(argv[3], "wb");
	if (!f) die("cannot write");
	write_or_die(f, &h, sizeof(h), 1);
	write_or_die(f, entry, sizeof(*entry), (size_t)n_entries);
	write_or_die(f, out, sizeof(*out), (size_t)n_words);
	write_or_die(f, part, sizeof(*part), (size_t)n_parts);
	write_or_die(f, lists, MEANING_DIM, (size_t)n_jobs);
	write_or_die(f, ref, sizeof(*ref), (size_t)n_refs);
	write_or_die(f, all, 1, used);
	if (fclose(f)) die("cannot write");

	/* Keep the meanings of today's texts. */
	kept = need((size_t)n_jobs * sizeof(*kept));
	n_kept = 0;
	for (int i = 0; i < n_jobs; i++) {
		if (i == n_entries) continue;	/* the direction */
		kept[n_kept].key = key_of(job[i]);
		memcpy(kept[n_kept++].list, lists[i], MEANING_DIM);
	}
	qsort(kept, n_kept, sizeof(*kept), by_key);
	f = fopen(argv[4], "wb");
	if (!f) die("cannot write");
	write_or_die(f, &now, sizeof(now), 1);
	write_or_die(f, kept, sizeof(*kept), n_kept);
	if (fclose(f)) die("cannot write");

	printf("manual: %d pages (%d of commands), %d passages from documents and "
	       "source, %d words; %d texts were new\n", h.pages, h.commands,
	       n_entries - h.from_pages, n_words, todo);
	return 0;
}
