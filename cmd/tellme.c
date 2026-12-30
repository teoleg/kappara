/*
 * cmd/tellme.c -- answer questions about this system; also man, teach and status
 *
 *   tellme how much memory is free     one answer
 *   tellme                             keep asking, an empty line ends
 *   tellme -v ...                      also show the pieces that were found, and how long
 *                                      each step took
 *   tellme -n ...                      show the pieces that the model would get, and do not
 *                                      ask it about them
 *   tellme -m ...                      ask the model alone, without kappara's texts
 *   teach                              asks for a question and its answer
 *   teach who am i = You are Ann.      the same on one line
 *   teach -l                           list what was taught here
 *   man                                list the manual pages
 *   man vi                             show one
 *   status                             the page about the state now: man status
 *
 * tellme gives the question to the language model as it was typed (ADR-0028).  No code here
 * reads its words: there is no list of words, no rule of spelling, and no limit that decides
 * what a question is about.
 *
 * What the model knows of kappara it reads at that moment: the pages of the manual (man/),
 * with live numbers filled in, README.md, the documents (docs/) and the source code.  They
 * were cut into pieces by length when kappara was built, and the model made an index of
 * them: for each piece the tokens that it finds most likely to begin the one word to search
 * the piece by (cmd/manual.h, tools/index-manual.c).  For a question the model gives such
 * tokens too.
 * tellme takes the pieces that share the most with them, which is arithmetic
 * (find_nearest()).  The model gets them as its notes, and the question after them, and
 * answers: answer(), and cmd/wording.h for what it is asked.  Every question goes this one
 * way (ADR-0029).
 *
 * Without a language model tellme cannot answer, and says so.  man needs none.
 *
 * What teach learns goes to /home/taught3, one record for a question.  The model reads it as
 * a piece like those of the manual.
 */

#include <sys/auxv.h>
#include <time.h>

#include "manual.h"
#include "version.h"
#include "paper.h"

#define MANUAL		"/usr/share/man/manual"
#define INDEX		"/usr/share/man/index"
#define TAUGHT		"/home/taught3"
#define TAUGHT_MAX	50	/* the model reads each of them once */

/* What teach was told, and what the model made of it: as an entry of the index (manual.h). */
struct taught {
	char     question[80];
	char     answer[140];
	uint64_t key;		/* of what the model read; 0: it has not read it yet */
	int32_t  token[MODEL_LIKELY];
	float    score[MODEL_LIKELY];
};

static struct manual_header mhead;
static const struct manual_piece *mpiece;
static const char *texts;		/* what the offsets are in; the pages come first */
static int         pages_end;		/* the pieces of the pages are before this place */
static const struct index_entry *entries;
static int        *entry_of;		/* for each piece its entry in the index, or -1 */
static struct taught taught[TAUGHT_MAX];
static int           n_taught;

static int same(const char *a, const char *b) { return strcmp(a, b) == 0; }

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
	"Weighing 128 likely words",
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

/* Read a file whole.  Returns how many bytes there were, `size` at most. */
static size_t read_file(const char *path, void *to, size_t size)
{
	size_t got = 0;
	int fd = open(path, 0);
	if (fd < 0) return 0;
	for (ssize_t n; got < size && (n = read(fd, (char *)to + got, size - got)) > 0; )
		got += (size_t)n;
	close(fd);
	return got;
}

static void load_taught(void)
{
	if (listed("/home", "taught3")) {
		n_taught = (int)(read_file(TAUGHT, taught, sizeof(taught)) / sizeof(taught[0]));
	} else if (listed("/home", "taught2")) {
		/* From a kappara before ADR-0028: the same questions and answers, and after each
		 * what stood for its meaning then.  The model reads them when it is next asked. */
		static struct { char question[80], answer[140], meaning[388]; } old[TAUGHT_MAX];
		n_taught = (int)(read_file("/home/taught2", old, sizeof(old)) / sizeof(old[0]));
		for (int i = 0; i < n_taught; i++) {
			memcpy(taught[i].question, old[i].question, sizeof(old[i].question));
			memcpy(taught[i].answer, old[i].answer, sizeof(old[i].answer));
		}
	}
	for (int i = 0; i < n_taught; i++) {
		taught[i].question[sizeof(taught[i].question) - 1] = 0;
		taught[i].answer[sizeof(taught[i].answer) - 1] = 0;
	}
}

