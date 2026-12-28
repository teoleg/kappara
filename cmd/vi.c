/*
 * cmd/vi.c -- edit a file in the whole window: vi <file>
 *
 * A small vi(1), the editor that came to Unix with BSD.  It has three modes:
 *
 *   NORMAL    keys are commands.  h j k l and the arrows move, Ctrl-F and Ctrl-B, or PgDn and
 *             PgUp, go a page on and back, 0 and $ to the ends of the line, gg and G to those of
 *             the text.  i a I A o O begin to write, x deletes a letter and dd a line.
 *   INSERT    keys are text, until Esc.
 *   COMMAND   after a colon: w saves, q leaves, q! leaves without saving, wq and x do both, and
 *             a number goes to that line.
 *
 * It fills the window and draws again when that gets another size; 24 rows of 80 letters when
 * nobody knows it.  A line that is wider than the window goes on in the next row.  The text
 * itself is in cmd/text.h.
 *
 * No undo, no search, no copying of lines, no counts before a command.
 */

#include <signal.h>
#include <termios.h>

#include "text.h"

static struct {
	const char *path;
	enum { NORMAL, INSERT, COMMAND } mode;
	long line, number;	/* where the cursor's line begins, and which one it is, from 1 */
	long cur;		/* the cursor: a letter of that line, or the newline at its end */
	int  want;		/* the column that it keeps from line to line */
	long top;		/* the line at the top of the window */
	int  above;		/* rows of it above the window, when it is higher than that */
	int  rows, cols;	/* the window without its last row */
	int  more;		/* bytes that are still to come of the letter being typed */
	char command[40];	/* what stands after the colon */
	int  typed;
	char status[80];	/* shown in the last row until the next key */
} vi;

static volatile int new_window = 1, stop;
static volatile int leave, again;	/* Ctrl-Z was pressed; the shell's fg has come */
static struct termios mode;		/* the terminal as vi wants it: each key at once */

static void on_signal(int sig)
{
	if (sig == SIGWINCH)     new_window = 1;
	else if (sig == SIGTSTP) leave = 1;
	else if (sig == SIGCONT) again = 1;
	else                     stop = 1;
}

/* ---- what is drawn ------------------------------------------------- */

/* vi has the whole screen.  What stood there before comes back when it leaves, if the terminal can
 * do that. */
#define ENTER "\033[?1049h\033[2J"
#define LEAVE "\033[2J\033[H\033[?1049l"

/* It is sent in pieces of 1 KB: a stream takes 2 KB at once and not more. */
static char out[1024];
static int  outs;

static void flush(void)
{
	write(1, out, (size_t)outs);
	outs = 0;
}

static void put(char c)
{
	if (outs == sizeof(out)) flush();
	out[outs++] = c;
}

static void say(const char *s) { while (*s) put(*s++); }

static void go(int row, int col)	/* the first one is 1 */
{
	char s[32];
	snprintf(s, sizeof(s), "\033[%d;%dH", row, col);
	say(s);
}

static void clear_rest(void) { say("\033[K"); }

/* ---- letters and columns -------------------------------------------- */

static int control(char c) { return (unsigned char)c < ' ' || c == 0x7f; }

static int further(char c) { return (c & 0xc0) == 0x80; }	/* of a letter with more bytes */

/* The column after c, when c begins in column x of its line.  A tab goes on to the next
 * multiple of 8, and a control letter is shown as two, ^A. */
static int after(char c, int x)
{
	if (c == '\t') return (x | 7) + 1;
	return x + (further(c) ? 0 : control(c) ? 2 : 1);
}

/* The column of the place p in the line that begins at `line`. */
static int column(long line, long p)
{
	int x = 0;
	while (line < p) x = after(text_at(line++), x);
	return x;
}

static long letter_after(long p)
{
	do p++; while (further(text_at(p)));
	return p;
}

static long letter_before(long p)
{
	do p--; while (p > vi.line && further(text_at(p)));
	return p;
}

/* ---- the window ----------------------------------------------------- */

