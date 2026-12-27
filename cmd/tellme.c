/*
 * cmd/tellme.c -- answer questions about this system; also man, teach and status
 *
 *   tellme how much memory is free     one answer
 *   tellme                             keep asking, an empty line ends
 *   tellme -v ...                      also show the closest paragraphs
 *   tellme -m ...                      ask the big model alone, without kappara's texts
 *   tellme -n ...                      show the notes that the big model would get
 *   teach                              asks for a question and its answer
 *   teach who am i = You are Ann.      the same on one line
 *   teach -l                           list what was taught here
 *   man                                list the manual pages
 *   man vi                             show one
 *   status                             the page about the state now: man status
 *
 * tellme looks for the text that is closest in meaning to the question.  It has
 * the pages of the manual (man/), with live numbers filled in, and everything
 * that the documents (docs/) and the comments in the source explain, which the
 * build collects.  So nobody lists the questions it can answer.  A language
 * model that knows English turns the question into a direction
 * (cmd/meaning.h); that of each text was worked out when kappara was built.
 * The words that both have count a little too.
 *
 * In the iPhone app there is a second, big model (cmd/bigmodel.h).  It writes the
 * answer itself from the texts that were found, when they hold the answer: see
 * ask_model() and cmd/wording.h.  Without it, or when they do not, tellme shows
 * the text itself.
 *
 * Some questions are about using a thing, which wants the manual, and some about
 * how it is made, which wants the source.  The model can tell those apart: see
 * compare().
 *
 * When the manual has nothing close, or the question has a word that /proc has
 * and the manual has not, it searches /proc and quotes it: see look.h.
 *
 * What teach learns goes to /home/taught2, one record per question.
 */

#include <sys/auxv.h>
#include <time.h>

#include "meaning.h"
#include "manual.h"
#include "version.h"
#include "paper.h"
#include "look.h"

#define MODEL	"/usr/share/minilm/model.q8"
#define MANUAL	"/usr/share/man/manual"
#define TAUGHT	"/home/taught2"

#define SURE		0.36f	/* closer than this is an answer */
#define NEARLY		0.30f	/* so is this, when no other page is near */
#define AHEAD		0.05f
#define CLOSEST		0.28f	/* worth showing, but not as the answer */
#define CERTAIN		0.45f	/* no need to look in /proc as well */
#define SURE_SOURCE	0.50f	/* there are far more texts to be close to by chance */
#define MAKING		0.20f	/* clearly about how it is made: no need for /proc */
#define SURE_TAUGHT	0.60f	/* two questions are closer than question and answer */
#define SURE_NOTES	0.63f	/* the texts hold the answer: the big model need not be asked */
#define USAGE		0.10f	/* less for how it works, when asked how to use it */
#define SHARED		0.10f	/* what sharing all words adds */
#define LEAD		0.10f	/* a sentence this much closer than the first leads */
#define NUMBER		0.20f	/* and one with a number, when asked for one */
#define TAUGHT_MAX	50	/* all of them are searched for each question */

struct taught {
	char   question[80];
	char   answer[140];
	uint32_t spare;
	int8_t list[MEANING_DIM];
};

static struct manual_header mhead;
static const struct entry *entry;	/* the texts: first those of the pages */
static const struct word  *word;
static const int8_t   *meanings;
static const struct part  *part;
static const int8_t   *part_meanings;
static const uint16_t *refs;
static const char     *texts;		/* what the offsets are in */
static struct taught taught[TAUGHT_MAX];
static int           n_taught;
static float         asked[MEANING_DIM] __attribute__((aligned(16)));

/* ---- Something to read while it thinks ---------------------------- */

static const char *const thoughts[] = {
	"Asking the kernel nicely",
	"Reading the manual, for once",
	"Waking up the scheduler",
	"Blaming the cache",
	"Looking under the stack",
	"Bribing the page allocator",
	"Untangling the STREAMS",
	"Rubbing two vnodes together",
	"Dividing the work, then waiting for core 3",
	"Dusting off a 1989 Unix book",
	"Chasing a lost interrupt",
	"Paging Doctor Fault",
	"Negotiating with the TLB",
	"Panicking, but only in user space",
	"Counting to 384 dimensions",
	"Feeding the zombies",
	"Looking for a spare semaphore",
	"Pretending this is hard",
	"Asking ps who is still awake",
	"Forking around",
	"Warming up your phone",
	"Teaching sand to think",
};
#define THOUGHTS	((int)(sizeof(thoughts) / sizeof(thoughts[0])))

