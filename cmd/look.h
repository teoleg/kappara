/*
 * cmd/look.h -- find the part of /proc that a question is about
 *
 * For questions the manual (man/) does not answer.  Every /proc file starts with an
 * explanation in plain language ("# " lines), followed by the live data, so
 * searching them needs no list of what is where: a new file is found too.
 *
 * It looks for the words of the question, not their meaning.  A word counts
 * for more the fewer files have it, and more in a file's name or data than in
 * its explanation, unless it is explained there ("LISTEN means ...").  What is
 * shown is copied from the file.
 *
 * man/proc-words helps with words /proc does not use: a question
 * about the congestion window finds cwnd.
 */

#ifndef LOOK_H
#define LOOK_H

#define LOOK_FILES	24
#define LOOK_WORDS	16
#define LOOK_OTHERS	16	/* phrases with the same meaning */
#define LOOK_ROWS	8	/* most rows of data to show */

struct look_file {
	char  name[20];
	const char *text;
};

static struct look_file look_file[LOOK_FILES];
static int look_files;

static struct look_word {
	char s[24];
	int  len;		/* without its ending */
	int  whole;		/* a name like uart_rx or 10.0.2.2 */
	int  weight;
	int  in[LOOK_FILES];	/* where: LOOK_TEXT and so on */
	/* Set when proc-words is used: the phrases that count as this one. */
	int  others;
	const char *other[LOOK_OTHERS];
	const char *asked;	/* what the question had, asked_len long */
	int  asked_len;
} look_word[LOOK_WORDS];
static int look_words;

/* proc-words: lines of phrases with commas between them. */
static const char *look_groups = "";

enum { LOOK_TEXT = 1, LOOK_DATA = 2, LOOK_NAME = 4, LOOK_DEFINED = 8 };

/* A word found like this makes /proc the place to look. */
#define LOOK_NEW (LOOK_DATA | LOOK_NAME | LOOK_DEFINED)

/* Words that say nothing about the subject. */
static const char look_skip[] =
	" a about all an and any anything are as at be been big bit by can could"
	" come did do does each explain far few find for from full get give go"
	" good had has have having here how i if in into is it its just know"
	" large like long look lot many may me mean meaning means most much my"
	" need no not now of off often old on one or our out over please see"
	" should show some something tell than that the their them then there"
	" these they thing this to too under up us use used uses using very was"
	" we were what whats when where which while who whose why will with"
	" would you your"
	" d doesn don isn ll re s t ve"	/* what's, don't */
	" doesnt dont isnt wasnt whats arent ";

