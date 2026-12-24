/*
 * cmd/tellme.c -- answer questions about this system; also man and teach
 *
 *   tellme how much memory is free     one answer
 *   tellme                             keep asking, an empty line ends
 *   tellme -v ...                      also show the closest paragraphs
 *   teach                              asks for a question and its answer
 *   teach who am i = You are Ann.      the same on one line
 *   teach -l                           list what was taught here
 *   man                                list the manual pages
 *   man vi                             show one
 *
 * tellme shows the paragraph of the manual (man/) that is closest in meaning to
 * the question, and fills in live numbers itself.  Nobody lists the questions
 * it can answer.  A language model that knows English turns the question into a
 * direction (cmd/meaning.h); that of each paragraph was worked out when kappara
 * was built.  The words that both have count a little too.  So tellme can show
 * the wrong paragraph, but it cannot make up an answer.
 *
 * When none is close enough, or the question has a word that /proc has and
 * the manual has not, it searches /proc and quotes it: see look.h.
 *
 * What teach learns goes to /home/taught2, one record per question.
 */

#include <sys/auxv.h>
#include <time.h>

#include "meaning.h"
#include "manual.h"
#include "version.h"
#include "look.h"

#define MODEL	"/usr/share/minilm/model.q8"
#define MANUAL	"/usr/share/man/manual"
#define TAUGHT	"/home/taught2"

#define SURE		0.36f	/* closer than this is an answer */
#define NEARLY		0.30f	/* so is this, when no other page is near */
#define AHEAD		0.05f
#define CERTAIN		0.45f	/* no need to look in /proc as well */
#define SURE_TAUGHT	0.60f	/* two questions are closer than question and answer */
#define SHARED		0.10f	/* what sharing all words adds */
#define PARAGRAPHS_MAX	1000
#define TAUGHT_MAX	50	/* a kfs file holds 32 KB */

struct taught {
	char   question[80];
	char   answer[140];
	uint32_t spare;
	int8_t list[MEANING_DIM];
};

static struct manual_header mhead;
static struct paragraph para[PARAGRAPHS_MAX];
static const int8_t *para_list;
static int           n_para;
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
	"Doing the work of eight cores with one",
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

/* Print the first n characters of s. */
static void put(const char *s, int n) { fwrite(s, 1, (size_t)n, stdout); }

/* ---- Files -------------------------------------------------------- */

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

