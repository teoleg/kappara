/*
 * cmd/tellme.c -- answer questions about this system; also the teach command
 *
 *   tellme how much memory is free     one answer
 *   tellme                             keep asking, an empty line ends
 *   tellme -v ...                      also show the closest known questions
 *   teach                           asks for a question and its answer
 *   teach who am i = You are Ann.   the same on one line
 *   teach -l                        list what was taught here
 *
 * The answers are written by people, in models/ask/facts.txt.  The model
 * only decides which one is meant: tools/train-ask.py trained the layers of
 * the story model so that its state, averaged over the words of a question,
 * points in the same direction for questions with the same answer.  tellme takes the answer
 * of the known question whose direction is closest, helped a little by the
 * words they share, and fills in live numbers itself.  So it can pick the
 * wrong answer, but it cannot make up an address or a number.
 *
 * When no answer is close enough, or the question has a word that /proc has and
 * no known question has, it searches /proc and quotes it: see look.h.
 *
 * What teach learns goes to /home/taught, one record per question.
 */

#include <time.h>

#include "model.h"
#include "version.h"
#include "look.h"

#define STORY	"/usr/share/story/model.q8"	/* for the embedding */
#define TOKENS	"/usr/share/story/tokens.bin"
#define MODEL	"/usr/share/ask/model.ask"
#define TAUGHT	"/home/taught"

#define DIM		288
#define TOKENS_MAX	32	/* as in tools/train-ask.py */
#define KNOWN_MAX	4096
#define TAUGHT_MAX	60	/* a kfs file holds 32 KB */
#define TOK_NEWLINE	13

struct ask_header {
	char    magic[4];	/* "KKA1": see tools/train-ask.py */
	int32_t layers, dim, questions, text_bytes, sure, word_weight, spare;
	uint8_t made_from[32];
};

struct taught {
	char   question[80];
	char   answer[140];
	uint32_t made_by;	/* list only means something to this model */
	int8_t list[DIM];
};

struct known {
	const char   *question, *answer;	/* end at '\n' or NUL */
	const char   *only;	/* 0, or the question must have one of these */
	const int8_t *list;
};

static struct ask_header a;
static struct known  known[KNOWN_MAX];
static int           n_known, n_shipped;
static struct taught taught[TAUGHT_MAX];
static int           n_taught;
static float         list[DIM];		/* direction of the question asked */

/* ---- Files -------------------------------------------------------- */

static int line_len(const char *s)
{
	int n = 0;
	while (s[n] && s[n] != '\n' && s[n] != '\r') n++;
	return n;
}

/* Small letters, digits and single spaces, like tidy() in train-ask.py. */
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