/* The rows that a line takes.  In its own one the cursor needs room after the last letter. */
static int height(long line)
{
	int wide = column(line, text_end(line));
	if (line != vi.line && wide > 0) wide--;
	return wide / vi.cols + 1;
}

/* The highest line that can be at the top of so many rows, when they have to hold `need` rows of
 * this line too. */
static long highest(long line, int need, int rows)
{
	while (line > 0) {
		long p = text_begin(line - 1);
		need += height(p);
		if (need > rows) break;
		line = p;
	}
	return line;
}

/* Choose the line at the top so that the window shows the cursor's line whole, or at least the
 * row with the cursor when the line is higher than the window. */
static void fit(void)
{
	int  high  = height(vi.line);
	int  row   = column(vi.line, vi.cur) / vi.cols;	/* of the line, with the cursor */
	int  whole = high <= vi.rows;
	int  need  = whole ? high : row + 1;		/* rows of the line down to there */
	long first = highest(vi.line, need, vi.rows);

	if (vi.top < first)   { vi.top = first;   vi.above = 0; }
	if (vi.top > vi.line) { vi.top = vi.line; vi.above = row; }
	if (vi.top < vi.line || whole)        vi.above = 0;
	else if (vi.above < need - vi.rows)   vi.above = need - vi.rows;
	else if (vi.above > row)              vi.above = row;
}

/* Draw a line without its first rows, beginning in this row of the window.  The row after it. */
static int draw_line(long line, int above, int row)
{
	int x = 0, first = above * vi.cols;
	long end = text_end(line);
	for (long p = line; p < end; p++) {
		char c = text_at(p);
		if (further(c) && x > first) put(c);
		for (int next = after(c, x); x < next; x++) {
			if (x < first) continue;
			if (x % vi.cols == 0) {
				if (row > vi.rows) return row;
				go(row++, 1);
			}
			put(c == '\t' ? ' ' : !control(c) ? c : x == next - 1 ? c ^ 0x40 : '^');
		}
	}
	if (x % vi.cols == 0) {			/* the last row is full, or there is none */
		if ((x > 0 && line != vi.line) || row > vi.rows) return row;
		go(row++, 1);
	}
	clear_rest();
	return row;
}

/* Add to the last row what still fits. */
static int bar(int at, const char *s)
{
	for (; *s && (at < vi.cols - 1 || further(*s)); s++) {
		put(*s);
		if (!further(*s)) at++;
	}
	return at;
}

static void draw(void)
{
	struct winsize w = { 0 };
	(void)tcgetwinsize(1, &w);
	vi.rows = (w.ws_row > 2 ? w.ws_row : 24) - 1;
	vi.cols =  w.ws_col > 9 ? w.ws_col : 80;
	fit();

	/* Row by row over what was there: clearing the screen first would flicker. */
	int row = 1, cursor = 1;
	for (long p = vi.top; row <= vi.rows; ) {
		if (p < text_len()) {
			int above = p == vi.top ? vi.above : 0;
			if (p == vi.line) cursor = row - above;
			row = draw_line(p, above, row);
			p = text_end(p) + 1;
		} else {			/* after the end of the text */
			go(row++, 1);
			put('~');
			clear_rest();
		}
	}

	go(vi.rows + 1, 1);
	if (vi.mode == COMMAND) {
		put(':');
		bar(1, vi.command);
		clear_rest();
		flush();
		return;				/* the cursor stays here */
	}
	/* The status bar.  First what counts most: a phone has 45 columns. */
	const char *name = strrchr(vi.path, '/');
	int  letters = 1;
	char place[32];
	for (long p = vi.line; p < vi.cur; p++) letters += !further(text_at(p));
	snprintf(place, sizeof(place), " %ld:%d", vi.number, letters);
	say("\033[7m");
	int at = bar(0, vi.status[0] ? vi.status : vi.mode == INSERT ? "INSERT" : "NORMAL");
	at = bar(at, " ");
	at = bar(at, name ? name + 1 : vi.path);
	if (text.changed) at = bar(at, " [+]");
	at = bar(at, place);
	if (!vi.status[0])
		bar(at, vi.mode == INSERT ? "  Esc=stop writing" : "  i=write :wq=save+quit");
	clear_rest();
	say("\033[0m");
	int x = column(vi.line, vi.cur);
	go(cursor + x / vi.cols, x % vi.cols + 1);
	flush();
}