/* Has /home got it?  Opening would do, but the kernel logs failed opens. */
static int taught_exists(void)
{
	static char names[4096];
	long n = ls("/home", names, sizeof(names) - 1);
	if (n <= 0) return 0;
	names[n] = 0;
	for (const char *p = names; *p; ) {
		int len = line_len(p);
		if (len == 7 && !memcmp(p, "taught2", 7)) return 1;
		p += len;
		while (*p == '\n' || *p == '\r') p++;
	}
	return 0;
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

static const char *pages, *pages_end;

static void load_manual(void)
{
	open_model(MANUAL);
	memcpy(&mhead, next(sizeof(mhead)), sizeof(mhead));
	if (memcmp(mhead.magic, "KKH1", 4) || mhead.dim != MEANING_DIM
	 || mhead.paragraphs <= 0 || mhead.paragraphs > PARAGRAPHS_MAX
	 || mhead.text_bytes <= 0)
		die("the manual is damaged");
	para_list = next((long)mhead.paragraphs * MEANING_DIM);
	pages     = next(mhead.text_bytes);
	pages_end = pages + mhead.text_bytes;
	if (pages_end[-1]) die("the manual is damaged");
	for (const char *page = pages; page < pages_end; page += strlen(page) + 1) {
		const char *s = page + line_len(page);
		struct paragraph p;
		while ((s = next_paragraph(s, &p))) {
			if (n_para == mhead.paragraphs) die("the manual is damaged");
			p.page = page;
			para[n_para++] = p;
		}
	}
	if (n_para != mhead.paragraphs) die("the manual is damaged");
}

/* ---- Words -------------------------------------------------------- */

/* Two files of man/, each with a NUL at the end. */
__asm__(".section .rodata\n"
	"proc_words: .incbin \"man/proc-words\"\n"
	"	.byte 0\n"
	"tech_words: .incbin \"man/tech-words\"\n"
	"	.byte 0\n"
	".previous");
extern const char proc_words[] __attribute__((visibility("hidden")));
extern const char tech_words[] __attribute__((visibility("hidden")));

#define BUCKETS	16384

/* The next word of a tidied text, or 0. */
static const char *next_word(const char **s, int *len)
{
	while (**s == ' ') (*s)++;
	const char *from = *s;
	while (**s && **s != ' ') (*s)++;
	*len = (int)(*s - from);
	return *len ? from : 0;
}

static unsigned hash(const char *s, int len)
{
	uint32_t h = 2166136261u;
	for (int i = 0; i < len; i++) h = (h ^ (unsigned char)s[i]) * 16777619u;
	return (h ^ h >> 15) % BUCKETS;
}

/* The words of the manual and those two files. */
#define WORDS_MAX	4096
static struct { const char *s; int len; int manual; } vocab[WORDS_MAX];
static int     n_vocab;
static uint8_t is_known[BUCKETS];	/* 1: in the lists, 2: in the manual */

static void add_words(const char *s, int manual)
{
	static char pool[32768];
	static size_t used;
	const char *w;
	for (int len; (w = next_word(&s, &len)); ) {
		uint8_t *k = &is_known[hash(w, len)];
		if (*k) continue;
		if (n_vocab == WORDS_MAX || used + (size_t)len > sizeof(pool)) return;
		*k = manual ? 2 : 1;
		vocab[n_vocab].s = memcpy(pool + used, w, (size_t)len);
		vocab[n_vocab].manual = manual;
		vocab[n_vocab++].len = len;
		used += (size_t)len;
	}
}

static void add_file(const char *text)
{
	static char t[512];
	for (const char *l = text; *l; ) {
		int n = line_len(l);
		tidy(t, sizeof(t), l, n);
		if (*l != '#') add_words(t, 0);
		l += n + (l[n] == '\n');
	}
}

/* Words that say nothing about the subject. */
static const char skip[] =
	" a the an is are was do does did you i me my it its to of in on for with"
	" and or how what which who where when why can could would should this that"
	" there here if so be been have has not no use get please want need know"
	" tell show see one some any from at as by about right now am will ";

/* The different words of a tidied text that say something, without endings. */
static int words_of(const char *s, unsigned *out, int max)
{
	int n = 0, len;
	const char *w;
	while (n < max && (w = next_word(&s, &len))) {
		char t[26];
		if (len <= 24) {
			t[0] = ' ';
			memcpy(t + 1, w, (size_t)len);
			t[len + 1] = 0;
			const char *at = strstr(skip, t);
			if (at && at[len + 1] == ' ') continue;
		}
		if (len > 4) {
			if (!memcmp(w + len - 3, "ing", 3)) len -= 3;
			else if (!memcmp(w + len - 2, "ed", 2)
			      || !memcmp(w + len - 2, "es", 2)) len -= 2;
			else if (w[len - 1] == 's') len--;
		}
		unsigned h = hash(w, len);
		int i = 0;
		while (i < n && out[i] != h) i++;
		if (i == n) out[n++] = h;
	}
	return n;
}

#define PARA_WORDS	80
static uint16_t uses[BUCKETS];		/* paragraphs that have this word */
static unsigned para_word[PARAGRAPHS_MAX][PARA_WORDS];
static uint8_t  para_words[PARAGRAPHS_MAX];

static void index_words(void)
{
	static char t[4096];
	for (int i = 0; i < n_para; i++) {
		int title = line_len(para[i].page);
		tidy(t, sizeof(t), para[i].page, title);
		size_t n = strlen(t);
		t[n++] = ' ';
		tidy(t + n, sizeof(t) - n, para[i].text, para[i].len);
		add_words(t, 1);
		para_words[i] = (uint8_t)words_of(t, para_word[i], PARA_WORDS);
		for (int j = 0; j < para_words[i]; j++) uses[para_word[i][j]]++;
	}
	add_file(proc_words);
	add_file(tech_words);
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

	for (int i = 0; i < n_vocab; i++) {
		if (vocab[i].len < 3 || vocab[i].s[0] != w[0]) continue;
		int d = typos(w, len, vocab[i].s, vocab[i].len);
		if (d > limit) continue;
		d += vocab[i].manual ? -40 : 60;
		if (d < least) { least = d; best = vocab[i].s; *out_len = vocab[i].len; }
	}
	int lo = 0, hi = mh.vocab;	/* the first token with this letter */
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
		 && !is_known[hash(w, len)] && find_token(w, len) < 0) {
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

/* The closest paragraphs, each of another page. */
#define BEST 3
static struct match { int para; float close; } best[BEST];

static void keep(int i, float close)
{
	int at = 0;
	while (at < BEST - 1 && best[at].para >= 0
	       && para[best[at].para].page != para[i].page) at++;
	if (best[at].para >= 0 && close <= best[at].close) return;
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

/* A word says more the fewer paragraphs have it. */
static float weight(unsigned word)
{
	return uses[word] ? log1((float)n_para / (float)uses[word] - 1) : 4;
}

/* Fill best[] for this tidied question.  One without a subject, like "what can
 * you do", is about tellme: the first paragraph of its page. */
static void compare(const char *question)
{
	enum { W = 32 };
	unsigned mine[W];
	int n = words_of(question, mine, W);
	float all = 0;

	for (int i = 0; i < n; i++) all += weight(mine[i]);
	for (int i = 0; i < BEST; i++) best[i] = (struct match){ -1, -9 };
	for (int i = 0; i < n_para; i++) {
		if (para[i].only && !has_one(question, para[i].only)) continue;
		float both = 0;
		for (int l = 0; l < n; l++)
			for (int j = 0; j < para_words[i]; j++)
				if (mine[l] == para_word[i][j]) {
					both += weight(mine[l]);
					break;
				}
		keep(i, closeness(para_list + (long)i * MEANING_DIM)
		        + (all > 0 ? SHARED * both / all : 0));
	}
	for (int i = 0; !n && i < n_para; i++)
		if (!strncmp(para[i].page, "tellme ", 7)) {
			keep(i, 1);
			break;
		}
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

static void value(const char *name, int len, char *out, size_t size)
{
	#define IS(s) (len == (int)sizeof(s) - 1 && !memcmp(name, s, sizeof(s) - 1))
	if (IS("free_mb")) {
		snprintf(out, size, "%ld", (free_kb() + own_kb) / 1024);
	} else if (IS("version")) {
		snprintf(out, size, "%s", KAPPARA_VERSION);
	} else if (IS("uptime")) {
		struct timespec ts = { 0, 0 };
		clock_gettime(CLOCK_MONOTONIC, &ts);
		long s = ts.tv_sec, n = s < 120 ? s : s < 7200 ? s / 60 : s / 3600;
		snprintf(out, size, "%ld %s%s", n,
		         s < 120 ? "second" : s < 7200 ? "minute" : "hour",
		         n == 1 ? "" : "s");
	} else if (IS("ip")) {
		snprintf(out, size, "not set yet");
		for (const char *l = read_proc("/proc/netif"); (l = next_line(l)); ) {
			char f[5][24];
			const char *p = l;
			for (int i = 0; i < 5; i++) {
				int n = 0;
				while (*p == ' ') p++;
				while (*p > ' ' && n < 23) f[i][n++] = *p++;
				f[i][n] = 0;
			}
			if (f[3][0] < '1' || f[3][0] > '9' || !strncmp(f[3], "127.", 4))
				continue;
			snprintf(out, size, "%s", f[3]);
			break;
		}
	} else if (IS("threads")) {
		int n = 0;
		for (const char *l = read_proc("/proc/ps"); (l = next_line(l)); ) {
			while (*l == ' ') l++;
			if (*l >= '0' && *l <= '9') n++;
		}
		snprintf(out, size, "%d", n);
	} else if (IS("drivers")) {
		/* The registry comes first in the file, one name per line. */
		int n = 0;
		for (const char *l = read_proc("/proc/streams"); (l = next_line(l)); ) {
			if (!strncmp(l, "open streams", 12)) break;
			if (*l == ' ') n++;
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

/* Print a text with the live values filled in. */
static void say(const char *answer, int n)
{
	for (int i = 0; i < n; ) {
		int len = 0;
		char v[160];
		if (answer[i] == '$')
			while (i + 1 + len < n && (answer[i + 1 + len] == '_'
			    || (answer[i + 1 + len] >= 'a' && answer[i + 1 + len] <= 'z')))
				len++;
		if (len) {
			value(answer + i + 1, len, v, sizeof(v));
			printf("%s", v);
			i += 1 + len;
		} else {
			/* The terminal breaks the lines where it has to. */
			putchar(answer[i] == '\n' ? ' ' : answer[i]);
			i++;
		}
	}
	putchar('\n');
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

static int in_manual(const char *word)
{
	return is_known[hash(word, (int)strlen(word))] == 2;
}

/* ---- The commands -------------------------------------------------- */

static int name_len(const char *page) { return (int)(strstr(page, " - ") - page); }

static void answer(const char *text, int verbose)
{
	char typed[200], question[256];
	tidy(typed, sizeof(typed), text, (int)strlen(text));
	if (!typed[0]) return;
	thinking();
	repair(question, sizeof(question), typed);
	meaning(asked, question, (int)strlen(question));
	compare(question);

	float close;
	int   t = find_taught(typed, question, &close), file = -1;
	int   sure = best[0].close >= SURE || (best[0].close >= NEARLY
	             && best[0].close - best[1].close >= AHEAD);
	if (t >= 0 && (close < SURE_TAUGHT || close <= best[0].close)) t = -1;
	if (t < 0) {
		look_load();
		file = look_find(text);
		if (sure && (best[0].close >= CERTAIN || !look_new(in_manual)))
			file = -1;
	}
	thought();

	if (file < 0) printf("%s", repaired);	/* /proc is searched as typed */
	if (t >= 0) {
		say(taught[t].answer, (int)strlen(taught[t].answer));
	} else if (file >= 0) {
		look_show(file);
	} else if (sure) {
		const struct paragraph *p = &para[best[0].para];
		say(p->text, p->len);
		printf("(man ");
		put(p->page, name_len(p->page));
		printf(")\n");
	} else if (best[0].close >= SURE / 2) {
		printf("I am not sure. Is it on one of these pages?\n");
		for (int i = 0; i < BEST && best[i].para >= 0; i++) {
			const char *page = para[best[i].para].page;
			printf("  man ");
			put(page, line_len(page));
			putchar('\n');
		}
	} else {
		printf("I do not know that. I only know about this system.\n"
		       "Type man for a list of what I can explain.\n");
	}
	for (int i = 0; verbose && i < BEST && best[i].para >= 0; i++) {
		const struct paragraph *p = &para[best[i].para];
		int c = best[i].close > 0 ? (int)(best[i].close * 100) : 0;
		printf("[%d.%02d ", c / 100, c % 100);
		put(p->page, name_len(p->page));
		printf(": ");
		put(p->text, line_len(p->text));
		printf("]\n");
	}
}

/* One line from the terminal; 0 when there is none. */
static int read_line(const char *prompt, char *buf, int size)
{
	printf("%s", prompt);
	fflush(stdout);
	if (!fgets(buf, size, stdin)) return 0;
	buf[line_len(buf)] = 0;
	return buf[0] != 0;
}

static int teach(const char *question, const char *reply)
{
	char t[sizeof(taught[0].question)], r[256];
	tidy(t, sizeof(t), question, (int)strlen(question));
	while (*reply == ' ') reply++;
	if (!t[0] || !*reply) die("I need a question and an answer");
	if (strlen(reply) >= sizeof(taught[0].answer)) die("that answer is too long");

	int i = 0;
	while (i < n_taught && !same(taught[i].question, t)) i++;
	if (i == TAUGHT_MAX) die("full: 50 answers. Put some in a page in man/");
	if (i == n_taught) n_taught++;

	thinking();
	memset(&taught[i], 0, sizeof(taught[i]));
	strcpy(taught[i].question, t);
	strcpy(taught[i].answer, reply);
	repair(r, sizeof(r), t);
	meaning(asked, r, (int)strlen(r));
	for (int j = 0; j < MEANING_DIM; j++)
		taught[i].list[j] = (int8_t)__builtin_rintf(asked[j] * 127);
	save_taught();
	thought();
	printf("Learned. Now ask me: %s\n", t);
	return 0;
}

static void show_page(const char *page)
{
	const char *s = page + line_len(page);
	struct paragraph p;
	put(page, line_len(page));
	putchar('\n');
	while ((s = next_paragraph(s, &p))) {
		putchar('\n');
		say(p.text, p.len);
	}
}

static int man(const char *name)
{
	int len = (int)strlen(name), found = 0;
	if (!len) {
		for (const char *p = pages; p < pages_end; p += strlen(p) + 1) {
			put(p, line_len(p));
			putchar('\n');
		}
		printf("\nType man and one of these names.\n");
		return 0;
	}
	for (const char *p = pages; p < pages_end; p += strlen(p) + 1)
		if (name_len(p) == len && !memcmp(p, name, (size_t)len)) {
			show_page(p);
			return 0;
		}
	/* A command that is explained on another page: tail is on head. */
	for (int i = 0; i < n_para && !found; i++) {
		const char *s = para[i].text;
		for (int at = 0; at + len < para[i].len && !found; at++)
			found = !memcmp(s + at, name, (size_t)len) && s[at + len] == ' '
			     && (at == 0 || !memcmp(s + at - 2, ". ", 2)
			         || (at > 1 && !memcmp(s + at - 2, ".\n", 2)));
		if (found) show_page(para[i].page);
	}
	if (found) return 0;
	printf("There is no page about %s. Type man for a list.\n", name);
	return 1;
}

int main(int argc, char **argv, char **envp)
{
	static char text[256], reply[256];
	const char *slash = strrchr(argv[0], '/');
	prog = slash ? slash + 1 : argv[0];
	int teaching = same(prog, "teach"), reading = same(prog, "man");
	int verbose = 0, listing = 0, i = 1;

	if (i < argc && !reading && same(argv[i], teaching ? "-l" : "-v")) {
		if (teaching) listing = 1; else verbose = 1;
		i++;
	} else if (i < argc && argv[i][0] == '-') {
		printf(teaching ? "usage: teach [-l | question = answer]\n"
		       : reading ? "usage: man [page]\n"
		                 : "usage: tellme [-v] [question]\n");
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
			printf("%s = %s\n", taught[i].question, taught[i].answer);
		if (!n_taught) printf("Nothing taught yet.\n");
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
	if (reading) {
		own_kb = before - free_kb();
		return man(text);
	}
	has_sdot = (getauxval_from(envp, AT_HWCAP) & HWCAP_ASIMDDP) != 0;
	if (len) thinking();
	meaning_tick = thinking;
	meaning_load(MODEL);
	load_taught();
	own_kb = before - free_kb();
	index_words();

	if (teaching) return teach(text, reply);
	if (len) {
		answer(text, verbose);
		return 0;
	}
	printf("Ask me about this system. An empty line ends.\n");
	while (read_line("? ", text, sizeof(text))) answer(text, verbose);
	return 0;
}