static void add_known(const char *question, const char *answer, const int8_t *l)
{
	if (n_known == KNOWN_MAX) die("too many questions");
	known[n_known++] = (struct known){ question, answer, 0, l };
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
		if (len == 6 && !memcmp(p, "taught", 6)) return 1;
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

static void refresh_taught(void);

static void load(void)
{
	/* The shape and the embedding are the story model's.  Only the rows
	 * of the tokens asked about are read, not all 9 MB. */
	int fd = open(STORY, 0);
	if (fd < 0 || read(fd, &m, sizeof(m)) != (ssize_t)sizeof(m))
		die("cannot read the story model");
	close(fd);
	m.seq = TOKENS_MAX;
	check_shape();

	open_model(MODEL);
	memcpy(&a, next(sizeof(a)), sizeof(a));
	if (memcmp(a.magic, "KKA1", 4) || a.layers != m.layers || a.dim != m.dim
	 || m.dim != DIM || a.questions <= 0 || a.questions > KNOWN_MAX
	 || a.text_bytes <= 0)
		die("model.ask does not fit the story model");
	next_norms();
	next_layers();
	const int8_t *lists = next((long)a.questions * DIM);
	const char   *text  = next(a.text_bytes), *end = text + a.text_bytes;
	need_memory();
	load_tokens(TOKENS);

	const char *answer = 0, *only = 0;
	while (text < end && *text) {
		int n = line_len(text);
		if (*text == '=') {
			answer = text + 1;
			while (*answer == ' ') answer++;
			only = 0;
		} else if (*text == '?') {
			only = text + 1;
		} else if (n && *text != '#' && answer && n_known < a.questions) {
			add_known(text, answer, lists + (long)n_known * DIM);
			known[n_known - 1].only = only;
		}
		text += n;
		while (text < end && (*text == '\n' || *text == '\r')) text++;
	}
	if (n_known != a.questions) die("model.ask is damaged");
	n_shipped = n_known;

	load_taught();
	refresh_taught();
	for (int i = 0; i < n_taught; i++)
		add_known(taught[i].question, taught[i].answer, taught[i].list);
}

/* ---- Finding the answer ------------------------------------------- */

static void read_at(int fd, long at, void *buf, size_t n)
{
	if (lseek(fd, at, SEEK_SET) != at || read(fd, buf, n) != (ssize_t)n)
		die("cannot read the story model");
}

/* x[] = the embedding of token.  Its row is in pieces of 4 weights. */
static void embed_token(int fd, int token)
{
	long at = (long)sizeof(struct header) + 4L * (2 * m.layers + 1) * DIM;
	float scale;
	int8_t w[4];
	read_at(fd, at + 4L * token, &scale, sizeof(scale));
	at += 4L * m.vocab;
	for (int i = 0; i < DIM; i += 4) {
		read_at(fd, at + (long)i * m.vocab + 4L * token, w, sizeof(w));
		for (int j = 0; j < 4; j++) x[i + j] = scale * w[j];
	}
}

/* Read a tidied question; leaves its direction in list[], length 1. */
static void understand(const char *question)
{
	static int tok[PROMPT_MAX + 1];
	int n = encode(question, tok);
	if (n > TOKENS_MAX - 1) n = TOKENS_MAX - 1;
	tok[n++] = TOK_NEWLINE;

	int fd = open(STORY, 0);
	if (fd < 0) die("cannot read the story model");
	memset(list, 0, sizeof(list));
	for (int i = 0; i < n; i++) {
		embed_token(fd, tok[i]);
		run_layers(i);
		if (i == 0) continue;	/* the start mark says nothing */
		rmsnorm(x, x, w_rms_final);
		for (int j = 0; j < DIM; j++) list[j] += x[j];
	}
	close(fd);
	float ss = 0;
	for (int i = 0; i < DIM; i++) ss += list[i] * list[i];
	ss = 1.0f / __builtin_sqrtf(ss + 1e-12f);
	for (int i = 0; i < DIM; i++) list[i] *= ss;
}

static uint32_t model_id(void)
{
	uint32_t id;
	memcpy(&id, a.made_from, sizeof(id));
	return id;
}

/* Work out the list of a taught question. */
static void learn(struct taught *t)
{
	understand(t->question);
	for (int i = 0; i < DIM; i++)
		t->list[i] = (int8_t)vcvtns_s32_f32(list[i] * 127);
	t->made_by = model_id();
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

/* Where /home is a real disk, taught answers outlive the model. */
static void refresh_taught(void)
{
	int old = 0;
	for (int i = 0; i < n_taught; i++) {
		if (taught[i].made_by == model_id()) continue;
		learn(&taught[i]);
		old++;
	}
	if (old) save_taught();
}

/* Words count for more the fewer known questions have them. */
#define BUCKETS	16384
static uint16_t uses[BUCKETS];

static unsigned next_word(const char **s)
{
	while (**s == ' ') (*s)++;
	if (!**s) return BUCKETS;
	uint32_t h = 2166136261u;
	while (**s && **s != ' ') h = (h ^ (unsigned char)*(*s)++) * 16777619u;
	return (h ^ h >> 15) % BUCKETS;
}

/* The different words of a tidied question. */
static int words_of(const char *s, unsigned *out, int max)
{
	int n = 0;
	unsigned w;
	while (n < max && (w = next_word(&s)) != BUCKETS) {
		int i = 0;
		while (i < n && out[i] != w) i++;
		if (i == n) out[n++] = w;
	}
	return n;
}

/* Two files of models/ask, each with a NUL at the end. */
__asm__(".section .rodata\n"
	"proc_words: .incbin \"models/ask/proc-words.txt\"\n"
	"	.byte 0\n"
	"same_words: .incbin \"models/ask/same-words.txt\"\n"
	"	.byte 0\n"
	".previous");
extern const char proc_words[] __attribute__((visibility("hidden")));
extern const char same_words[] __attribute__((visibility("hidden")));

/* Every different word of the known questions and those two files. */
#define WORDS_MAX	4096
static struct { const char *s; int len; } vocab[WORDS_MAX];
static int      n_vocab;
static uint8_t  is_known[BUCKETS];

static void add_words(const char *s)
{
	static char pool[32768];
	static size_t used;
	while (*s) {
		const char *from = s;
		unsigned w = next_word(&s);
		while (*from == ' ') from++;
		size_t len = (size_t)(s - from);
		if (w == BUCKETS) return;
		if (is_known[w] || n_vocab == WORDS_MAX || used + len > sizeof(pool)) continue;
		is_known[w] = 1;
		vocab[n_vocab].s = memcpy(pool + used, from, len);
		vocab[n_vocab++].len = (int)len;
		used += len;
	}
}

static void add_file(const char *text)
{
	static char t[512];
	for (const char *l = text; *l; ) {
		int n = line_len(l);
		tidy(t, sizeof(t), l, n);
		if (*l != '#') add_words(t);
		l += n + (l[n] == '\n');
	}
}

/* The words of each known question, and how many questions have each. */
static unsigned word[KNOWN_MAX][8];
static uint8_t  count[KNOWN_MAX];

static void index_words(void)
{
	static char t[128];
	for (int i = 0; i < n_known; i++) {
		tidy(t, sizeof(t), known[i].question, line_len(known[i].question));
		count[i] = (uint8_t)words_of(t, word[i], 8);
		for (int j = 0; j < count[i]; j++) uses[word[i][j]]++;
		add_words(t);
	}
	add_file(same_words);
	add_file(proc_words);
}

/* How many letters to add, drop, change or swap to get from a to b. */
static int typos(const char *a, int n, const char *b, int m)
{
	int d[25][25];
	if (n > 24 || m > 24 || n - m > 2 || m - n > 2) return 9;
	for (int i = 0; i <= n; i++) d[i][0] = i;
	for (int j = 0; j <= m; j++) d[0][j] = j;
	for (int i = 1; i <= n; i++)
		for (int j = 1; j <= m; j++) {
			int k = d[i - 1][j - 1] + (a[i - 1] != b[j - 1]);
			if (d[i - 1][j] + 1 < k) k = d[i - 1][j] + 1;
			if (d[i][j - 1] + 1 < k) k = d[i][j - 1] + 1;
			if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1]
			    && d[i - 2][j - 2] + 1 < k) k = d[i - 2][j - 2] + 1;
			d[i][j] = k;
		}
	return d[n][m];
}