/* The next key, or -1 when no more come.  Before it waits for one, the window is drawn. */
static int key(void)
{
	static unsigned char keys[64];
	static int have, used;
	if (used < have) fit();		/* the window follows each key, also when nobody sees it */
	while (used == have) {
		if (again) {
			again = 0;
			/* In the background, this stops vi before it draws. */
			tcsetattr(0, TCSANOW, &mode);
			new_window = 1;
		}
		if (new_window) {
			new_window = vi.more = 0;
			say(ENTER);
		}
		if (!vi.more) draw();
		if (new_window) continue;
		used = have = 0;
		long n = stop || leave ? -1 : read(0, keys, sizeof(keys));
		if (n > 0) {
			have = (int)n;
		} else if (stop) {
			return -1;
		} else if (leave) {		/* here, where no work is half done */
			leave = 0;
			say(LEAVE);
			flush();
			kill(getpid(), SIGSTOP);
		} else if (!new_window && !again) {
			return -1;
		}
	}
	return keys[used++];
}

/* ---- moving --------------------------------------------------------- */

/* The cursor goes to another place in its line. */
static void move(long p)
{
	vi.cur  = p;
	vi.want = column(vi.line, p);
}

/* The cursor goes to this line, and there as near to its column as it can. */
static void move_to_line(long line, long number)
{
	int x = 0;
	vi.line = vi.cur = line;
	vi.number = number;
	while (text_at(vi.cur) != '\n' && (x = after(text_at(vi.cur), x)) <= vi.want)
		vi.cur = letter_after(vi.cur);
}

static void move_down(void)
{
	long p = text_end(vi.line) + 1;
	if (p < text_len()) move_to_line(p, vi.number + 1);
}

static void move_up(void)
{
	if (vi.line > 0) move_to_line(text_begin(vi.line - 1), vi.number - 1);
}

/* One that is out of the window comes to its middle, and the last ones to its end. */
static void move_to_number(long number)
{
	long p = 0, n = 1;
	for (; n < number && n < text.lines; n++) p = text_end(p) + 1;
	move_to_line(p, n);
	if (vi.top <= p && vi.top >= highest(p, height(p), vi.rows)) return;
	long last   = text_begin(text_len() - 1);
	long middle = highest(p, height(p), vi.rows / 2);
	vi.top   = highest(last, height(last), vi.rows);
	vi.above = 0;
	if (middle < vi.top) vi.top = middle;
}

/* A page on (1) or back (-1).  Two rows of the old one stay in the window. */
static void page(int way)
{
	long p = vi.top, n = vi.number;
	int  rows = vi.rows > 2 ? vi.rows - 2 : 1;
	for (long q = p; q < vi.line; q = text_end(q) + 1) n--;

	/* The row that comes to the top is this one, counted from the beginning of the line p. */
	int row = vi.above + way * rows;
	if (way > 0) {
		/* When the end can be seen, there is nothing to turn over to. */
		int left = vi.above + vi.rows;
		for (long q = p; left >= height(q); q = text_end(q) + 1) {
			left -= height(q);
			if (text_end(q) + 1 < text_len()) continue;
			move_to_number(text.lines);
			return;
		}
		for (; row >= height(p); p = text_end(p) + 1, n++) row -= height(p);
	} else {
		for (; row < 0 && p > 0; n--) {
			p = text_begin(p - 1);
			row += height(p);
		}
		if (row < 0) row = 0;		/* the beginning of the text */
	}
	if (row > 0 && height(p) <= vi.rows) {	/* a line is shown whole when the window has room */
		long next = text_end(p) + 1;
		if (way > 0 ? p == vi.top : next < vi.top || vi.above > 0) {
			p = next;
			n++;
		}
		row = 0;
	}
	vi.top   = p;
	vi.above = row;
	vi.want  = row * vi.cols;
	move_to_line(p, n);
	if (column(p, vi.cur) < vi.want) move(letter_after(vi.cur));	/* a tab from the row before */
}

