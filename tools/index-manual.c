/*
 * tools/index-manual.c -- pack kappara's texts for man and tellme, and make the index of them
 *
 *   index-manual MANUAL INDEX SUMS MODEL COMMANDS FILE...
 *
 * Runs where kappara is built.  FILE... are the texts by the names that tellme shows:
 * man/A.txt ..., README.md, docs/B.md ..., and the source code, uts/os/proc/sched.c ...
 * (ADR-0029).  It writes two files (cmd/manual.h):
 *
 *   MANUAL   the texts, and where each piece of them is.  Pages whose first name is a
 *            command come first in the list that man prints; COMMANDS has the commands,
 *            one in a line.  A command without a page ends the build.
 *   INDEX    for each piece the tokens that the language model finds most likely to begin
 *            the one word to search the piece by, with their scores (ADR-0028).
 *
 * The model reads a piece in about a second, and there are more than four thousand.  So an
 * entry of the INDEX that is there already is taken over when it still fits: its key is a
 * checksum of the piece, of the words in cmd/rules.h and of SUMS, the checksums of the
 * model file (models/gemma4/sha256).  Only pieces without an entry are read, and only when
 * MODEL is there (build/gemma4.model: make fetch-model); it has to be the file that SUMS
 * names.  Without the model they stay without an entry, tellme does not find them, and
 * INDEX.missing says how many they are; the build goes on, because man needs no index and
 * `make test` no model.  `make fetch-index` takes the index that GitHub keeps, as
 * INDEX.fetched, and its entries are taken over too.
 *
 * INDEX is written anew each time with the entries of the pieces of today and no others,
 * in the order of the keys.  So it is the same file wherever it is made from the same
 * texts: the model computes the same scores to the last bit on every machine
 * (make model-check).
 *
 * This program cuts the texts and does arithmetic.  It never looks at what a line says:
 * that is what the model is for.
 */
#include <fcntl.h>
#include <pthread.h>
#include <stddef.h>
#include <sys/stat.h>

#include "../cmd/manual.h"

#define ROOM		MODEL_ROOM
#define FILES_MAX	2000
#define PIECES_MAX	100000
#define COMMANDS_MAX	500
#define PIECE_SIZE	800	/* characters of a piece, or a little more: up to the end of the line */
#define PIECE_AGAIN	2	/* lines of a piece that the next one begins with */
#define PIECE_MOST	2400	/* bytes of a piece: one endless line is cut here */

static struct file {
	const char *name;	/* as given */
	char       *text;
	int         at;		/* where the text is in the packed file */
	int         name_at;
} file[FILES_MAX];
static int n_files;

static struct manual_piece piece[PIECES_MAX];
static char *piece_ask[PIECES_MAX];	/* what the model is asked about it */
static struct index_entry *made[PIECES_MAX];
static int n_pieces;

/* The piece of a text that begins at `at`: whole lines until it has PIECE_SIZE characters,
 * without the empty lines at its two ends.  A character counts as one, however many bytes it
 * has, and the end of a line as one more.  Sets *text and *len; a piece of nothing but empty
 * lines has the length 0.  Returns where the next piece begins: PIECE_AGAIN lines before the
 * end of this one, but at least one line on.  0 after the last piece.
 *
 * A text that ends with the end of a line has one more line after it, an empty one.  So when
 * the last full piece ends exactly there, its last lines come once more, as a small piece. */
static const char *next_piece(const char *at, const char **text, int *len)
{
	const char *end = at, *again[PIECE_AGAIN] = { 0 };
	int have = 0, lines = 0, last = 0;
	while (!last && have < PIECE_SIZE) {
		for (int i = PIECE_AGAIN - 1; i > 0; i--) again[i] = again[i - 1];
		again[0] = end;
		lines++;
		while (*end && *end != '\n') have += (*end++ & 0xC0) != 0x80;
		have++;
		if (*end) end++;
		else last = 1;
	}
	const char *from = at, *to = end;
	while (from < to && *from == '\n') from++;
	while (to > from && to[-1] == '\n') to--;
	*text = from;
	*len  = (int)(to - from);
	if (last) return 0;
	return lines > PIECE_AGAIN ? again[PIECE_AGAIN - 1] : lines > 1 ? again[lines - 2] : end;
}