static long now_ms(void)
{
	struct timespec ts = { 0, 0 };
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* On stderr, so that it stays out of a pipe. */
static void note(const char *s) { write(2, s, strlen(s)); }

static long thought_at, drawn_at;	/* 0: not thinking */

static void thinking(void)
{
	static int which = -1;
	static const char *const dots[] = { ".  ", ".. ", "..." };
	long now = now_ms();
	if (thought_at && now - drawn_at < 200) return;
	if (!thought_at || now - thought_at > 1800) {
		which = which < 0 ? (int)(now / 7 % THOUGHTS) : (which + 5) % THOUGHTS;
		thought_at = now ? now : 1;
	}
	drawn_at = now;
	char line[80];
	snprintf(line, sizeof(line), "\r\033[K%s%s", thoughts[which],
	         dots[now / 400 % 3]);
	note(line);
}

static void thought(void)
{
	if (thought_at) note("\r\033[K");
	thought_at = 0;
}

/* ---- Files -------------------------------------------------------- */

/* Has this folder got a file of this name?  Opening would do, but the kernel logs
 * failed opens. */
static int listed(const char *folder, const char *name)
{
	static char names[4096];
	long n = ls(folder, names, sizeof(names) - 1);
	int want = (int)strlen(name);
	if (n <= 0) return 0;
	names[n] = 0;
	for (const char *p = names; *p; ) {
		int len = line_len(p);
		if (len == want && !memcmp(p, name, (size_t)len)) return 1;
		p += len;
		while (*p == '\n' || *p == '\r') p++;
	}
	return 0;
}

static int taught_exists(void)
{
	return listed("/home", "taught2");
}

static void load_taught(void)
{
	if (!taught_exists()) return;
	int fd = open(TAUGHT, 0);
	if (fd < 0) return;
	size_t got = 0;
	for (;;) {
		ssize_t n = read(fd, (char *)taught + got, sizeof(taught) - got);
		if (n <= 0) break;
		got += (size_t)n;
	}
	close(fd);
	n_taught = (int)(got / sizeof(taught[0]));
	for (int i = 0; i < n_taught; i++) {
		taught[i].question[sizeof(taught[i].question) - 1] = 0;
		taught[i].answer[sizeof(taught[i].answer) - 1] = 0;
	}
}

static void save_taught(void)
{
	/* Records are only added or replaced, so the file never shrinks. */
	size_t size = (size_t)n_taught * sizeof(taught[0]), put = 0;
	if (!taught_exists()) creat(TAUGHT);
	int fd = open(TAUGHT, 0);
	while (fd >= 0 && put < size) {
		ssize_t n = write(fd, (const char *)taught + put, size - put);
		if (n <= 0) break;
		put += (size_t)n;
	}
	if (fd < 0 || close(fd) < 0 || put < size) die("cannot write " TAUGHT);
}

static void load_manual(void)
{
	open_model(MANUAL);
	memcpy(&mhead, next(sizeof(mhead)), sizeof(mhead));
	if (memcmp(mhead.magic, "KKH3", 4) || mhead.dim != MEANING_DIM
	 || mhead.passages <= 0 || mhead.passages > 100000 || mhead.from_pages < 0
	 || mhead.from_pages > mhead.passages || mhead.words <= 0
	 || mhead.words > 65535 || mhead.refs <= 0 || mhead.parts < 0 || mhead.text_bytes <= 0)
		die("the manual is damaged");
	entry    = next((long)mhead.passages * (long)sizeof(*entry));
	word     = next((long)mhead.words * (long)sizeof(*word));
	part     = next((long)mhead.parts * (long)sizeof(*part));
	meanings = next((mhead.passages + 1L) * MEANING_DIM);
	part_meanings = next((long)mhead.parts * MEANING_DIM);
	refs     = next(2L * mhead.refs);
	texts    = next(mhead.text_bytes);
	if (texts[mhead.text_bytes - 1]) die("the manual is damaged");
}

/* ---- Words -------------------------------------------------------- */

/* Other names for what is in /proc, with a NUL at the end. */
__asm__(".section .rodata\n"
	"proc_words: .incbin \"man/proc-words\"\n"
	"	.byte 0\n"
	".previous");
extern const char proc_words[] __attribute__((visibility("hidden")));

/* The word s[0..len) of the manual, documents and source, or -1. */
static int find_word(const char *s, int len)
{
	int lo = 0, hi = mhead.words - 1;
	while (lo <= hi) {
		int mid = (lo + hi) / 2;
		const char *w = texts + word[mid].text;
		int c = strncmp(w, s, (size_t)len);
		if (!c) c = w[len] != 0;
		if (!c) return mid;
		if (c < 0) lo = mid + 1; else hi = mid - 1;
	}
	return -1;
}

/* Is it spelled right?  A short word that is only in a few comments may be a
 * typing mistake here. */
static int is_known(const char *s, int len)
{
	int w = find_word(s, len);
	if (w < 0) return 0;
	return (word[w].flags & (WORD_PAGES | WORD_LISTED | WORD_OFTEN)) || len > 4;
}

/* ln(1 + a): split off the power of two, then a series. */
static float log1(float a)
{
	union { float f; uint32_t u; } b = { .f = 1.0f + a };
	int   e = (int)(b.u >> 23) - 127;
	b.u = (b.u & 0x7fffff) | 0x3f800000;
	float t = (b.f - 1) / (b.f + 1), z = t * t;
	return 0.69314718f * (float)e
	     + 2 * t * (1 + z * (1.0f/3 + z * (1.0f/5 + z * (1.0f/7 + z / 9))));
}

/* ---- Typing mistakes ----------------------------------------------- */

/* What people type on purpose. */
static const char *const shorter[][2] = {
	{ "u", "you" }, { "ur", "your" }, { "r", "are" }, { "y", "why" },
	{ "n", "and" }, { "2", "to" }, { "im", "i am" }, { "ive", "i have" },
	{ "idk", "i do not know" }, { "pls", "please" }, { "plz", "please" },
	{ "thx", "thanks" }, { "hw", "how" }, { "wat", "what" },
	{ "bout", "about" }, { "hv", "have" }, { "shud", "should" },
	{ "msg", "message" }, { "msgs", "messages" },
	{ "dir", "directory" }, { "dirs", "directories" },
	{ "whats", "what is" }, { "wheres", "where is" }, { "whos", "who is" },
	{ "cant", "can not" }, { "dont", "do not" }, { "doesnt", "does not" },
	{ "didnt", "did not" }, { "isnt", "is not" }, { "wont", "will not" },
};

/*
 * How far a typed word is from one that may have been meant, in hundredths of
 * a mistake.  Leaving a letter out and swapping two are the most common.
 */
static int typos(const char *a, int n, const char *b, int k)
{
	int d[25][25];
	if (n > 24 || k > 24 || n - k > 2 || k - n > 2) return 999;
	for (int i = 0; i <= n; i++) d[i][0] = 100 * i;
	for (int j = 0; j <= k; j++) d[0][j] = 75 * j;
	for (int i = 1; i <= n; i++)
		for (int j = 1; j <= k; j++) {
			int c = d[i - 1][j - 1] + (a[i - 1] != b[j - 1] ? 110 : 0);
			if (d[i - 1][j] + 100 < c) c = d[i - 1][j] + 100;
			if (d[i][j - 1] + 75 < c)  c = d[i][j - 1] + 75;
			if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1]
			    && d[i - 2][j - 2] + 75 < c) c = d[i - 2][j - 2] + 75;
			d[i][j] = c;
		}
	return d[n][k];
}

/* The word most likely meant by w, or 0.  Common words are likelier, and those
 * of the manual more so.  A mistake in the first letter is rare. */
static const char *meant(const char *w, int len, int *out_len)
{
	const char *best = 0;
	int least = 999, limit = len < 6 ? 110 : 190;

	int lo = 0, hi = mhead.words;	/* the first word with this letter */
	while (lo < hi) {
		int mid = (lo + hi) / 2;
		if (texts[word[mid].text] < w[0]) lo = mid + 1; else hi = mid;
	}
	for (int i = lo; i < mhead.words && texts[word[i].text] == w[0]; i++) {
		const char *s = texts + word[i].text;
		int k = (int)strlen(s);
		if (k < 3 || !(word[i].flags & (WORD_PAGES | WORD_LISTED | WORD_OFTEN)))
			continue;
		int d = typos(w, len, s, k);
		if (d > limit) continue;
		d += word[i].flags & WORD_PAGES ? -40 : 60;
		if (d < least) { least = d; best = s; *out_len = k; }
	}
	lo = 0; hi = mh.vocab;		/* the first token with it */
	while (lo < hi) {
		int mid = (lo + hi) / 2;
		if (m_token[mid][0] < w[0]) lo = mid + 1; else hi = mid;
	}
	for (int i = lo; i < mh.vocab && m_token[i][0] == w[0]; i++) {
		if (m_rank[i] >= 25000) continue;
		int k = (int)strlen(m_token[i]);
		if (k < 3) continue;
		int d = typos(w, len, m_token[i], k);
		if (d > limit) continue;
		if (m_rank[i] > 2000)
			d += (int)(30 * log1((float)m_rank[i] / 2000 - 1));
		if (d < least) { least = d; best = m_token[i]; *out_len = k; }
	}
	return best;
}