/* Returns 0 when it could not be written. */
static int save_taught(void)
{
	/* Records are only added or replaced, so the file never shrinks. */
	size_t size = (size_t)n_taught * sizeof(taught[0]), put = 0;
	if (!listed("/home", "taught3")) creat(TAUGHT);
	int fd = open(TAUGHT, 0);
	while (fd >= 0 && put < size) {
		ssize_t n = write(fd, (const char *)taught + put, size - put);
		if (n <= 0) break;
		put += (size_t)n;
	}
	return fd >= 0 && close(fd) >= 0 && put == size;
}

static void load_manual(void)
{
	open_model(MANUAL);
	memcpy(&mhead, next(sizeof(mhead)), sizeof(mhead));
	if (memcmp(mhead.magic, "KKH4", 4) || mhead.pages <= 0 || mhead.commands < 0
	 || mhead.commands > mhead.pages || mhead.pieces < 0 || mhead.pieces > 1000000
	 || mhead.text_bytes <= 0)
		die("the manual is damaged");
	mpiece = next((long)mhead.pieces * (long)sizeof(*mpiece));
	texts  = next(mhead.text_bytes);
	if (texts[mhead.text_bytes - 1]) die("the manual is damaged");
}

/* The index of the pieces, and for each piece where its entry is.  A piece without an entry
 * is not found: the model had not read it when this kappara was built
 * (tools/index-manual.c).  The entries are in the order of their keys. */