/* ---- changing ------------------------------------------------------- */

static int insert(long p, const char *s, long n)
{
	if (text_put(p, s, n)) return 1;
	snprintf(vi.status, sizeof(vi.status), "no room, a text has " TEXT_MOST_SAID " at most");
	return 0;
}

static void delete_line(void)
{
	text_cut(vi.line, text_end(vi.line) + 1 - vi.line);
	if (text.lines == 0) text_put(0, "\n", 1);	/* one to write on */
	if (vi.line == text_len()) {			/* it was the last one */
		vi.line = text_begin(vi.line - 1);
		vi.number--;
	}
	move_to_line(vi.line, vi.number);
}

/* An empty line above the cursor's one (0) or below it (1), and the cursor goes there. */
static void open_line(int below)
{
	long p = below ? text_end(vi.line) + 1 : vi.line;
	if (!insert(p, "\n", 1)) return;
	move_to_line(p, vi.number + below);
	move(p);
	vi.mode = INSERT;
}

/* `more` bytes of the letter before were still to come. */
static void write_key(int c, int more)
{
	char letter = (char)c;
	if (c == '\r' || c == '\n') {
		if (!insert(vi.cur, "\n", 1)) return;
		move_to_line(vi.cur + 1, vi.number + 1);
		move(vi.line);
	} else if (c == 0x08 || c == 0x7f) {
		if (vi.cur == vi.line) return;
		long p = letter_before(vi.cur);
		text_cut(p, vi.cur - p);
		move(p);
	} else if (c == '\t' || c >= ' ') {
		if (insert(vi.cur, &letter, 1)) move(vi.cur + 1);
		vi.more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : further(letter) && more ? more - 1 : 0;
	}
}

/* ---- commands ------------------------------------------------------- */

static int save(void)
{
	long n = text_save(vi.path);
	if (n < 0) snprintf(vi.status, sizeof(vi.status), "NOT saved: cannot write, or disk full");
	else       snprintf(vi.status, sizeof(vi.status), "saved %ld bytes", n);
	return n >= 0;
}

/* What was typed after the colon.  1 if vi is to end. */
static int command(const char *s)
{
	if (!strcmp(s, "w"))  { save(); return 0; }
	if (!strcmp(s, "wq") || !strcmp(s, "x")) return save();
	if (!strcmp(s, "q!")) return 1;
	if (!strcmp(s, "q")) {
		if (!text.changed) return 1;
		snprintf(vi.status, sizeof(vi.status), "unsaved changes (use q!)");
		return 0;
	}
	if (*s >= '0' && *s <= '9') { move_to_number(atol(s)); return 0; }
	if (*s) snprintf(vi.status, sizeof(vi.status), "?");
	return 0;
}

/* 1 if vi is to end. */
static int command_key(int c)
{
	if (c == '\r' || c == '\n') {
		vi.mode = NORMAL;
		return command(vi.command);
	}
	if (c == 0x08 || c == 0x7f) {
		if (vi.typed > 0) vi.command[--vi.typed] = '\0';
	} else if (c >= ' ' && vi.typed + 1 < (int)sizeof(vi.command)) {
		vi.command[vi.typed++] = (char)c;
		vi.command[vi.typed]   = '\0';
	}
	return 0;
}

/* `before` is the key before it when that waits for a second one, g or d.  What is returned
 * is the same for the next key. */