static char repaired[400];	/* what repair() did, to print later */

/* Copy the tidied question with short forms written out and typing mistakes
 * repaired. */
static void repair(char *out, size_t size, const char *in)
{
	size_t n = 0, said = 0;
	const char *w;
	repaired[0] = 0;
	for (int len; (w = next_word(&in, &len)); ) {
		const char *put = w;
		int put_len = len, letters = 1;
		for (int i = 0; i < len; i++)
			if (w[i] < 'a' || w[i] > 'z') letters = 0;
		for (size_t i = 0; i < sizeof(shorter) / sizeof(shorter[0]); i++)
			if ((int)strlen(shorter[i][0]) == len
			 && !memcmp(shorter[i][0], w, (size_t)len)) {
				put = shorter[i][1];
				put_len = (int)strlen(put);
			}
		if (put == w && letters && len > 2 && len <= 24
		 && !is_known(w, len) && find_token(w, len) < 0) {
			int l = 0;
			const char *m = meant(w, len, &l);
			if (m) {
				put = m;
				put_len = l;
				/* Not worth a line: "levels" as "level". */
				int both = len < l ? len : l;
				if ((memcmp(w, m, (size_t)both)
				  || (len > both ? w : m)[both] != 's')
				 && said + 64 < sizeof(repaired)) {
					char *r = repaired;
					strcpy(r + said, said ? ", " : "(reading ");
					said += strlen(r + said);
					memcpy(r + said, w, (size_t)len);
					memcpy(r + said + len, " as ", 4);
					memcpy(r + said + len + 4, m, (size_t)l);
					said += (size_t)(len + 4 + l);
					r[said] = 0;
				}
			}
		}
		if (n + (size_t)put_len + 2 > size) break;
		if (n) out[n++] = ' ';
		memcpy(out + n, put, (size_t)put_len);
		n += (size_t)put_len;
	}
	out[n] = 0;
	if (said) strcat(repaired, ")\n");
}

/* ---- Finding the answer ------------------------------------------- */

static int same(const char *a, const char *b) { return strcmp(a, b) == 0; }

/* The closest texts, best first: of the pages, one of each, and the others. */
#define BEST 8
struct match { int at; float close; };
static struct match page_best[BEST], other_best[BEST];

static void keep(struct match *best, int i, float close, int once)
{
	int at = 0;
	while (at < BEST - 1 && best[at].at >= 0
	       && !(once && entry[best[at].at].place == entry[i].place)) at++;
	if (best[at].at >= 0 && close <= best[at].close) return;
	for (; at > 0 && close > best[at - 1].close; at--) best[at] = best[at - 1];
	best[at] = (struct match){ i, close };
}

/* Has the tidied question one of the words of this line? */
static int has_one(const char *question, const char *words)
{
	int n = line_len(words);
	for (int i = 0; i < n; ) {
		int len = 0;
		while (i + len < n && words[i + len] != ' ') len++;
		for (const char *q = question; len && *q; ) {
			int k = 0;
			while (q[k] && q[k] != ' ') k++;
			if (k == len && !memcmp(q, words + i, (size_t)k)) return 1;
			q += k + (q[k] == ' ');
		}
		i += len + 1;
	}
	return 0;
}

static float closeness(const int8_t *l)
{
	v4 sum = v4_all(0);
	for (int j = 0; j < MEANING_DIM; j += 4)
		sum += V(asked + j) * (v4){ l[j], l[j + 1], l[j + 2], l[j + 3] };
	return v4_sum(sum) / 127;
}

static float about_making;	/* above 0: how is it made; below: how to use it */

/* A word says more the fewer texts have it. */
static float weight(int w)
{
	return w >= 0 && word[w].uses
	     ? log1((float)mhead.passages / (float)word[w].uses - 1) : 6;
}

/*
 * Fill page_best[] and other_best[] for this tidied question.  Returns how much
 * closer another text has to be than a page to be the better answer: there are
 * thirty times as many, so some are close by chance.  That is less for a
 * question about how something is made than for one about using it, and the
 * model can tell (see direction() in tools/index-manual.c).
 */
static float compare(const char *question)
{
	enum { W = 32 };
	int mine[W], n = 0, len;
	const char *w, *s = question;
	float all = 0, each[W];

	while (n < W && (w = next_stem(&s, &len))) {
		int id = find_word(w, len), i = 0;
		while (i < n && (id < 0 || mine[i] != id)) i++;
		if (i < n) continue;
		mine[n] = id;
		all += each[n++] = weight(id);
	}
	about_making = closeness(meanings + (long)mhead.passages * MEANING_DIM);
	for (int i = 0; i < BEST; i++)
		page_best[i] = other_best[i] = (struct match){ -1, -9 };
	for (int i = 0; i < mhead.passages; i++) {
		const struct entry *e = &entry[i];
		if (e->only == ONLY_TITLE) continue;
		if (e->only >= 0 && !has_one(question, texts + e->only)) continue;
		float both = 0;
		for (const uint16_t *r = refs + e->refs, *end = r + e->n_refs; r < end; r++)
			for (int l = 0; l < n; l++)
				if (mine[l] == *r) both += each[l];
		keep(i < mhead.from_pages ? page_best : other_best, i,
		     closeness(meanings + (long)i * MEANING_DIM)
		     + (all > 0 ? SHARED * both / all : 0)
		     - (e->only == EXPLAINS && about_making < 0 ? USAGE : 0), i < mhead.from_pages);
	}
	/* One without a subject, like "what can you do", is about tellme: the
	 * first paragraph of its page. */
	for (int i = 0; !n && i < mhead.from_pages; i++)
		if (!strncmp(texts + entry[i].place, "tellme ", 7)
		 && entry[i].only != ONLY_TITLE) {
			keep(page_best, i, 1, 1);
			break;
		}
	float ahead = 0.2f - 0.5f * about_making;
	return ahead < -0.05f ? -0.05f : ahead > 0.3f ? 0.3f : ahead;
}

/* The taught question that is meant, or -1. */
static int find_taught(const char *typed, const char *question, float *close)
{
	int at = -1;
	*close = 0;
	for (int i = 0; i < n_taught; i++) {
		float c = same(taught[i].question, typed)
		       || same(taught[i].question, question) ? 9 : closeness(taught[i].list);
		if (c >= *close) { *close = c; at = i; }
	}
	return at;
}

/* ---- Live values --------------------------------------------------- */

static char proc[8192];

static const char *read_proc(const char *path)
{
	size_t n = 0;
	int fd = open(path, 0);
	if (fd >= 0) {
		ssize_t r;
		while (n < sizeof(proc) - 1
		    && (r = read(fd, proc + n, sizeof(proc) - 1 - n)) > 0)
			n += (size_t)r;
		close(fd);
	}
	proc[n] = 0;
	return proc;
}