static void load_index(void)
{
	struct index_header h;
	const char *p = texts, *end = texts + mhead.text_bytes;
	for (int i = 0; i < mhead.pages && p < end; i++) p += strlen(p) + 1;
	pages_end = (int)(p - texts);

	open_model(INDEX);
	memcpy(&h, next(sizeof(h)), sizeof(h));
	if (memcmp(h.magic, "KAPINDEX", 8) || h.version != INDEX_VERSION
	 || h.likely != MODEL_LIKELY || h.entries > 10000000)
		die("the index of the manual is damaged");
	entries  = next((long)h.entries * (long)sizeof(*entries));
	entry_of = need(((size_t)mhead.pieces + 1) * sizeof(*entry_of));
	for (int i = 0; i < mhead.pieces; i++) {
		const struct manual_piece *m = &mpiece[i];
		if (m->file < 0 || m->file >= mhead.text_bytes || m->text < 0 || m->len < 0
		 || m->len > mhead.text_bytes - m->text) die("the manual is damaged");
		entry_of[i] = -1;
		for (long low = 0, high = (long)h.entries - 1; low <= high; ) {
			long mid = (low + high) / 2;
			if (entries[mid].key == m->key) {
				entry_of[i] = (int)mid;
				break;
			}
			if (entries[mid].key < m->key) low = mid + 1;
			else high = mid - 1;
		}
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

/* Copy a text with the live values filled in: in one line, or with its lines as they are.
 * Returns its length. */
static int fill(char *out, int size, const char *answer, int n, int lines)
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
			/* In one line: the terminal breaks the lines where it has to. */
			out[to++] = answer[i] == '\n' && !lines ? ' ' : answer[i];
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
	put(line, fill(line, sizeof(line), answer, n, 0));
}

static void say(const char *answer, int n)
{
	say_part(answer, n);
	put_char('\n');
}

/* A line of a page in the form of Unix's pages: a heading at the edge, everything else moved in.  A
 * line that is too long goes on under its beginning, or under what stands behind a gap in it. */
static void say_moved_in(const char *s, int n)
{
	int in = 0, gap;
	while (in < n && s[in] == ' ') in++;
	for (gap = in; gap + 2 < n && (s[gap] != ' ' || s[gap + 1] != ' '); gap++) ;
	while (gap < n && s[gap] == ' ') gap++;
	paper.indent = gap + 2 < n ? gap : in;
	paper.pen = in ? PEN_PLAIN : PEN_BOLD;
	say(s, n);
	paper.indent = 0;
	paper.pen = PEN_PLAIN;
}

/* A paragraph of a page that is shown as a whole.  Headings are bold.  The lines are joined, but
 * not in the form of Unix's pages. */
static void say_paragraph(const char *s, int n)
{
	while (n && (s[n - 1] == '\n' || s[n - 1] == ' ')) n--;
	if (*s == ' ' || (line_len(s) < n && s[line_len(s) + 1] == ' ')) {
		for (int m; n > 0; s += m + 1, n -= m + 1) say_moved_in(s, m = line_len(s) < n ? line_len(s) : n);
		return;
	}
	if (n < PAPER_WIDTH && !memchr(s, '.', (size_t)n)) paper.pen = PEN_BOLD;
	say(s, n);
	paper.pen = PEN_PLAIN;
}

/* Say what became of a question: /proc/tellme counts it, and the dashboard of the iPhone
 * app shows it (docs/PROCFS.md).  The words are those of uts/os/fs/procfs.c. */
static void count_as(const char *what)
{
	int fd = open("/proc/tellme", 1);
	if (fd < 0) return;
	if (write(fd, what, strlen(what)) < 0) { }
	close(fd);
}

#include "wording.h"

/* ---- The nearest pieces -------------------------------------------- */

static struct near {
	int   at;	/* a piece of the manual, or -1 - i for what was taught as number i */
	float close;	/* 1: the same list of tokens as the question's */
} nearest[NEAREST];
static int n_nearest;

/* A weight for every token that the model knows: those of the question have theirs, all the
 * others 0. */
static float *asked;

/* The weights of a list of likely tokens: the root of each score less the last score of the
 * list, and all of them divided by their length.  So a list compared with itself gives 1.
 * The root brings the scores nearer to each other: many tokens in common count for more than
 * one with a high score.  Without it a piece of code that had one word of the question came
 * before the page that is about the same thing. */
static void weigh(const float *score, float *weight)
{
	float sum = 0;
	for (int i = 0; i < MODEL_LIKELY; i++) {
		float w = score[i] - score[MODEL_LIKELY - 1];
		weight[i] = w > 0 ? __builtin_sqrtf(w) : 0;
		sum += weight[i] * weight[i];
	}
	float length = __builtin_sqrtf(sum) + 1e-9f;
	for (int i = 0; i < MODEL_LIKELY; i++) weight[i] /= length;
}

/* How near is a list to the question?  The sum, over the tokens that both have, of the
 * products of their weights (ADR-0028, point 6). */
static float nearness(const int32_t *token, const float *score)
{
	float weight[MODEL_LIKELY], sum = 0;
	weigh(score, weight);
	for (int i = 0; i < MODEL_LIKELY; i++)
		if ((uint32_t)token[i] < big->vocab) sum += asked[token[i]] * weight[i];
	return sum;
}

/* Find the pieces that are nearest to the question, whose likely tokens these are: pieces of
 * kappara's texts, and what was taught.  No limit says what is near enough.  The NEAREST
 * nearest are taken, always. */
static void find_nearest(const int32_t *token, const float *score)
{
	float weight[MODEL_LIKELY];
	if (!asked) asked = need_big((size_t)big->vocab * sizeof(*asked));
	weigh(score, weight);
	for (int i = 0; i < MODEL_LIKELY; i++)
		if ((uint32_t)token[i] < big->vocab) asked[token[i]] = weight[i];
	n_nearest = 0;
	for (int i = -n_taught; i < mhead.pieces; i++) {
		float close;
		if (i < 0) {
			const struct taught *t = &taught[-1 - i];
			if (!t->key) continue;
			close = nearness(t->token, t->score);
		} else {
			if (entry_of[i] < 0) continue;
			close = nearness(entries[entry_of[i]].token, entries[entry_of[i]].score);
		}
		int k = n_nearest;
		while (k > 0 && nearest[k - 1].close < close) k--;
		if (k == NEAREST) continue;
		if (n_nearest < NEAREST) n_nearest++;
		for (int j = n_nearest - 1; j > k; j--) nearest[j] = nearest[j - 1];
		nearest[k] = (struct near){ i, close };
	}
	for (int i = 0; i < MODEL_LIKELY; i++)
		if ((uint32_t)token[i] < big->vocab) asked[token[i]] = 0;
}

static int is_page(int at) { return at >= 0 && mpiece[at].text < pages_end; }

/* Where a piece is from, as the model reads it. */
static const char *place(int at) { return at < 0 ? taught_from : texts + mpiece[at].file; }

/* Piece k of the nearest as the model reads it: its number, where it is from, and its text.
 * A page of the manual and a taught text get their live values, as man shows them.  A text
 * that is too long for `out` is cut. */
static void excerpt(int k, char *out, int size)
{
	int at = nearest[k].at;
	int n = snprintf(out, (size_t)size, excerpt_words, k + 1, place(at));
	int room = size - n - 3, len;		/* two ends of lines and a 0 after it */
	if (at < 0) {
		const struct taught *t = &taught[-1 - at];
		char text[sizeof(t->question) + sizeof(t->answer) + 40];
		len = fill(out + n, room + 1, text,
		           snprintf(text, sizeof(text), taught_words, t->question, t->answer), 1);
	} else if (is_page(at)) {
		len = fill(out + n, room + 1, texts + mpiece[at].text, mpiece[at].len, 1);
	} else {
		len = mpiece[at].len < room ? mpiece[at].len : room;
		memcpy(out + n, texts + mpiece[at].text, (size_t)len);
	}
	if (len == room)			/* cut: not in the middle of a letter */
		while (len && (out[n + --len] & 0xC0) == 0x80) continue;
	memcpy(out + n + len, "\n\n", 3);
}

/* What the model is asked about taught text i, to search it by: as about a piece. */
static void taught_ask(int i, char *ask, size_t size)
{
	char text[sizeof(taught[0].question) + sizeof(taught[0].answer) + 40];
	snprintf(text, sizeof(text), taught_words, taught[i].question, taught[i].answer);
	snprintf(ask, size, passage_words, taught_from, text);
}

/* Let the model read each taught text that it has not read: a new one, or one that another
 * model read, or this one with other words.  The key tells.  Returns how many it read. */
static int read_taught(void)
{
	static char ask[1024];
	int read = 0;
	for (int i = 0; i < n_taught; i++) {
		taught_ask(i, ask, sizeof(ask));
		uint64_t key = index_key(mhead.model, ask);
		if (taught[i].key == key || !big_likely(ask, taught[i].token, taught[i].score))
			continue;
		taught[i].key = key;
		read++;
	}
	return read;
}

/* ---- The commands -------------------------------------------------- */

/* Name where a piece is from, as a person can look it up. */
static void show_place(int at)
{
	const char *name = place(at);
	if (at < 0) {
		print("teach -l");
	} else if (is_page(at)) {
		int len = 0;
		while (name[4 + len] && name[4 + len] != '.') len++;	/* man/vi.txt */
		print("man ");
		put(name + 4, len);
	} else {
		print("%s", name);
	}
}

static int same_place(int a, int b)
{
	return a < 0 || b < 0 ? a < 0 && b < 0 : mpiece[a].file == mpiece[b].file;
}

/* A token as the model has it, in one line. */
static void show_token(int token)
{
	const char *p = big_text + big_text_at[token];
	for (int k = (int)(big_text_at[token + 1] - big_text_at[token]); k > 0; k--, p++)
		put_char(*p == '\n' || *p == ' ' ? '_' : *p);
}

static int noting;		/* tellme -n: show the pieces and do not ask the model about them */

#define PLACES	3		/* files of the nearest pieces that are named under an answer */

static void answer(const char *question, int verbose)
{
	static char excerpts[NEAREST][EXCERPT_MAX], ask[600];
	int32_t token[MODEL_LIKELY];
	float   score[MODEL_LIKELY];
	int     named[NEAREST + 1] = { 0 }, shown = 0, count = 0;
	long    began = now_ms();

	if (!question[0]) return;
	paper_open();
	if (!big_start()) {
		print("I cannot answer: this kappara has no language model. The manual is here all "
		      "the same. Type man for the list of its pages, and man vi for the page about "
		      "vi.\n");
		paper_close();
		count_as("without");
		return;
	}
	thinking();
	memset(big_stats, 0, sizeof(big_stats));
	big_chose[0] = 0;
	if (read_taught()) save_taught();

	/* 1. The model's words to search by, and the pieces that share the most with them. */
	snprintf(ask, sizeof(ask), question_words, question);
	if (!big_likely(ask, token, score)) die("that is too long");
	find_nearest(token, score);
	for (int k = 0; k < n_nearest; k++) excerpt(k, excerpts[k], EXCERPT_MAX);
	long found = now_ms();
	if (noting) {
		thought();
		for (int k = 0; k < n_nearest; k++) put(excerpts[k], (int)strlen(excerpts[k]));
		paper.pen = PEN_GREY;
		for (int k = 0; k < n_nearest; k++) {
			int c = (int)(nearest[k].close * 100 + 0.5f);
			print("%s%d: %d.%02d", k ? ", " : "(how near, where 1 is the same: ",
			      k + 1, c / 100, c % 100);
		}
		print(n_nearest ? ")\n" : "(this kappara has no index of its texts)\n");
		paper_close();
		return;
	}

	/* 2. The model gets all of them, and the question after them, and answers. */
	if (PICKING) {				/* switched off: wording.h */
		shown = big_show(excerpts, n_nearest, question);
		if (shown) count = big_choose(shown, named);
	} else {
		count = shown = big_notes(excerpts, n_nearest, question);
		for (int k = 1; k <= shown; k++) named[k] = 1;
	}
	long chosen = now_ms();
	big_asked = PICKING && !count ? big_answer_learned(question) : big_answer_pieces();
	if (big_asked == ANSWERED && !count) big_asked = LEARNED;	/* there was no text for it */
	paper.pen = PEN_GREY;
	if (big_asked == NOT_ASKED) {
		print("(the model wrote nothing)\n");
	} else if (count) {
		int any = 0;
		print("(read for this: ");	/* so that the answer can be checked */
		for (int k = 1; k <= shown; k++) {
			int before = 0;
			for (int j = 1; j < k; j++)
				before |= named[j] && same_place(nearest[j - 1].at, nearest[k - 1].at);
			if (!named[k] || before || any++ >= PLACES) continue;
			if (any > 1) print("; ");
			show_place(nearest[k - 1].at);
		}
		if (any > PLACES) print("; and %d more", any - PLACES);
		print(")\n");
	} else if (n_nearest) {
		print("(from what the model learned, not from kappara's texts; the nearest is ");
		show_place(nearest[0].at);
		print(")\n");
	} else {
		print("(from what the model learned: this kappara has no index of its texts)\n");
	}
	paper_close();
	count_as(count ? "model" : "learned");
	if (!verbose) return;

	paper.as_is = 1;
	print("[the model's words for the question:");
	for (int i = 0; i < 8; i++) {
		put_char(' ');
		show_token(token[i]);
	}
	print("]\n");
	for (int k = 0; k < n_nearest; k++) {
		int at = nearest[k].at, c = (int)(nearest[k].close * 100 + 0.5f);
		print("[%d: %d.%02d ", k + 1, c / 100, c % 100);
		if (at < 0) print("taught: %s", taught[-1 - at].question);
		else print("%s, line %d", place(at), mpiece[at].line);
		print("%s]\n", k >= shown ? ", left out: no room"
		              : PICKING && named[k + 1] ? ", named" : "");
	}
	if (PICKING) print("[the model wrote of them: %s]\n[the choice %ld ms]\n",
	                   big_chose, chosen - found);
	print("[steps: the words %ld ms, the answer %ld ms]\n", found - began,
	      now_ms() - (PICKING ? chosen : found));
	big_times();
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

/* Returns 0 when it has learned it.  The question is kept as it was typed. */
static int teach(const char *question, const char *reply)
{
	char q[sizeof(taught[0].question)];
	while (*question == ' ') question++;
	size_t len = strlen(question);
	while (len && question[len - 1] == ' ') len--;
	while (*reply == ' ') reply++;
	if (!len || !*reply) die("I need a question and an answer");
	if (len >= sizeof(q) || strlen(reply) >= sizeof(taught[0].answer)) {
		print("That is too long. I can keep %d letters of a question and %d of an "
		      "answer.\n", (int)sizeof(q) - 1, (int)sizeof(taught[0].answer) - 1);
		return 1;
	}
	memcpy(q, question, len);
	q[len] = 0;

	int i = 0;
	while (i < n_taught && !same(taught[i].question, q)) i++;
	if (i == TAUGHT_MAX) die("full: 50 answers. Put some in a page in man/");
	if (i == n_taught) n_taught++;
	memset(&taught[i], 0, sizeof(taught[i]));
	strcpy(taught[i].question, q);
	strcpy(taught[i].answer, reply);
	if (big_start()) read_taught();		/* else the model reads it when it is next asked */
	thought();
	if (!save_taught()) die("cannot write " TAUGHT);
	print("Learned. Now ask me: %s\n", q);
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
	if (strstr(page, "\nSYNOPSIS\n")) {
		print("NAME\n     ");
		paper.indent = 5;
	}
	put(page, line_len(page));
	put_char('\n');
	paper.indent = 0;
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
	unsigned long cap2 = getauxval_from(envp, AT_HWCAP2);
	has_sve2 = has_sve && (cap2 & HWCAP2_SVE2) && (cap2 & HWCAP2_SVEI8MM);
	if (alone) {
		if (!big_start()) die("this kappara has no language model");
		if (len) {
			big_alone(text);
			count_as("alone");
		} else while (read_line("? ", text, sizeof(text)) && text[0]) {
			big_alone(text);
			count_as("alone");
		}
		return 0;
	}
	load_index();
	load_taught();
	own_kb = before - free_kb();

	if (teaching) return teach(text, reply);
	if (len) {
		answer(text, verbose);
		return 0;
	}
	print("Ask me about this system. An empty line ends.\n");
	while (read_line("? ", text, sizeof(text))) answer(text, verbose);
	return 0;
}