static char look_low(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

static int look_alnum(char c)
{
	c = look_low(c);
	return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

/* Length without -s, -ed or -ing: blocked, blocks and block agree. */
static int look_stem(const char *s, int n)
{
	#define ENDS(e, l) (n - (l) >= 3 && look_low(s[n - (l)]) == (e)[0] \
		&& ((l) < 2 || look_low(s[n - (l) + 1]) == (e)[1]) \
		&& ((l) < 3 || look_low(s[n - (l) + 2]) == (e)[2]))
	if (ENDS("ing", 3)) n -= 3;
	else if (ENDS("ed", 2)) n -= 2;
	else if (ENDS("s", 1) && look_low(s[n - 2]) != 's') return n - 1;
	else return n;
	#undef ENDS
	/* running: runn -> run */
	if (n > 3 && s[n - 1] == s[n - 2] && look_low(s[n - 1]) != 's') n--;
	return n;
}

static int look_same(const struct look_word *w, const char *s, int n)
{
	n = look_stem(s, n);
	if (n != w->len) return 0;
	for (int i = 0; i < n; i++)
		if (look_low(s[i]) != w->s[i]) return 0;
	return 1;
}

/* Is this name in s[0..n), not as a piece of a longer one? */
static int look_whole(const struct look_word *w, const char *s, int n)
{
	for (int i = 0; i + w->len <= n; i++) {
		int k = 0;
		while (k < w->len && look_low(s[i + k]) == w->s[k]) k++;
		if (k == w->len && (i == 0 || !look_alnum(s[i - 1]))
		 && (i + k == n || !look_alnum(s[i + k]))) return 1;
	}
	return 0;
}

/*
 * Does s[0..n) start with this phrase, which ends at a comma or the end of its
 * line?  Compares word by word, so "tcp rtx" is tcp_rtx.  Returns the length
 * matched in s, or 0.
 */
static int look_starts(const char *phrase, const char *s, int n)
{
	int i = 0, end = 0;
	for (;;) {
		int a = 0, b = 0;
		while (*phrase && *phrase != ',' && *phrase != '\n' && !look_alnum(*phrase)) phrase++;
		if (!look_alnum(*phrase)) return end;
		while (look_alnum(phrase[a])) a++;
		while (i < n && !look_alnum(s[i])) i++;
		while (i + b < n && look_alnum(s[i + b])) b++;
		int k = look_stem(phrase, a);
		if (!b || look_stem(s + i, b) != k) return 0;
		for (int j = 0; j < k; j++)
			if (look_low(phrase[j]) != look_low(s[i + j])) return 0;
		phrase += a;
		end = i += b;
	}
}

/* Where in s[0..n) is this phrase?  -1 when it is not. */
static int look_phrase(const char *phrase, const char *s, int n, int *len)
{
	for (int i = 0; i < n; i++)
		if (look_alnum(s[i]) && (i == 0 || !look_alnum(s[i - 1]))
		 && (*len = look_starts(phrase, s + i, n - i))) return i;
	return -1;
}

/* Which of the question's words are in s[0..n)?  One bit each. */
static unsigned look_in(const char *s, int n)
{
	unsigned found = 0;
	for (int i = 0; i < n; ) {
		int len = 0;
		if (!look_alnum(s[i])) { i++; continue; }
		while (i + len < n && look_alnum(s[i + len])) len++;
		for (int w = 0; w < look_words; w++)
			if (!look_word[w].whole && !look_word[w].others
			 && look_same(&look_word[w], s + i, len)) found |= 1u << w;
		i += len;
	}
	for (int w = 0; w < look_words; w++)
		if (look_word[w].whole && look_whole(&look_word[w], s, n))
			found |= 1u << w;
	for (int w = 0; w < look_words; w++)
		for (int o = 0, len; o < look_word[w].others; o++)
			if (look_phrase(look_word[w].other[o], s, n, &len) >= 0) {
				found |= 1u << w;
				break;
			}
	return found;
}

/* Is what follows a word its explanation?  "X = ", "X means", "X -- ". */
static int look_defines(const char *s, const char *end, int quoted)
{
	static const char *const how[] = { "=", "means ", "is ", "are ", "(", "-- " };
	if (s < end && *s == '\'' && quoted) return 1;	/* 'pages' */
	if (s < end && *s == ':') return 1;
	if (s == end || *s != ' ') return 0;
	while (s < end && *s == ' ') s++;
	for (unsigned i = 0; i < sizeof(how) / sizeof(how[0]); i++) {
		size_t n = strlen(how[i]);
		if ((size_t)(end - s) > n && !memcmp(s, how[i], n)) return 1;
	}
	return 0;
}

static unsigned look_defined(const char *s, int n)
{
	unsigned found = 0;
	for (int i = 0; i < n; ) {
		int len = 0;
		if (!look_alnum(s[i])) { i++; continue; }
		while (i + len < n && look_alnum(s[i + len])) len++;
		/* An abbreviation in brackets counts too: "firmware (UEFI)". */
		if ((i && s[i - 1] == '(' && i + len < n && s[i + len] == ')')
		 || look_defines(s + i + len, s + n, i && s[i - 1] == '\'')) found |= look_in(s + i, len);
		i += len;
	}
	return found;
}

static int look_line(const char *s)
{
	int n = 0;
	while (s[n] && s[n] != '\n') n++;
	return n;
}

/* kappara's printf has no %.*s. */
static void look_print(const char *s, int n)
{
	put(s, n);
	put_char('\n');
}

static int look_sum(unsigned found)
{
	int sum = 0;
	for (int w = 0; w < look_words; w++)
		if (found >> w & 1) sum += look_word[w].weight;
	return sum;
}

static void look_take(const char *question)
{
	look_words = 0;
	/* Names with something else than letters and digits inside. */
	for (const char *p = question; *p && look_words < LOOK_WORDS / 2; ) {
		struct look_word *w = &look_word[look_words];
		int n = 0, inside = 0;
		while (*p && !look_alnum(*p)) p++;
		while (p[n] && p[n] != ' ') n++;
		const char *after = p + n;
		while (n && !look_alnum(p[n - 1])) n--;
		for (int i = 0; i < n; i++) inside |= !look_alnum(p[i]) && p[i] != '\'';
		if (inside && n < (int)sizeof(w->s)) {
			for (int i = 0; i < n; i++) w->s[i] = look_low(p[i]);
			w->s[n] = 0;
			w->len = n;
			w->whole = 1;
			w->others = 0;
			look_words++;
		}
		p = after;
	}
	for (const char *p = question; *p && look_words < LOOK_WORDS; ) {
		struct look_word *w = &look_word[look_words];
		char spaced[28];
		int n = 0;
		while (*p && !look_alnum(*p)) p++;
		while (look_alnum(p[n])) n++;
		if (!n) break;
		if (n < (int)sizeof(w->s)) {
			spaced[0] = ' ';
			for (int i = 0; i < n; i++) spaced[i + 1] = w->s[i] = look_low(p[i]);
			w->s[n] = spaced[n + 2] = 0;
			spaced[n + 1] = ' ';
			w->len = look_stem(w->s, n);
			w->whole = 0;
			w->others = 0;
			if (!strstr(look_skip, spaced) && !look_in(w->s, n)) look_words++;
		}
		p += n;
	}
}

/* Fill in[] of each word: where it is. */
static void look_scan(void)
{
	for (int f = 0; f < look_files; f++) {
		unsigned in[3] = { 0, 0, look_in(look_file[f].name,
		                                 (int)strlen(look_file[f].name)) };
		unsigned defined = 0;
		for (const char *l = look_file[f].text; *l; ) {
			int n = look_line(l);
			in[*l != '#'] |= look_in(l, n);
			if (*l == '#') defined |= look_defined(l, n);
			l += n + (l[n] == '\n');
		}
		for (int w = 0; w < look_words; w++)
			look_word[w].in[f] = (in[0] >> w & 1 ? LOOK_TEXT : 0)
			                   | (in[1] >> w & 1 ? LOOK_DATA : 0)
			                   | (in[2] >> w & 1 ? LOOK_NAME : 0)
			                   | (defined >> w & 1 ? LOOK_DEFINED : 0);
	}
}

static int look_where(const struct look_word *w)
{
	int in = 0;
	for (int f = 0; f < look_files; f++) in |= w->in[f];
	return in;
}

/* Is it a phrase of several words from proc-words? */
static int look_term(const struct look_word *w)
{
	return w->others && memchr(w->asked, ' ', (size_t)w->asked_len);
}

/*
 * Replace the words of a phrase that has others with the same meaning by one
 * that stands for all of them.  Not for a single word that /proc has itself.
 */
static int look_others(const char *question)
{
	int n = (int)strlen(question), changed = 0, k;
	for (const char *g = look_groups; *g; g += k + (g[k] == '\n')) {
		int len = 0, at = -1;
		k = look_line(g);
		for (const char *p = *g == '#' ? 0 : g; p && at < 0; ) {
			at = look_phrase(p, question, n, &len);
			p = memchr(p, ',', (size_t)(g + k - p));
			if (p) p++;
		}
		if (at < 0) continue;
		const char *a = question + at;
		int own = -1;		/* the word that stands for the phrase */
		unsigned of = 0;	/* the words it consists of */
		for (int w = 0; w < look_words; w++) {
			struct look_word *l = &look_word[w];
			if (l->others && l->asked == a && l->asked_len == len) own = w;
			else if (!l->others && !l->whole)
				for (int i = 0; i < len; i++)
					if (look_alnum(a[i]) && (i == 0 || !look_alnum(a[i - 1]))) {
						int m = 0;
						while (i + m < len && look_alnum(a[i + m])) m++;
						if (look_same(l, a + i, m)) of |= 1u << w;
					}
		}
		int several = memchr(a, ' ', (size_t)len) != 0;
		if (own < 0 && of && !several)
			for (int w = 0; w < look_words; w++)
				if (of >> w & 1 && look_where(&look_word[w]) & LOOK_NEW) of = 0;
		if (own < 0 && of) {
			for (int w = 0; w < look_words; w++) {
				if (!(of >> w & 1)) continue;
				if (own < 0) { own = w; continue; }
				look_word[w].len = -1;		/* part of it now */
			}
			look_word[own].others = 0;
			look_word[own].asked = a;
			look_word[own].asked_len = len;
			int to = 0;
			for (int w = 0; w < look_words; w++) {
				if (look_word[w].len < 0) continue;
				if (w == own) own = to;
				if (to != w) look_word[to] = look_word[w];
				to++;
			}
			look_words = to;
		}
		if (own >= 0) {
			struct look_word *l = &look_word[own];
			for (const char *p = g; p && l->others < LOOK_OTHERS; ) {
				l->other[l->others++] = p;
				p = memchr(p, ',', (size_t)(g + k - p));
				if (p) p++;
			}
			changed = 1;
		}
	}
	return changed;
}

/*
 * The file that fits the question, or -1 when too few of its words are
 * anywhere in /proc.
 */
static int look_find(const char *question)
{
	int best = -1, best_score = 0, all = 0;

	look_take(question);
	look_scan();
	if (look_others(question)) look_scan();
	for (int w = 0; w < look_words; w++) {
		int files = 0;
		for (int f = 0; f < look_files; f++) files += look_word[w].in[f] != 0;
		/* 4 in one file, 3 in up to three, 2 in up to six, else 1. */
		look_word[w].weight = files <= 1 ? 4 : files <= 3 ? 3 : files <= 6 ? 2 : 1;
		if (look_word[w].whole && !files) look_word[w].weight = 0;
		all += look_word[w].weight;
	}
	for (int f = 0; f < look_files; f++) {
		int score = 0, found = 0, words = 0, about = 0, term = 0;
		for (int w = 0; w < look_words; w++) {
			int in = look_word[w].in[f];
			if (!in) continue;
			found += look_word[w].weight;
			words++;
			about |= in & LOOK_NEW;
			term |= look_term(&look_word[w]);
			score += look_word[w].weight * ((in & LOOK_NAME ? 4 : in & LOOK_DATA ? 3 : 2)
			                                + (in & LOOK_DEFINED ? 2 : 0));
		}
		/*
		 * Half of the question must be there.  One ordinary word out of
		 * an explanation says nothing: "where should i travel".  But a
		 * phrase from proc-words is enough.
		 */
		if (!term && (found * 2 < all || found < 2 || (!about && words < 2)))
			continue;
		if (score > best_score) { best = f; best_score = score; }
	}
	return best;
}

/* Has the question such a word that `taught` does not know? */
static int look_new(int (*taught)(const char *))
{
	for (int w = 0; w < look_words; w++) {
		const char *s = look_word[w].s;
		int in = look_where(&look_word[w]);
		if (!(in & LOOK_NEW) && !(in && look_term(&look_word[w]))) continue;
		if (look_word[w].whole || ((s[0] < '0' || s[0] > '9') && !taught(s)))
			return 1;
	}
	return 0;
}

/* A heading names the columns in capitals, or ends in a colon. */
static int look_heading(const char *l, int n)
{
	int big = 0;
	if (n && l[n - 1] == ':') return 1;
	for (int i = 0; i < n; i++) {
		if (l[i] >= 'a' && l[i] <= 'z') return 0;
		if (l[i] >= 'A' && l[i] <= 'Z') big++;
	}
	return big > 3 && look_alnum(l[0] == ' ' ? 'A' : l[0]);
}

/*
 * The part of the explanation with the most of the question's words: a
 * sentence, a clause after a semicolon, or an indented "X = " entry.
 */
static void look_explain(const char *text)
{
	static char all[2048];
	int n = 0, best = 0, at = 0, len = 0;

	/* Join the lines; '\n' marks where a new part starts. */
	for (const char *l = text; *l == '#'; ) {
		int k = look_line(l), i = 1;
		while (i < k && l[i] == ' ') i++;
		if (n && n < (int)sizeof(all) - 1) all[n++] = i == 4 ? '\n' : ' ';
		for (; i < k && n < (int)sizeof(all) - 1; i++) {
			if (l[i] == ' ' && l[i + 1] == ' ') continue;
			all[n++] = l[i];
		}
		l += k + (l[k] == '\n');
	}
	all[n] = 0;
	for (int i = 0; i + 1 < n; i++)
		if (all[i + 1] == ' ' && (all[i] == '.'
		    || (all[i] == ';' && memcmp(all + i + 2, "it ", 3)))) {
			all[i + 1] = '\n';
			if (all[i] == ';') all[i] = '.';
		}

	for (int i = 0; i < n; ) {
		int k = look_line(all + i);
		int sum = 2 * look_sum(look_in(all + i, k))
		        + 3 * look_sum(look_defined(all + i, k));
		if (sum > best) { best = sum; at = i; len = k; }
		i += k + 1;
	}
	paper.pen = PEN_BOLD;
	if (best) look_print(all + at, len);
	paper.pen = PEN_PLAIN;
}

/* The rows with the most of the question's words, or else the first ones. */
static void look_rows(const char *text)
{
	int best = 0, shown = 0, more = 0;
	const char *l, *heading = 0;

	for (l = text; *l; ) {
		int n = look_line(l);
		if (*l != '#' && !look_heading(l, n)) {
			int sum = look_sum(look_in(l, n));
			if (sum > best) best = sum;
		}
		l += n + (l[n] == '\n');
	}
	for (l = text; *l; ) {
		int n = look_line(l);
		if (!n) {
			heading = 0;
		} else if (*l == '#') {
		} else if (look_heading(l, n)) {
			heading = l;
		} else if (look_sum(look_in(l, n)) == best) {
			if (shown == LOOK_ROWS) { more = 1; break; }
			if (heading) look_print(heading, look_line(heading));
			heading = 0;
			look_print(l, n);
			shown++;
		}
		l += n + (l[n] == '\n');
	}
	if (more) print("  ...\n");
}

/* Say so when the file has another word than the question. */
static void look_note(const struct look_word *w, const char *text)
{
	int n = (int)strlen(text), len;
	for (int o = 0; o < w->others; o++)
		if (look_starts(w->other[o], w->asked, w->asked_len)
		 && look_phrase(w->other[o], text, n, &len) >= 0) return;
	for (int o = 0; o < w->others; o++) {
		int at = look_phrase(w->other[o], text, n, &len);
		if (at < 0) continue;
		print("(looked for ");
		put(text + at, len);
		print(" because of ");
		put(w->asked, w->asked_len);
		print(")\n");
		return;
	}
}

static void look_show(int f)
{
	print("The manual does not say, but /proc/%s does:\n", look_file[f].name);
	for (int w = 0; w < look_words; w++) look_note(&look_word[w], look_file[f].text);
	look_explain(look_file[f].text);
	paper.as_is = 1;
	look_rows(look_file[f].text);
	paper.as_is = 0;
}

#endif