/* Step to the next line that is not a comment; 0 at the end. */
static const char *next_line(const char *s)
{
	do {
		s += line_len(s);
		while (*s == '\n' || *s == '\r') s++;
	} while (*s == '#');
	return *s ? s : 0;
}

/* The number after `label` in a /proc file, or 0. */
static long number(const char *path, const char *label)
{
	const char *p = strstr(read_proc(path), label);
	if (!p) return 0;
	p += strlen(label);
	while (*p == ' ') p++;
	return atol(p);
}

static long free_kb(void) { return number("/proc/meminfo", "pmm_free_KiB:"); }

static long own_kb;		/* memory that tellme itself takes */

/* Column i of a table row, counted from 0, or "". */
static void column(const char *l, int i, char out[24])
{
	int n = 0;
	for (;; i--) {
		while (*l == ' ') l++;
		if (i == 0) break;
		while (*l > ' ') l++;
	}
	while (l[n] > ' ' && n < 23) { out[n] = l[n]; n++; }
	out[n] = 0;
}

/* Add to a list with commas, as far as there is room.  Returns its length. */
static size_t more_of(char *out, size_t size, size_t n, const char *what)
{
	size_t need = strlen(what) + 2;
	if (n + need >= size) return n;
	return n + (size_t)snprintf(out + n, size - n, "%s%s", n ? ", " : "", what);
}

static void value(const char *name, int len, char *out, size_t size)
{
	#define IS(s) (len == (int)sizeof(s) - 1 && !memcmp(name, s, sizeof(s) - 1))
	if (IS("free_mb")) {
		snprintf(out, size, "%ld", (free_kb() + own_kb) / 1024);
	} else if (IS("total_mb")) {
		snprintf(out, size, "%ld", number("/proc/meminfo", "ram_total_KiB:") / 1024);
	} else if (IS("version")) {
		snprintf(out, size, "%s", KAPPARA_VERSION);
	} else if (IS("uptime")) {
		struct timespec ts = { 0, 0 };
		clock_gettime(CLOCK_MONOTONIC, &ts);
		long s = ts.tv_sec, n = s < 120 ? s : s < 7200 ? s / 60 : s / 3600;
		snprintf(out, size, "%ld %s%s", n,
		         s < 120 ? "second" : s < 7200 ? "minute" : "hour",
		         n == 1 ? "" : "s");
	} else if (IS("ip") || IS("network")) {
		int state = IS("network");
		snprintf(out, size, state ? "not ready, because it has no IP address yet"
		                          : "not set yet");
		for (const char *l = read_proc("/proc/netif"); (l = next_line(l)); ) {
			char name[24], up[24], ip[24];
			column(l, 0, name);
			column(l, 1, up);
			column(l, 3, ip);
			/* The second table, about traffic, has a number there. */
			if (!strchr(ip, '.') || !strncmp(ip, "127.", 4)) continue;
			if (state) snprintf(out, size, "%s, with the IP address %s on %s",
			                    strcmp(up, "UP") ? "down" : "up", ip, name);
			else snprintf(out, size, "%s", ip);
			break;
		}
	} else if (IS("threads")) {
		int n = 0;
		for (const char *l = read_proc("/proc/ps"); (l = next_line(l)); ) {
			while (*l == ' ') l++;
			if (*l >= '0' && *l <= '9') n++;
		}
		snprintf(out, size, "%d", n);
	} else if (IS("programs")) {
		/* Those in user mode, without the shells and this one, tellme or man. */
		size_t n = 0;
		char class[24], program[24];
		for (const char *l = read_proc("/proc/ps"); (l = next_line(l)); ) {
			column(l, 3, class);
			column(l, 5, program);
			if (strcmp(class, "TS") || !strncmp(program, "user-init", 9)
			 || !strcmp(program, prog)) continue;
			n = more_of(out, size, n, program);
		}
		if (!n) snprintf(out, size, "none");
	} else if (IS("busy")) {
		/* This program is always one of them: leave it out. */
		int busy = 0;
		char state[24], program[24];
		for (const char *l = read_proc("/proc/cpuload"); (l = next_line(l)); ) {
			column(l, 1, state);
			column(l, 4, program);
			if (!strcmp(state, "BUSY") && strcmp(program, prog)) busy++;
		}
		snprintf(out, size, "%d", busy);
	} else if (IS("disks")) {
		size_t n = 0;
		char row[24], where[24], total[24], left[24], text[120];
		for (const char *l = read_proc("/proc/mounts"); (l = next_line(l)); ) {
			column(l, 1, row);
			if (strcmp(row, "on")) continue;
			column(l, 2, where);
			column(l, 5, total);
			column(l, 7, left);
			snprintf(text, sizeof(text), "%s with %s of %s KB free", where, left, total);
			n = more_of(out, size, n, text);
		}
		if (!n) snprintf(out, size, "none");
	} else if (IS("neighbours")) {
		size_t n = 0;
		char ip[24], mac[24], text[60];
		for (const char *l = read_proc("/proc/arp"); (l = next_line(l)); ) {
			column(l, 0, ip);
			column(l, 1, mac);
			if (ip[0] < '1' || ip[0] > '9') continue;
			snprintf(text, sizeof(text), "%s (%s)", ip, mac);
			n = more_of(out, size, n, text);
		}
		if (!n) snprintf(out, size, "none");
	} else if (IS("connections")) {
		size_t n = 0;
		char state[24], port[24], peer[24], text[60];
		for (const char *l = read_proc("/proc/tcp"); (l = next_line(l)); ) {
			column(l, 0, state);
			column(l, 1, port);
			column(l, 2, peer);
			if (strcmp(state, "ESTABLISHED")) continue;
			snprintf(text, sizeof(text), "%s to port %s here", peer, port);
			n = more_of(out, size, n, text);
		}
		if (!n) snprintf(out, size, "none");
	} else if (IS("drivers")) {
		/* The registry comes first in the file, one name per line.  The heading
		 * of the next list ends it. */
		int n = 0;
		for (const char *l = read_proc("/proc/streams"); (l = next_line(l)); ) {
			if (*l == ' ') n++;
			else if (n) break;
		}
		snprintf(out, size, "%d", n);
	} else if (IS("cores")) {
		snprintf(out, size, "%ld", number("/proc/cpuload", "cores online:"));
	} else if (IS("ports")) {
		size_t n = 0;
		out[0] = 0;
		for (const char *l = read_proc("/proc/tcp"); (l = next_line(l)); ) {
			if (strncmp(l, "LISTEN", 6)) continue;
			const char *p = l + 6;
			while (*p == ' ') p++;
			int port = atoi(p);
			n += (size_t)snprintf(out + n, size - n, "%s%d%s", n ? ", " : "",
			        port, port == 21 ? " (ftp)" : port == 23 ? " (telnet)" : "");
			if (n + 24 > size) break;
		}
		if (!n) snprintf(out, size, "none");
	} else {
		/* Not one of ours: leave it as written. */
		if ((size_t)len > size - 2) len = (int)size - 2;
		out[0] = '$';
		memcpy(out + 1, name, (size_t)len);
		out[len + 1] = 0;
	}
	#undef IS
}