/* What stands for the model: `sums` is the text of models/gemma4/sha256. */
static uint64_t index_model(const char *sums) { return index_key_add(INDEX_KEY, sums); }

static char *read_all(const char *path, int needed)
{
	FILE *f = fopen(path, "rb");
	if (!f) {
		if (!needed) return 0;
		perror(path);
		exit(1);
	}
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	rewind(f);
	char *s = need((size_t)n + 1);
	if (fread(s, 1, (size_t)n, f) != (size_t)n) die("cannot read");
	fclose(f);
	if (strlen(s) != (size_t)n) {
		fprintf(stderr, "%s: a 0 byte in a text\n", path);
		exit(1);
	}
	return s;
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

/* A page of the manual has to begin with the name of its file: "vi - ..." in man/vi.txt. */
static void check_title(const struct file *f)
{
	const char *name = strrchr(f->name, '/');
	name = name ? name + 1 : f->name;
	size_t len = strcspn(name, ".");
	int title = line_len(f->text);
	if (!strncmp(f->text, name, len) && strchr(" ,", f->text[len])
	 && memmem(f->text, (size_t)title, " - ", 3)) return;
	fprintf(stderr, "%s: must start with \"%.*s - \"\n", f->name, (int)len, name);
	exit(1);
}

static int is_page(const struct file *f) { return !strncmp(f->name, "man/", 4); }

static int by_key(const void *a, const void *b)
{
	uint64_t x = ((const struct index_entry *)a)->key, y = ((const struct index_entry *)b)->key;
	return x < y ? -1 : x > y;
}

static int by_made_key(const void *a, const void *b)
{
	return by_key(*(struct index_entry *const *)a, *(struct index_entry *const *)b);
}

static void *worker(void *arg) { big_worker(); return arg; }

/* The entries of an index that is there already, of whatever pieces. */
static struct index_entry *old;
static size_t n_old;

static void take_entries(const char *path)
{
	struct index_header ih;
	FILE *f = fopen(path, "rb");
	if (!f) return;
	if (fread(&ih, sizeof(ih), 1, f) == 1 && !memcmp(ih.magic, "KAPINDEX", 8)
	 && ih.version == INDEX_VERSION && ih.likely == MODEL_LIKELY && ih.entries < 10000000) {
		old = realloc(old, (n_old + ih.entries + 1) * sizeof(*old));
		if (!old) die("out of memory");
		n_old += fread(old + n_old, sizeof(*old), ih.entries, f);
	}
	fclose(f);
}

/* Let the model read what is asked about a piece, and keep the most likely next tokens. */
static void read_piece(int i, struct index_entry *e)
{
	static int token[4 * ROOM];
	int n = index_tokens(piece_ask[i], token, 4 * ROOM);
	if (n > ROOM) {
		fprintf(stderr, "index-manual: %s, line %d: this piece has more tokens than the "
		        "model can read at once\n", file[piece[i].file].name, piece[i].line);
		exit(1);
	}
	for (int at = 0; at < n; ) {
		int k = n - at >= BIG_BATCH ? BIG_BATCH : 1;
		big_read(token + at, k, at);
		at += k;
	}
	e->key = piece[i].key;
	big_top(big_n - 1, e->token, e->score, MODEL_LIKELY);
}

int main(int argc, char **argv)
{
	static char *command[COMMANDS_MAX];
	static char ask[PIECE_MOST + 4096];
	int n_commands = 0;
	struct manual_header h = { .magic = "KKH4" };

	prog = "index-manual";
	if (argc < 7) die("usage: index-manual MANUAL INDEX SUMS MODEL COMMANDS FILE...");
	const char *manual_path = argv[1], *index_path = argv[2], *model_path = argv[4];
	h.model = index_model(read_all(argv[3], 1));
	for (char *l = strtok(read_all(argv[5], 1), "\n"); l; l = strtok(0, "\n")) {
		if (n_commands == COMMANDS_MAX) die("too many commands");
		command[n_commands++] = l;
	}

	/* The texts.  First the pages of the manual: those of commands, then the others. */
	for (int kind = 0; kind < 3; kind++)
		for (int i = 6; i < argc; i++) {
			struct file f = { .name = argv[i] };
			int is = 2;
			if (is_page(&f)) {
				const char *t = f.text = read_all(f.name, 1);
				int l;
				check_title(&f);
				next_name(&t, &l);
				is = 1;
				for (int c = 0; c < n_commands; c++)
					if ((size_t)l == strlen(command[c])
					 && !strncmp(f.text, command[c], (size_t)l)) is = 0;
			}
			if (is != kind) continue;
			if (!f.text) f.text = read_all(f.name, 1);
			if (n_files == FILES_MAX) die("too many texts");
			file[n_files++] = f;
			h.pages    += kind < 2;
			h.commands += kind < 1;
		}
	for (int c = 0; c < n_commands; c++) {
		int i = 0;
		while (i < h.pages && !names(file[i].text, command[c])) i++;
		if (i < h.pages) continue;
		fprintf(stderr, "man/ has no page with the command \"%s\" in its title\n", command[c]);
		return 1;
	}
	for (int i = 0; i < n_files; i++) {
		file[i].at = h.text_bytes;
		h.text_bytes += (int)strlen(file[i].text) + 1;
	}
	for (int i = 0; i < n_files; i++) {
		file[i].name_at = h.text_bytes;
		h.text_bytes += (int)strlen(file[i].name) + 1;
	}

	/* The pieces, and what the model is asked about each. */
	for (int i = 0; i < n_files; i++) {
		const char *at = file[i].text, *text;
		int len, line = 1;
		for (const char *seen = at; at; ) {
			at = next_piece(at, &text, &len);
			while (len > PIECE_MOST || (len && (text[len] & 0xC0) == 0x80)) len--;
			int blank = 1;
			for (int k = 0; k < len; k++) blank &= (unsigned char)text[k] <= ' ';
			if (blank) continue;
			for (; seen < text; seen++) line += *seen == '\n';
			if (n_pieces == PIECES_MAX) die("too many pieces");
			static char body[PIECE_MOST + 1];
			memcpy(body, text, (size_t)len);
			body[len] = 0;
			snprintf(ask, sizeof(ask), passage_words, file[i].name, body);
			piece_ask[n_pieces] = strdup(ask);
			/* Here `file` is the number of the file.  It becomes an offset below. */
			piece[n_pieces++] = (struct manual_piece){
				.key = index_key(h.model, ask), .file = i,
				.text = file[i].at + (int)(text - file[i].text), .len = len, .line = line,
			};
		}
	}
	h.pieces = n_pieces;

	/* The entries that are there already: those of the build before this one, and those
	 * that `make fetch-index` took from GitHub. */
	char path[4096];
	FILE *f;
	take_entries(index_path);
	snprintf(path, sizeof(path), "%s.fetched", index_path);
	take_entries(path);
	if (n_old) qsort(old, n_old, sizeof(*old), by_key);
	int missing = 0;
	for (int i = 0; i < n_pieces; i++) {
		struct index_entry want = { .key = piece[i].key };
		made[i] = n_old ? bsearch(&want, old, n_old, sizeof(*old), by_key) : 0;
		missing += !made[i];
	}

	/* The others: the model reads them, when it is here. */
	struct stat st;
	int read_now = 0;
	if (missing && stat(model_path, &st) == 0) {
		long size, start = big_ms(), last = start;
		pthread_t t;
		/* The entries are kept under the checksums in SUMS, so it must be that file. */
		snprintf(path, sizeof(path), "tools/model-parts.sh check '%s'", model_path);
		if (system(path)) die("that is not the model to make the index with");
		big_open(map_file(model_path, &size), ROOM);
		if (!big_can_run()) die("this CPU cannot run the model");
		if (pipe(big_pipe)) die("no pipe");
		for (int i = 0; i < BIG_WORKERS; i++) pthread_create(&t, 0, worker, 0);
		fprintf(stderr, "index-manual: the model reads %d of %d pieces; the others are in %s\n",
		        missing, n_pieces, index_path);
		for (int i = 0; i < n_pieces; i++) {
			if (made[i]) continue;
			/* The same piece may be there twice. */
			for (int k = 0; k < i && !made[i]; k++)
				if (piece[k].key == piece[i].key) made[i] = made[k];
			if (!made[i]) {
				made[i] = need(sizeof(*made[i]));
				read_piece(i, made[i]);
			}
			read_now++;
			if (big_ms() - last >= 60000) {
				last = big_ms();
				fprintf(stderr, "index-manual: %d of %d, %ld minutes\n",
				        read_now, missing, (last - start) / 60000);
			}
		}
		fprintf(stderr, "index-manual: read %d pieces in %ld seconds\n",
		        read_now, (big_ms() - start) / 1000);
		missing = 0;
	}

	/* The index: the entries of today's pieces, each once, in the order of the keys. */
	static struct index_entry *out[PIECES_MAX];
	int n_out = 0;
	for (int i = 0; i < n_pieces; i++)
		if (made[i]) out[n_out++] = made[i];
	qsort(out, (size_t)n_out, sizeof(*out), by_made_key);
	int unique = 0;
	for (int i = 0; i < n_out; i++)
		if (!unique || out[unique - 1]->key != out[i]->key) out[unique++] = out[i];
	struct index_header ih = { .magic = "KAPINDEX", .version = INDEX_VERSION,
	                           .likely = MODEL_LIKELY, .entries = (uint32_t)unique };
	snprintf(path, sizeof(path), "%s.new", index_path);
	if (!(f = fopen(path, "wb"))) { perror(path); return 1; }
	write_or_die(f, &ih, sizeof(ih), 1);
	for (int i = 0; i < unique; i++) write_or_die(f, out[i], sizeof(*out[i]), 1);
	if (fclose(f) || rename(path, index_path)) die("cannot write the index");

	/* How many pieces tellme will not find.  A file, so that a script can ask. */
	snprintf(path, sizeof(path), "%s.missing", index_path);
	remove(path);
	if (missing) {
		if (!(f = fopen(path, "w"))) { perror(path); return 1; }
		fprintf(f, "%d\n", missing);
		fclose(f);
		fprintf(stderr, "index-manual: %d of %d pieces of kappara's texts have no entry in %s, "
		        "and the model is not here to read them (%s).\n"
		        "index-manual: tellme will not find them.  `make fetch-index` takes the index "
		        "that GitHub keeps, `make fetch-model` the model.\n",
		        missing, n_pieces, index_path, model_path);
	}

	/* The texts. */
	if (!(f = fopen(manual_path, "wb"))) { perror(manual_path); return 1; }
	for (int i = 0; i < n_pieces; i++) piece[i].file = file[piece[i].file].name_at;
	write_or_die(f, &h, sizeof(h), 1);
	write_or_die(f, piece, sizeof(*piece), (size_t)n_pieces);
	for (int i = 0; i < n_files; i++) write_or_die(f, file[i].text, strlen(file[i].text) + 1, 1);
	for (int i = 0; i < n_files; i++) write_or_die(f, file[i].name, strlen(file[i].name) + 1, 1);
	if (fclose(f)) die("cannot write the manual");
	return 0;
}