static int normal_key(int c, int before)
{
	long end = text_end(vi.line);
	switch (c) {
	case 'h': if (vi.cur > vi.line) move(letter_before(vi.cur)); break;
	case 'l': if (vi.cur < end)     move(letter_after(vi.cur));  break;
	case 'k': move_up();   break;
	case 'j': move_down(); break;
	case '0': move(vi.line); break;
	case '$': move(end > vi.line ? letter_before(end) : end); break;
	case 'G': move_to_number(text.lines); break;
	case 'g':
		if (before != 'g') return 'g';
		move_to_number(1);
		break;
	case 'F' & 0x1f: page(1);  break;
	case 'B' & 0x1f: page(-1); break;
	case 'a': if (vi.cur < end) move(letter_after(vi.cur));
		  vi.mode = INSERT; break;
	case 'I': move(vi.line);
		  /* fall through */
	case 'i': vi.mode = INSERT; break;
	case 'A': move(end); vi.mode = INSERT; break;
	case 'o': open_line(1); break;
	case 'O': open_line(0); break;
	case 'x':
		if (vi.cur < end) text_cut(vi.cur, letter_after(vi.cur) - vi.cur);
		move(vi.cur);
		break;
	case 'd':
		if (before != 'd') return 'd';
		delete_line();
		break;
	case ':':
		vi.mode = COMMAND;
		vi.command[vi.typed = 0] = '\0';
		break;
	}
	return 0;
}

/* The keys, one after the other, until vi is to end. */
static void run(void)
{
	enum { NO, ESC, BRACKET } in = NO;	/* the beginning of an arrow key, Esc [ A */
	int before = 0, number = 0, back = NORMAL, c;
	while ((c = key()) >= 0) {
		const int more = vi.more;
		vi.more = 0;
		vi.status[0] = '\0';
		if (in == BRACKET) {
			if (c >= ' ' && c < '@') {		/* Esc [ 5 ~ is PgUp */
				number = c >= '0' && c <= '9' ? number * 10 + c - '0' : 0;
				continue;
			}
			in = NO;
			before = 0;
			vi.mode = back;
			switch (c) {
			case 'A': move_up();   break;
			case 'B': move_down(); break;
			case 'C': normal_key('l', 0); break;
			case 'D': normal_key('h', 0); break;
			case 'H': normal_key('0', 0); break;
			case 'F': move(text_end(vi.line)); break;
			case '~': if (number == 5) page(-1);
				  if (number == 6) page(1);
				  break;
			}
			continue;
		}
		if (in == ESC) {
			in = NO;
			before = 0;
			if (c == '[') { in = BRACKET; number = 0; continue; }
			/* It was Esc alone, and c is the next key. */
		}
		if (c == 033) {
			/* NORMAL at once.  After an arrow key writing goes on. */
			back = vi.mode == INSERT ? INSERT : NORMAL;
			vi.mode = NORMAL;
			in = ESC;
		} else if (vi.mode == INSERT) {
			write_key(c, more);
		} else if (vi.mode == COMMAND) {
			if (command_key(c)) return;
		} else {
			before = normal_key(c, before);
		}
	}
}

int main(int argc, char **argv)
{
	if (argc != 2) {
		puts("usage: vi <path>");
		return 1;
	}
	struct termios was;
	int terminal = tcgetattr(0, &was) == 0;
	if (terminal && was.c_lflag & EXTPROC) {
		puts("vi needs each key at once, and your terminal sends whole lines.\n"
		     "Press Ctrl-C and type:  stty raw -echo; nc ADDRESS PORT; stty sane\n"
		     "Here you can use ked.");
		return 1;
	}
	vi.path = argv[1];
	const char *why = text_load(vi.path);
	if (why) {
		printf("vi: cannot edit '%s': %s.\n", vi.path, why);
		return 1;
	}
	if (text.lines == 0) {		/* one line to write on */
		text_put(0, "\n", 1);
		text.changed = 0;
	}
	vi.number = 1;

	/* Ctrl-C does nothing here: the text would be lost. */
	struct sigaction sa = { .sa_handler = SIG_IGN };
	sigaction(SIGINT, &sa, NULL);
	static const int signals[] = { SIGWINCH, SIGTSTP, SIGCONT, SIGTERM, SIGHUP };
	sa.sa_handler = on_signal;
	for (size_t i = 0; i < sizeof(signals) / sizeof(*signals); i++)
		sigaction(signals[i], &sa, NULL);

	if (terminal) {
		mode = was;
		mode.c_lflag &= ~(unsigned)(ICANON | ECHO);
		tcsetattr(0, TCSANOW, &mode);
	}
	run();
	say(LEAVE);
	flush();
	if (terminal) tcsetattr(0, TCSANOW, &was);
	return 0;
}