/* Copy a text with the live values filled in, in one line.  Returns its length. */
static int fill(char *out, int size, const char *answer, int n)
{
	int to = 0;
	for (int i = 0; i < n && to < size - 1; ) {
		int len = 0;
		if (answer[i] == '$')
			while (i + 1 + len < n && (answer[i + 1 + len] == '_'
			    || (answer[i + 1 + len] >= 'a' && answer[i + 1 + len] <= 'z')))
				len++;
		if (len) {
			value(answer + i + 1, len, out + to, (size_t)(size - to));
			to += (int)strlen(out + to);
			i += 1 + len;
		} else {
			/* The terminal breaks the lines where it has to. */
			out[to++] = answer[i] == '\n' ? ' ' : answer[i];
			i++;
		}
	}
	out[to] = 0;
	return to;
}

/* Print a text with the live values filled in, without the end of the line. */
static void say_part(const char *answer, int n)
{
	static char line[4096];
	put(line, fill(line, sizeof(line), answer, n));
}

static void say(const char *answer, int n)
{
	say_part(answer, n);
	put_char('\n');
}

/* A paragraph of a page that is shown as a whole.  Headings are bold. */
static void say_paragraph(const char *s, int n)
{
	while (n && (s[n - 1] == '\n' || s[n - 1] == ' ')) n--;
	if (n < PAPER_WIDTH && !memchr(s, '.', (size_t)n)) paper.pen = PEN_BOLD;
	say(s, n);
	paper.pen = PEN_PLAIN;
}

/* ---- Searching /proc ----------------------------------------------- */

static void look_load(void)
{
	static char names[1024], text[65536];
	size_t used = 0;
	long n = ls("/proc", names, sizeof(names) - 1);
	look_files = 0;
	look_groups = proc_words;
	names[n > 0 ? n : 0] = 0;
	for (const char *p = names; *p && look_files < LOOK_FILES; ) {
		struct look_file *f = &look_file[look_files];
		char path[32];
		int len = line_len(p);
		if (len > 0 && len < (int)sizeof(f->name)) {
			memcpy(f->name, p, (size_t)len);
			f->name[len] = 0;
			snprintf(path, sizeof(path), "/proc/%s", f->name);
			size_t got = strlen(read_proc(path));
			if (used + got + 1 > sizeof(text)) break;
			f->text = memcpy(text + used, proc, got + 1);
			used += got + 1;
			look_files++;
		}
		p += len;
		while (*p == '\n' || *p == '\r') p++;
	}
}

static int in_manual(const char *s)
{
	int w = find_word(s, (int)strlen(s));
	return w >= 0 && (word[w].flags & WORD_PAGES);
}

/* Say what became of a question: /proc/tellme counts it, and the dashboard of the iPhone
 * app shows how often the model answered and how often the manual's text was shown
 * (docs/PROCFS.md).  The words are those of uts/os/fs/procfs.c. */
static void count_as(const char *what)
{
	int fd = open("/proc/tellme", 1);
	if (fd < 0) return;
	if (write(fd, what, strlen(what)) < 0) { }
	close(fd);
}

#include "wording.h"

/* ---- The commands -------------------------------------------------- */

/* The first name of a page. */
static int name_len(const char *page)
{
	int len;
	next_name(&page, &len);
	return len;
}

/* The answers from best to worst, for "more". */
static struct match ranked[2 * BEST];
static int n_ranked, shown;

static int asks_number;

/* "how many", "how much": is the answer a number? */
static int number_asked(const char *question)
{
	const char *w;
	for (int len, how = 0; (w = next_word(&question, &len)); ) {
		char t[8] = "";
		memcpy(t, w, (size_t)(len < 7 ? len : 7));
		if (how && has_one(t, "many much long big large fast often")) return 1;
		how = len == 3 && !memcmp(w, "how", 3);
	}
	return 0;
}

static int has_number(const char *s, int len)
{
	for (int i = 0; i < len; i++)
		if (s[i] == '$' || (s[i] >= '0' && s[i] <= '9' && (!i || s[i - 1] == ' ')))
			return 1;
	return 0;
}

/* Print a paragraph of a page.  When one of its sentences is clearly closer to the
 * question than the first one, start with that: the answer to "is there swap" is
 * the last sentence of the paragraph about memory.  What comes first is bold when it is
 * the main part of the answer. */
static void show_page_text(const struct entry *e, int main_part)
{
	int from = 0, to, best;
	while (from < mhead.parts && part[from].text < e->text) from++;
	for (to = from; to < mhead.parts && part[to].text < e->text + e->len; to++) ;
	best = from;
	float first = 0, most = 0;
	for (int i = from; i < to; i++) {
		float close = closeness(part_meanings + (long)i * MEANING_DIM);
		if (asks_number && has_number(texts + part[i].text, part[i].len)) close += NUMBER;
		if (i == from) first = most = close;
		else if (close > most && close > first + LEAD) { most = close; best = i; }
	}
	paper.pen = main_part ? PEN_BOLD : PEN_PLAIN;
	if (from == to) {
		say(texts + e->text, e->len);
		paper.pen = PEN_PLAIN;
		return;
	}
	say_part(texts + part[best].text, part[best].len);
	paper_word();
	paper.pen = PEN_PLAIN;
	if (best == to - 1) put_char(' ');	/* there is none at the very end */
	for (int i = from; i < to; i++)
		if (i != best) say_part(texts + part[i].text, part[i].len);
	put_char('\n');
}

/* Where the text of a page begins. */
static int first_text(const char *page)
{
	struct paragraph p;
	return next_paragraph(page + line_len(page), &p) ? (int)(p.text - texts) : -1;
}

/* Print a whole page.  Paragraphs for certain questions only are left out. */
static void show_all(const char *page)
{
	struct paragraph p;
	const char *s = page + line_len(page);
	for (int n = 0; (s = next_paragraph(s, &p)); ) {
		if (p.only) continue;
		if (n++) {
			put_char('\n');
			say_paragraph(p.text, p.len);
			continue;
		}
		/* What it is in one sentence. */
		int k = 0;
		while (k < p.len && !(p.text[k] == '.' && (k + 1 == p.len || p.text[k + 1] <= ' '))) k++;
		if (k < p.len) k++;
		paper.pen = PEN_BOLD;
		say_part(p.text, k);
		paper_word();
		paper.pen = PEN_PLAIN;
		say(p.text + k, p.len - k);
	}
}

/* How something works takes more than a paragraph: for a question about the subject
 * as a whole, show the whole page. */
static int whole_page(int i)
{
	return i < mhead.from_pages && about_making > 0 && !asks_number
	    && entry[i].text == first_text(texts + entry[i].place);
}