/*
 * Copy the tidied question with its typing mistakes repaired: a word seen
 * nowhere becomes the closest one that was, if that is close.  Returns how
 * many words stay unknown.  Says what it changed.
 */
static int repair(char *out, size_t size, const char *in)
{
	int unknown = 0;
	size_t n = 0;
	for (const char *s = in; *s; ) {
		const char *from = s;
		unsigned w = next_word(&s);
		while (*from == ' ') from++;
		int len = (int)(s - from), best = -1, least = 9;
		if (w == BUCKETS) break;
		const char *put = from;
		int put_len = len;
		if (len == 1 && *from == 'u') { put = "you"; put_len = 3; }
		else if (len == 2 && !memcmp(from, "ur", 2)) { put = "your"; put_len = 4; }
		else if (len > 3 && !is_known[w]) {
			for (int i = 0; i < n_vocab; i++) {
				int d = typos(from, len, vocab[i].s, vocab[i].len)
				      + (*from != vocab[i].s[0]);
				if (d < least) { least = d; best = i; }
			}
			if (least <= (len < 7 ? 1 : 2)) {
				put = vocab[best].s;
				put_len = vocab[best].len;
				/* Not worth a line: "levels" as "level". */
				int both = len < put_len ? len : put_len;
				if (memcmp(from, put, (size_t)both)
				 || (len > both ? from : put)[both] != 's') {
					printf("(reading ");
					fwrite(from, 1, (size_t)len, stdout);
					printf(" as ");
					fwrite(put, 1, (size_t)put_len, stdout);
					printf(")\n");
				}
			} else {
				unknown++;
			}
		}
		if (n + (size_t)put_len + 2 > size) break;
		if (n) out[n++] = ' ';
		memcpy(out + n, put, (size_t)put_len);
		n += (size_t)put_len;
	}
	out[n] = 0;
	return unknown;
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

static float weight(unsigned word)
{
	float u = uses[word] ? (float)uses[word] : 0.5f;
	float l = log1((float)n_known / u);
	return l * l;
}

static int same(const char *a, const char *b) { return strcmp(a, b) == 0; }

struct match { int known; float close; };

/* The BEST closest known questions, each with another answer. */
#define BEST 3
static struct match best[BEST];
#define UNKNOWN 0.2f	/* closeness that each unknown word costs */

static void keep(int i, float close)
{
	int at = 0;
	while (at < BEST - 1 && best[at].known >= 0
	       && known[best[at].known].answer != known[i].answer) at++;
	if (best[at].known >= 0 && close <= best[at].close) return;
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

/* Fill best[] for this tidied question. */
static void compare(const char *question)
{
	enum { W = 24 };
	static char t[128];
	unsigned mine[W];
	int equal = -1;

	for (int i = 0; i < BEST; i++) best[i] = (struct match){ -1, -9 };
	for (int i = 0; i < n_known; i++) {
		tidy(t, sizeof(t), known[i].question, line_len(known[i].question));
		if (same(t, question)) equal = i;	/* taught ones come last */
	}
	if (equal >= 0) {
		keep(equal, 9);
		return;
	}

	int n = words_of(question, mine, W);
	float all = 0;
	for (int i = 0; i < n; i++) all += weight(mine[i]);
	for (int i = 0; i < n_known; i++) {
		if (known[i].only && !has_one(question, known[i].only)) continue;
		float dot = 0, both = 0, its = 0;
		for (int j = 0; j < DIM; j++) dot += list[j] * known[i].list[j];
		for (int j = 0; j < count[i]; j++) {
			float w = weight(word[i][j]);
			its += w;
			for (int l = 0; l < n; l++)
				if (mine[l] == word[i][j]) both += w;
		}
		float c = dot / 127;
		if (both > 0)
			c += (float)a.word_weight / 1000 * both / __builtin_sqrtf(all * its);
		keep(i, c);
	}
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

static void say(const char *answer)
{
	int n = line_len(answer);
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
			putchar(answer[i++]);
		}
	}
	putchar('\n');
}

/* A question up to the end of its line, between two strings. */
static void show(const char *before, const char *line, const char *after)
{
	fwrite(before, 1, strlen(before), stdout);
	fwrite(line, 1, (size_t)line_len(line), stdout);
	fwrite(after, 1, strlen(after), stdout);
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

static int is_taught(const char *word) { return uses[next_word(&word)] != 0; }

/* ---- The two commands ---------------------------------------------- */

static void answer(const char *text, int verbose)
{
	char typed[128], question[160];
	tidy(typed, sizeof(typed), text, (int)strlen(text));
	if (!typed[0]) return;
	int unknown = repair(question, sizeof(question), typed);
	understand(question);
	compare(question);

	/* A word it never saw may be the one that matters: "fix nginx". */
	int sure = best[0].close - UNKNOWN * (float)unknown >= (float)a.sure / 1000;
	int file = -1;
	if (best[0].close < 9) {	/* not word for word a known one */
		look_load();
		file = look_find(text);
		if (sure && !look_new(is_taught)) file = -1;
	}
	if (file >= 0) {
		look_show(file);
	} else if (sure) {
		say(known[best[0].known].answer);
	} else {
		printf("I am not sure. Did you mean:\n");
		for (int i = 0; i < BEST && best[i].known >= 0; i++)
			show("  ", known[best[i].known].question, "\n");
	}
	for (int i = 0; verbose && i < BEST && best[i].known >= 0; i++) {
		const char *like = known[best[i].known].question;
		int c = (int)(best[i].close * 100);
		if (c < 0) c = 0;
		printf("[%d.%02d%s", c / 100, c % 100,
		       best[i].known >= n_shipped ? " taught" : "");
		show(" ", like, "]\n");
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
	char t[sizeof(taught[0].question)];
	tidy(t, sizeof(t), question, (int)strlen(question));
	while (*reply == ' ') reply++;
	if (!t[0] || !*reply) die("I need a question and an answer");
	if (strlen(reply) >= sizeof(taught[0].answer)) die("that answer is too long");

	int i = 0;
	while (i < n_taught && !same(taught[i].question, t)) i++;
	if (i == TAUGHT_MAX) die("full: 60 answers. Move some to models/ask/facts.txt");
	if (i == n_taught) n_taught++;

	memset(&taught[i], 0, sizeof(taught[i]));
	strcpy(taught[i].question, t);
	strcpy(taught[i].answer, reply);
	learn(&taught[i]);
	save_taught();
	printf("Learned. Now ask me: %s\n", t);
	return 0;
}

int main(int argc, char **argv, char **envp)
{
	static char text[256], reply[256];
	const char *slash = strrchr(argv[0], '/');
	int teaching = !strcmp(slash ? slash + 1 : argv[0], "teach");
	int verbose = 0, listing = 0, i = 1;

	prog = teaching ? "teach" : "tellme";
	if (i < argc && !strcmp(argv[i], teaching ? "-l" : "-v")) {
		if (teaching) listing = 1; else verbose = 1;
		i++;
	} else if (i < argc && argv[i][0] == '-') {
		printf(teaching ? "usage: teach [-l | question = answer]\n"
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
		/* In the format of facts.txt, ready to copy there. */
		load_taught();
		for (i = 0; i < n_taught; i++)
			printf("= %s\n%s\n", taught[i].answer, taught[i].question);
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

	has_sdot = (getauxval_from(envp, AT_HWCAP) & HWCAP_ASIMDDP) != 0;
	long before = free_kb();
	load();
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