/* Returns 1 when it was a whole page. */
static int show(int i, int main_part)
{
	const struct entry *e = &entry[i];
	const char *place = texts + e->place;
	int whole = whole_page(i);
	if (i < mhead.from_pages) {
		if (whole) show_all(place);
		else show_page_text(e, main_part);
		paper.pen = PEN_GREY;
		print("(man ");
		put(place, name_len(place));
	} else {
		put(texts + e->text, e->len);
		put_char('\n');
		paper.pen = PEN_GREY;
		print("(%s", place);
	}
	print(")\n");
	paper.pen = PEN_PLAIN;
	return whole;
}

/* A question that is closer to the title of a page than to any of its paragraphs
 * is about the whole subject: give it the first one. */
static void broad(struct match *m)
{
	for (int i = 0; m->at >= 0 && i < mhead.from_pages; i++)
		if (entry[i].only == ONLY_TITLE && entry[i].place == entry[m->at].place
		 && closeness(meanings + (long)i * MEANING_DIM) > m->close)
			m->at = i;
}

static char last[200];		/* the last question, tidied */

/* Show the next best answer to the last question. */
static void more(void)
{
	paper_open();
	if (shown < n_ranked && ranked[shown].close >= SURE / 2) show(ranked[shown++].at, 1);
	else print("That is all I have on it.\n");
	paper_close();
}

/* Text i was shown: more() must not repeat it. */
static void was_shown(int i)
{
	int k = shown;
	while (k < n_ranked && ranked[k].at != i) k++;
	if (k == n_ranked) return;
	for (; k > shown; k--) ranked[k] = ranked[k - 1];
	ranked[shown++].at = i;
}

/* Name the place that a text comes from. */
static void show_place(int i, const char *before)
{
	const char *place = texts + entry[i].place;
	paper.pen = PEN_GREY;
	print("(%s", before);
	if (i < mhead.from_pages) {
		print("man ");
		put(place, name_len(place));
	} else {
		print("%s", place);
	}
	print(")\n");
	paper.pen = PEN_PLAIN;
}

/* ---- The notes for the big model ----------------------------------- */

#define NOTE_PAGE	1900	/* characters of the page around the best paragraph */
#define NOTE_OTHER	500	/* of another paragraph */
#define NOTE_SOURCE	450	/* of a text from the source */
#define NOTE_SHORT	24	/* up to here it is a heading */
#define NOTE_PARTS	128	/* paragraphs of a page */

static char noted[NOTES_MAX + 1];
static int  noted_len;
static int  noting;		/* tellme -n: show the notes and do not ask the model */

/* Add a text in one line, with the live values, up to `most` characters. */
static void note_text(const char *text, int len, int most)
{
	static char line[4096];
	int n = fill(line, sizeof(line), text, len);
	if (n > most) {
		n = most;
		while (n && (line[n] & 0xC0) == 0x80) n--;	/* not in the middle of a letter */
	}
	while (n && line[n - 1] == ' ') n--;
	if (noted_len + n > NOTES_MAX) n = NOTES_MAX - noted_len;
	memcpy(noted + noted_len, line, (size_t)n);
	noted[noted_len += n] = 0;
}

/* Add these letters as they are. */
static void note_plain(const char *s, int n)
{
	if (noted_len + n > NOTES_MAX) n = NOTES_MAX - noted_len;
	memcpy(noted + noted_len, s, (size_t)n);
	noted[noted_len += n] = 0;
}

/* Say where the next text is from.  Texts are a line apart. */
static void note_place(int i)
{
	const char *place = texts + entry[i].place;
	int page = i < mhead.from_pages;
	if (noted_len) note_plain("\n\n", 2);
	if (page) note_plain("Manual, page ", 13);
	note_plain(place, page ? name_len(place) : line_len(place));
	note_plain(": ", 2);
}

/* The paragraph of a page with those before and after it, as many as fit: the answer
 * to "how" and "why" is often in the next one. */
static void note_page(int i)
{
	static struct paragraph p[NOTE_PARTS];
	const struct entry *e = &entry[i];
	const char *title = texts + e->place;
	int n = 0, best = 0;
	if (line_len(title) > NOTE_SHORT) p[n++] = (struct paragraph){ title, 0, line_len(title) };
	for (const char *s = title + line_len(title); n < NOTE_PARTS && (s = next_paragraph(s, &p[n])); ) {
		if (p[n].len <= NOTE_SHORT) continue;
		if (p[n].text == texts + e->text) best = n;
		n++;
	}
	note_place(i);
	if (!n) {
		note_text(texts + e->text, e->len, NOTE_PAGE);
		return;
	}
	int from = best, to = best, size = p[best].len;
	for (int more = 1; more; ) {
		int before = from - 1, after = to + 1;
		more = 0;
		if (before >= 0 && size + p[before].len <= NOTE_PAGE) { size += p[from = before].len; more = 1; }
		if (after < n && size + p[after].len <= NOTE_PAGE) { size += p[to = after].len; more = 1; }
	}
	for (int k = from; k <= to; k++) {
		if (k > from && noted_len < NOTES_MAX) noted[noted_len++] = ' ';
		note_text(p[k].text, p[k].len, NOTE_PAGE);
	}
}

/* What the model gets to read: the part of the page around the best paragraph, the best
 * paragraphs of two other pages, and two texts from the source. */
static void make_notes(void)
{
	noted_len = 0;
	noted[0] = 0;
	for (int k = 0; k < 3 && page_best[k].at >= 0; k++) {
		if (!k) {
			note_page(page_best[k].at);
			continue;
		}
		note_place(page_best[k].at);
		note_text(texts + entry[page_best[k].at].text, entry[page_best[k].at].len, NOTE_OTHER);
	}
	for (int k = 0; k < 2 && other_best[k].at >= 0; k++) {
		note_place(other_best[k].at);
		note_text(texts + entry[other_best[k].at].text, entry[other_best[k].at].len, NOTE_SOURCE);
	}
}

/* Let the big model answer from the notes, when they hold the answer.  Returns what
 * big_answer() does. */
static int ask_model(const char *question)
{
	float close = page_best[0].close > other_best[0].close ? page_best[0].close
	                                                       : other_best[0].close;
	big_asked = NOT_ASKED;
	if ((page_best[0].at < 0 && other_best[0].at < 0) || !big_start()) return NOT_ASKED;
	make_notes();
	return big_asked = big_answer(question, noted, close >= SURE_NOTES);
}

/* Name the places of the notes under an answer, so that it can be checked. */
static void show_notes_places(void)
{
	paper.pen = PEN_GREY;
	put_char('(');
	for (int k = 0, any = 0; k < 5; k++) {
		int i = k < 3 ? page_best[k].at : other_best[k - 3].at;
		if (i < 0) continue;
		const char *place = texts + entry[i].place;
		if (any++) print("; ");
		if (i < mhead.from_pages) {
			print("man ");
			put(place, name_len(place));
		} else {
			put(place, line_len(place));
		}
	}
	print(")\n");
	paper.pen = PEN_PLAIN;
}

/* tellme -n: what the big model would get to read for this question, and whether it would
 * be asked first if that holds the answer.  The model itself is not asked. */
static void show_notes(int any)
{
	float close = page_best[0].close > other_best[0].close ? page_best[0].close
	                                                       : other_best[0].close;
	int c = close > 0 ? (int)(close * 100) : 0;
	thought();
	if (!any) {
		print("The model gets no notes for this question.\n");
	} else {
		make_notes();
		put(noted, noted_len);
		put_char('\n');
		paper.pen = PEN_GREY;
		print("(closeness %d.%02d: %s)\n", c / 100, c % 100, close >= SURE_NOTES
		      ? "the search is sure, the model would answer at once"
		      : "the model would be asked first whether these notes answer the question");
		paper.pen = PEN_PLAIN;
	}
	paper_close();
}

static void answer(const char *text, int verbose)
{
	char typed[200], question[256], line[256];

	/* "tellme about vi" and "tellme me about vi" read as "tell me about vi". */
	snprintf(line, sizeof(line), "%s%s", !strncmp(text, "me ", 3) ? "tell "
	         : !strncmp(text, "about ", 6) ? "tell me " : "", text);
	tidy(typed, sizeof(typed), line, (int)strlen(line));
	strcpy(last, typed);
	if (!typed[0]) return;
	thinking();
	paper_open();
	repair(question, sizeof(question), typed);
	meaning(asked, question, (int)strlen(question));
	float ahead = compare(question);
	asks_number = number_asked(question);
	broad(&page_best[0]);

	/* Merge the two lists. */
	n_ranked = shown = 0;
	for (int p = 0, o = 0; p < BEST || o < BEST; ) {
		struct match a = p < BEST ? page_best[p] : (struct match){ -1, -9 };
		struct match b = o < BEST ? other_best[o] : (struct match){ -1, -9 };
		b.close -= ahead;
		if (a.at < 0 && b.at < 0) break;
		if (b.at < 0 || (a.at >= 0 && a.close >= b.close)) { ranked[n_ranked++] = a; p++; }
		else { ranked[n_ranked] = b; ranked[n_ranked++].close += ahead; o++; }
	}

	float page = page_best[0].close, close;
	int   t = find_taught(typed, question, &close), file = -1;
	int   sure_page  = page >= SURE || (page >= NEARLY
	                   && page - page_best[1].close >= AHEAD);
	int   sure_other = other_best[0].close >= SURE_SOURCE;
	int   other = sure_other && ranked[0].at >= mhead.from_pages;
	if (t >= 0 && (close < SURE_TAUGHT || close <= ranked[0].close)) t = -1;
	if (t < 0 && !(other && about_making > MAKING)) {
		look_load();
		file = look_find(text);
		if (sure_page && (page >= CERTAIN || !look_new(in_manual))) file = -1;
	}
	int first = -1, second = -1, done = NOT_ASKED;
	if (sure_page || sure_other) {
		/* When only one kind is close enough, that one.  When both kinds are
		 * sure, the other follows, unless the question is clearly not
		 * about that kind. */
		first = other || !sure_page ? other_best[0].at : page_best[0].at;
		int page_first = first < mhead.from_pages;
		if (sure_page && sure_other && (page_first ? about_making > MAKING / 2
		                                : about_making <= MAKING))
			second = (page_first ? other_best : page_best)[0].at;
	}
	/* The big model, for a question that has texts to show at all. */
	int notes = t < 0 && file < 0 && (first >= 0 || page >= SURE / 2);
	if (noting) {
		show_notes(notes);
		return;
	}
	if (notes) done = ask_model(question);
	int answered = done == ANSWERED || done == CUT;
	thought();

	if (file < 0 && !answered) {	/* /proc is searched as typed */
		paper.pen = PEN_GREY;
		print("%s", repaired);
		paper.pen = PEN_PLAIN;
	}
	if (t >= 0) {
		paper.pen = PEN_BOLD;
		say(taught[t].answer, (int)strlen(taught[t].answer));
	} else if (file >= 0) {
		look_show(file);
	} else if (done == ANSWERED) {
		show_notes_places();	/* "more" shows the texts */
	} else if (first >= 0) {
		if (answered) put_char('\n');
		int whole = show(first, !answered) || answered;
		was_shown(first);
		/* After a whole page or an answer, only where the second is; "more" shows it. */
		if (second >= 0 && whole) {
			show_place(second, "see also ");
		} else if (second >= 0) {
			put_char('\n');
			show(second, 0);
			was_shown(second);
		}
	} else if (page >= SURE / 2) {
		int i = 0;
		if (page >= CLOSEST) {
			if (answered) put_char('\n');
			else print("I am not sure. This is the closest I found:\n");
			show(page_best[0].at, 0);
			was_shown(page_best[0].at);
			print("\nOr is it on one of these pages?\n");
			i = 1;
		} else {
			print("I am not sure. Is it on one of these pages?\n");
		}
		for (; i < 3 && page_best[i].at >= 0; i++) {
			const char *title = texts + entry[page_best[i].at].place;
			print("  man ");
			put(title, line_len(title));
			put_char('\n');
		}
	} else {
		print("I do not know that. I only know about this system.\n"
		       "Type man for a list of what I can explain.\n");
	}
	paper_close();
	count_as(t >= 0 ? "taught" : file >= 0 ? "live" : done == ANSWERED ? "model"
	         : done == CUT ? "cut" : first < 0 && page < SURE / 2 ? "none"
	         : done == NOT_HELD ? "declined" : done == NOT_KNOWN ? "unknown"
	         : done == NOT_WORDED ? "stopped" : "text");
	paper.as_is = 1;
	for (int i = 0; verbose && i < 2 * 3; i++) {
		struct match m = i < 3 ? page_best[i] : other_best[i - 3];
		if (m.at < 0) continue;
		int c = m.close > 0 ? (int)(m.close * 100) : 0;
		const char *place = texts + entry[m.at].place;
		print("[%d.%02d ", c / 100, c % 100);
		put(place, i < 3 ? name_len(place) : line_len(place));
		print(": ");
		put(texts + entry[m.at].text, entry[m.at].len > 70 ? 70 : entry[m.at].len);
		print("]\n");
	}
	if (verbose && big_asked) big_times();
	if (verbose) print("[%s it is made]\n", about_making > 0 ? "how" : "using it, not how");
	paper.as_is = 0;
}

/* One line from the terminal; 0 when there is none. */
static int read_line(const char *prompt, char *buf, int size)
{
	print("%s", prompt);
	paper_flush();
	paper.x = 0;		/* Enter goes to the next line */
	if (!fgets(buf, size, stdin)) return 0;
	buf[line_len(buf)] = 0;
	return buf[0] != 0;
}

/* Returns 0 when it has learned it. */
static int teach(const char *question, const char *reply)
{
	char t[sizeof(taught[0].question)], r[256];
	tidy(t, sizeof(t), question, (int)strlen(question));
	while (*reply == ' ') reply++;
	if (!t[0] || !*reply) die("I need a question and an answer");
	if (strlen(reply) >= sizeof(taught[0].answer)) {
		print("That is too long. I can keep %d letters.\n",
		       (int)sizeof(taught[0].answer) - 1);
		return 1;
	}

	int i = 0;
	while (i < n_taught && !same(taught[i].question, t)) i++;
	if (i == TAUGHT_MAX) die("full: 50 answers. Put some in a page in man/");
	if (i == n_taught) n_taught++;

	thinking();
	memset(&taught[i], 0, sizeof(taught[i]));
	strcpy(taught[i].question, t);
	strcpy(last, t);
	strcpy(taught[i].answer, reply);
	repair(r, sizeof(r), t);
	meaning(asked, r, (int)strlen(r));
	for (int j = 0; j < MEANING_DIM; j++)
		taught[i].list[j] = (int8_t)__builtin_rintf(asked[j] * 127);
	save_taught();
	thought();
	return 0;
}

/* Show a page.  no_command is the name that was asked for, when the page is about a
 * subject and nothing of that name can be typed: every page begins with "name - what
 * it is", and who then types the name gets "command not found". */
static void show_page(const char *page, const char *no_command)
{
	const char *s = page + line_len(page);
	struct paragraph p;
	paper.pen = PEN_BOLD;
	put(page, line_len(page));
	put_char('\n');
	paper.pen = PEN_PLAIN;
	if (no_command) print("A page to read. There is no command %s.\n", no_command);
	while ((s = next_paragraph(s, &p))) {
		put_char('\n');
		say_paragraph(p.text, p.len);
	}
}

/* Print the titles of some pages; returns the first page after them. */
static const char *list_pages(const char *p, int n)
{
	paper.indent = 6;
	for (; n > 0; n--, p += strlen(p) + 1) {
		print("  ");
		put(p, line_len(p));
		put_char('\n');
	}
	paper.indent = 0;
	return p;
}

/* Is there a program of this name?  The shell looks in these two folders. */
static int is_program(const char *name)
{
	return listed("/bin", name) || listed("/usr/bin", name);
}

static int man(const char *name)
{
	const char *p = texts;
	if (!*name) {
		print("Commands:\n");
		p = list_pages(p, mhead.commands);
		print("\nAbout the system. These are not commands, only pages to read:\n");
		list_pages(p, mhead.pages - mhead.commands);
		print("\nman and a name shows a page: man vi, man memory.\n");
		return 0;
	}
	for (int i = 0; i < mhead.pages; i++, p += strlen(p) + 1) {
		const char *t = p, *w;
		for (int len; (w = next_name(&t, &len)); )
			if ((size_t)len == strlen(name) && !memcmp(w, name, (size_t)len)) {
				/* The pages of commands come first.  One about a subject can
				 * name a program as well: "ftp, ftpd". */
				show_page(p, i < mhead.commands || is_program(name) ? NULL : name);
				return 0;
			}
	}
	print("There is no page about %s. Type man for a list.\n", name);
	return 1;
}

int main(int argc, char **argv, char **envp)
{
	static char text[256], reply[256];
	const char *slash = strrchr(argv[0], '/');
	prog = slash ? slash + 1 : argv[0];
	int teaching = same(prog, "teach"), reading = same(prog, "man");
	int state = same(prog, "status");	/* status is man status */
	int verbose = 0, listing = 0, alone = 0, i = 1;
	paper_start();
	if (state && argc > 1) {
		print("usage: status\n");
		return 1;
	}

	if (i < argc && !reading && !teaching && same(argv[i], "-m")) {
		alone = 1;
		i++;
	} else if (i < argc && !reading && !teaching && same(argv[i], "-n")) {
		noting = 1;
		i++;
	} else if (i < argc && !reading && same(argv[i], teaching ? "-l" : "-v")) {
		if (teaching) listing = 1; else verbose = 1;
		i++;
	} else if (i < argc && argv[i][0] == '-') {
		print(teaching ? "usage: teach [-l | question = answer]\n"
		       : reading ? "usage: man [page]\n"
		                 : "usage: tellme [-v | -m | -n] [question]\n");
		return 1;
	}
	size_t len = 0;
	for (; i < argc; i++) {
		size_t w = strlen(argv[i]);
		if (len + w + 2 > sizeof(text)) die("that is too long");
		if (len) text[len++] = ' ';
		memcpy(text + len, argv[i], w);
		len += w;
	}

	if (listing) {
		load_taught();
		for (i = 0; i < n_taught; i++)
			print("%s = %s\n", taught[i].question, taught[i].answer);
		if (!n_taught) print("Nothing taught yet.\n");
		return 0;
	}
	if (teaching) {
		char *eq = strchr(text, '=');
		if (eq) {
			*eq = 0;
			strcpy(reply, eq + 1);
		} else if (len || !read_line("Question: ", text, sizeof(text))
		        || !read_line("Answer:   ", reply, sizeof(reply))) {
			die("nothing learned. Try: teach who am i = You are my friend.");
		}
	}

	long before = free_kb();
	load_manual();
	if (reading || state) {
		own_kb = before - free_kb();
		return man(state ? "status" : text);
	}
	has_sve  = (getauxval_from(envp, AT_HWCAP) & HWCAP_SVE) != 0;
	has_sdot = (getauxval_from(envp, AT_HWCAP) & HWCAP_ASIMDDP) != 0;
	unsigned long cap2 = getauxval_from(envp, AT_HWCAP2);
	has_sve2 = has_sve && (cap2 & HWCAP2_SVE2) && (cap2 & HWCAP2_SVEI8MM);
	if (alone) {
		if (!big_start()) die("this version has no big model");
		if (len) {
			big_alone(text);
			count_as("alone");
		} else while (read_line("? ", text, sizeof(text)) && text[0]) {
			big_alone(text);
			count_as("alone");
		}
		return 0;
	}
	if (len) thinking();
	meaning_tick = thinking;
	meaning_load(MODEL);
	load_taught();
	own_kb = before - free_kb();

	if (teaching) {
		if (teach(text, reply)) return 1;
		print("Learned. Now ask me: %s\n", last);
		return 0;
	}
	if (len) {
		answer(text, verbose);
		return 0;
	}
	print("Ask me about this system. more shows another text on it, and an empty"
	       " line ends.\n");
	while (read_line("? ", text, sizeof(text)))
		if (n_ranked && same(text, "more")) more();
		/* "tellme ..." typed at this prompt */
		else answer(!strncmp(text, "tellme ", 7) ? text + 7 : text, verbose);
	return 0;
}
