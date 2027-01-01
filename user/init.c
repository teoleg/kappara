/*
 * user/init.c -- kappara's first userspace process: the shell
 *
 * Pid 1.  Runs entirely in EL0; every keystroke and every output
 * byte goes through a syscall.  This file used to be a 30-line "log
 * hello and yield" demo; it's now a real interactive shell, the
 * successor to the kernel-mode ksh.c that lived under kernel/.
 *
 * Boot flow
 * ---------
 *   user_spawn() (uts/os/user/user.c) creates a kthread whose first run
 *   eret's into EL0 at USER_VA (= 0x10000000), which is _start
 *   below (forced first by user/linker.ld).  _start opens
 *   its terminal, /dev/ttyN, prints a welcome line, and falls into the
 *   read-line / parse / dispatch loop.
 *
 * I/O model
 * ---------
 *   The shell holds two file descriptors throughout its life:
 *     fd_console -- opened on /dev/ttyN, the terminal of this shell;
 *                   used for input and echoing typed characters
 *                   back, and for any command output.  The uart_rx
 *                   kthread feeds keys to the terminal on screen.
 *     fd_user    -- a "current" fd updated by `open`; commands like
 *                   `read`, `write`, `push`, `pop`, `close` operate
 *                   on this one.
 *
 *   Echo is implemented as sys_write of one byte at a time on
 *   fd_console.  Yes, that's one SVC per typed character; for an
 *   interactive shell at human speed it's fine.
 *
 * Commands
 * --------
 *   commands[] at the end of this file has the list.  Any other name
 *   is a program in /usr/bin or /bin, and runs in a job of its own:
 *   see "jobs" below.
 */

#include "syscall.h"
#include "version.h"
#include "kappara/io/termios.h"

/* -------- tiny libc-substitute -------- */

static size_t ustrlen(const char *s)
{
	size_t n = 0;
	while (s[n]) n++;
	return n;
}

static int ustrcmp(const char *a, const char *b)
{
	while (*a && *a == *b) { a++; b++; }
	return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

static char *udec(char *dst, long v)
{
	char tmp[24];
	int n = 0;
	if (v == 0) { tmp[n++] = '0'; }
	else {
		long x = v < 0 ? -v : v;
		while (x) { tmp[n++] = (char)('0' + (x % 10)); x /= 10; }
		if (v < 0) tmp[n++] = '-';
	}
	while (n--) *dst++ = tmp[n];
	*dst = '\0';
	return dst;
}

static long uparse_long(const char *s)
{
	long v = 0;
	int neg = 0;
	if (*s == '-') { neg = 1; s++; }
	while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; }
	return neg ? -v : v;
}

/* -------- shell state -------- */

static int  fd_console = -1;	/* the same number in every shell */

#define LINE_MAX	128
#define TOK_MAX		32	/* as many as execve takes */
#define HIST_MAX	8	/* recent command lines kept for arrow-up */

/* All shells run in one address space, so what belongs to one of them is here.
 * A shell finds its own by its stack: the kernel puts them 64 KB apart, from the
 * top of init's memory down (user_spawn in uts/os/user/user.c).  What kc keeps is
 * not here: it is for one shell at a time. */
#define SHELLS		32	/* the stacks that fit into 2 MB, workers too */
#define STACKS_TOP	0x10200000UL
#define STACK_EACH	0x10000UL

static struct shell {
	char cwd[128];
	int  fd_user;
	char hist[HIST_MAX][LINE_MAX];
	int  hist_count;	/* 0..HIST_MAX -- how many slots are filled */
	volatile int  sigint_pending;
	volatile int  hung_up;		/* the line of the terminal is gone */
	volatile int  starting;		/* it starts a job, and is in its group; */
#define CTRL_C	2			/* Ctrl-C came meanwhile */
	struct jobs  *jobs;
	int  leaving;		/* the last command was exit, and jobs are stopped */
	int  arrows;		/* pressed in vain: 1: say so, 2: said (whole_lines) */
} shells[SHELLS];

static struct shell *me(void)
{
	unsigned long sp;
	__asm__ volatile ("mov %0, sp" : "=r"(sp));
	return &shells[(STACKS_TOP - sp) / STACK_EACH % SHELLS];
}

#define cwd			(me()->cwd)
#define fd_user			(me()->fd_user)
#define hist			(me()->hist)
#define hist_count		(me()->hist_count)
#define sigint_pending		(me()->sigint_pending)
#define hung_up			(me()->hung_up)

/* Combine cwd + arg into out so commands accept relative paths.
 * Absolute paths (start with '/') pass through. */
/* Canonicalize an absolute path in place: strip "." segments, pop on
 * "..", collapse "//" runs.  The result always starts with '/' and
 * has no trailing slash (except the root itself).  Done with a small
 * starts[] stack so we can pop a segment without rescanning. */
static void path_canon(char *p)
{
	if (p[0] != '/') return;

	char   out[128];
	size_t starts[32];
	int    nseg = 0;
	size_t o = 1;
	out[0] = '/';

	size_t i = 1;
	for (;;) {
		while (p[i] == '/') i++;
		if (!p[i]) break;
		size_t start = i;
		while (p[i] && p[i] != '/') i++;
		size_t len = i - start;

		if (len == 1 && p[start] == '.') {
			continue;
		}
		if (len == 2 && p[start] == '.' && p[start + 1] == '.') {
			if (nseg > 0) {
				nseg--;
				o = starts[nseg];
			}
			continue;
		}
		if (nseg >= 32 || o + len + 2 >= sizeof(out)) break;
		starts[nseg++] = o;
		for (size_t k = 0; k < len; k++) out[o++] = p[start + k];
		out[o++] = '/';
	}
	if (o > 1 && out[o - 1] == '/') o--;	/* drop trailing slash */
	out[o] = '\0';

	for (size_t k = 0; k <= o; k++) p[k] = out[k];
}

static void resolve_path(const char *arg, char *out, size_t cap)
{
	if (arg[0] == '/') {
		size_t i = 0;
		while (arg[i] && i + 1 < cap) { out[i] = arg[i]; i++; }
		out[i] = '\0';
	} else {
		size_t i = 0;
		while (cwd[i] && i + 1 < cap) { out[i] = cwd[i]; i++; }
		/* Add a slash separator unless cwd is "/" (already ends in '/'). */
		if (i > 1 && i + 1 < cap) out[i++] = '/';
		size_t j = 0;
		while (arg[j] && i + 1 < cap) out[i++] = arg[j++];
		out[i] = '\0';
	}
	path_canon(out);
}

/* -------- console output helpers -------- */

static void cwriten(const char *s, size_t n)
{
	sys_write(fd_console, s, n);
}

static void cwrite(const char *s)
{
	cwriten(s, ustrlen(s));
}

static void cputc(char c)
{
	cwriten(&c, 1);
}

static void cprint_long(long v)
{
	char buf[24];
	udec(buf, v);
	cwrite(buf);
}

/* -------- line input via sys_read on fd_console -------- */

/* How big the window is, in letters; 0 when nobody has told the kernel. */
static struct winsize window(void)
{
	struct winsize w = { 0, 0, 0, 0 };
	(void)sys_ioctl(fd_console, TIOCGWINSZ, (long)(unsigned long)&w);
	return w;
}

static size_t prompt_letters(void)
{
	return ustrlen("kappara:# ") + ustrlen(cwd);
}

static void prompt(void)
{
	const size_t cols = window().ws_col;
	cwrite("kappara:"); cwrite(cwd);
	cwrite(cols && prompt_letters() % cols == 0 ? "#  \r" : "# ");	/* see line_show */
}

static int read_one(void)
{
	char c;
	long n;
	/* A program has said that nobody waits at this terminal, and ended without taking it back.
	 * It is the same open file. */
	while ((n = sys_read(fd_console, &c, 1)) == -EAGAIN)
		(void)sys_fcntl(fd_console, F_SETFL, 0);
	return n == 1 ? (unsigned char)c : -1;
}

/* Whether what is typed has to be shown here.  Not with nc on another computer:
 * its terminal has shown the line already, and telnetd sets EXTPROC. */
static int must_echo(void)
{
	struct termios t;
	return sys_ioctl(fd_console, TCGETA, (long)(unsigned long)&t) < 0
	       || !(t.c_lflag & EXTPROC);
}

/* To somebody whose terminal keeps each line until Enter, as with a plain nc (must_echo). */
static void whole_lines(void)
{
	cwrite("Your terminal sends whole lines, so arrow keys, vi and kc do not work here.\r\n"
	       "Press Ctrl-C and type:  stty raw -echo; nc ADDRESS PORT; stty sane\r\n");
}

/* What read_key gives: a letter as it is, and one of these for the other keys. */
#define KEY_NONE     0		/* a signal has ended the read() */
#define KEY_UP      -1
#define KEY_DOWN    -2
#define KEY_LEFT    -3
#define KEY_RIGHT   -4
#define KEY_PGUP    -5
#define KEY_PGDN    -6
#define KEY_HOME    -7
#define KEY_END     -8
#define KEY_DELETE  -9
#define KEY_F1      -11		/* and so on down to F10 */
#define KEY_F2      -12
#define KEY_F3      -13
#define KEY_F4      -14
#define KEY_F5      -15
#define KEY_F6      -16
#define KEY_F7      -17
#define KEY_F8      -18
#define KEY_F9      -19
#define KEY_F10     -20

/*
 * The next key.  The keys that are no letter come as several bytes:
 *
 *   ESC [ A/B/C/D  ESC O A/B/C/D     -> arrows
 *   ESC [ H / F    ESC [ 1 ~ / 4 ~   -> Home / End
 *   ESC [ 3 ~                        -> Delete
 *   ESC [ 5 ~  / 6 ~                 -> PgUp / PgDn
 *   ESC O P/Q/R/S                    -> F1..F4 (VT100)
 *   ESC [ 1 1 ~ ... 2 1 ~            -> F1..F10 (xterm)
 *
 * With Shift or Ctrl held down there is a second number: ESC [ 1 ; 2 C.  Anything else
 * after ESC is ESC itself.
 */
static int read_key(void)
{
	int c = read_one();
	if (c != 0x1B) return c < 0 ? KEY_NONE : c;

	const int lead = read_one();
	if (lead != '[' && lead != 'O') return 0x1B;
	int num = 0, second = 0;
	while (((c = read_one()) >= '0' && c <= '9') || c == ';') {
		if (c == ';') second = 1;
		if (!second)  num = num * 10 + c - '0';
	}
	switch (c) {
	case 'A': return KEY_UP;
	case 'B': return KEY_DOWN;
	case 'C': return KEY_RIGHT;
	case 'D': return KEY_LEFT;
	case 'H': return KEY_HOME;
	case 'F': return KEY_END;
	case 'P': case 'Q': case 'R': case 'S':
		return KEY_F1 - (c - 'P');
	case '~':
		switch (num) {
		case 1: return KEY_HOME;
		case 3: return KEY_DELETE;
		case 4: return KEY_END;
		case 5: return KEY_PGUP;
		case 6: return KEY_PGDN;
		}
		if (num >= 11 && num <= 15) return KEY_F1 - (num - 11);
		if (num >= 17 && num <= 21) return KEY_F6 - (num - 17);	/* there is no 16 */
	}
	return 0x1B;
}

/* Push line onto the history ring (hist[0] = most recent).  No-op on
 * empty input or exact duplicate of the previous entry. */
static void history_add(const char *line)
{
	if (!line[0]) return;
	if (hist_count > 0 && !ustrcmp(line, hist[0])) return;

	int n = hist_count < HIST_MAX ? hist_count : HIST_MAX - 1;
	for (int i = n - 1; i >= 0; i--)
		for (int j = 0; j < LINE_MAX; j++)
			hist[i + 1][j] = hist[i][j];
	size_t j = 0;
	while (line[j] && j < LINE_MAX - 1) { hist[0][j] = line[j]; j++; }
	hist[0][j] = '\0';
	if (hist_count < HIST_MAX) hist_count++;
}

/* The line at the prompt while it is typed.  When it is wider than the window it goes on in the
 * next row.  Letters are counted from the beginning of the prompt, so letter n is in row n / cols. */
struct line {
	char  *text;
	size_t len, at;		/* bytes in it, and the one where the cursor is */
	size_t cols;		/* how many letters fit into a row, 0: nobody knows */
	int    echo;		/* 0: the other side shows the line, see must_echo */
};

/* A letter outside of ASCII has more than one byte (UTF-8).  Is this one of the others? */
static int further(char c) { return (c & 0xc0) == 0x80; }

/* How many letters stand before byte n of the line, with the prompt. */
static size_t line_letters(const struct line *l, size_t n)
{
	size_t k = prompt_letters();
	for (size_t i = 0; i < n; i++) k += !further(l->text[i]);
	return k;
}

/* Write into p what brings the cursor from letter `from` to letter `to`. */
static char *cursor_to(char *p, size_t from, size_t to, size_t cols)
{
	const size_t row = cols ? from / cols : 0, wanted = cols ? to / cols : 0;
	if (from == to) return p;
	if (row != wanted) {
		*p++ = '\033'; *p++ = '[';
		p = udec(p, (long)(row > wanted ? row - wanted : wanted - row));
		*p++ = row > wanted ? 'A' : 'B';
	}
	*p++ = '\033'; *p++ = '[';
	p = udec(p, (long)(cols ? to % cols + 1 : to > from ? to - from : from - to));
	*p++ = cols ? 'G' : to > from ? 'C' : 'D';
	return p;
}

/* The line has changed from byte `from` on, and the cursor is still at letter `now`.  `shorter`:
 * something behind its end is to go. */
static void line_show(const struct line *l, size_t from, size_t now, int shorter)
{
	char out[4 * LINE_MAX], *p = out;
	size_t n = line_letters(l, from);
	if (!l->echo) return;
	if (!l->cols && !from && now != n) {	/* it may have more rows, and nobody knows */
		cputc('\r');
		prompt();
		now = n;
	}
	p = cursor_to(p, now, n, l->cols);
	for (size_t i = from; i < l->len; i++) {
		*p++ = l->text[i];
		if (i + 1 < l->len && further(l->text[i + 1])) continue;
		/* After a letter in the last column the cursor would stay there until the next
		 * one comes.  It is sent on at once, so that its place is always known. */
		n++;
		if (l->cols && n % l->cols == 0) { *p++ = ' '; *p++ = '\r'; }
	}
	if (shorter) { *p++ = '\033'; *p++ = '['; *p++ = 'J'; }
	p = cursor_to(p, n, line_letters(l, l->at), l->cols);
	cwriten(out, (size_t)(p - out));
}

/* The cursor goes to byte `at` of the line. */
static void line_go(struct line *l, size_t at)
{
	char out[32];
	const size_t now = line_letters(l, l->at);
	l->at = at;
	if (l->echo) cwriten(out, (size_t)(cursor_to(out, now, line_letters(l, at), l->cols) - out));
}

/* One letter to the left or to the right, or stay at the end. */
static size_t line_left(const struct line *l)
{
	size_t at = l->at;
	if (at > 0) do at--; while (at > 0 && further(l->text[at]));
	return at;
}

static size_t line_right(const struct line *l)
{
	size_t at = l->at;
	if (at < l->len) do at++; while (at < l->len && further(l->text[at]));
	return at;
}

static void line_insert(struct line *l, const char *letter, size_t bytes)
{
	const size_t now = line_letters(l, l->at), from = l->at;
	for (size_t i = l->len; i > from; i--) l->text[i - 1 + bytes] = l->text[i - 1];
	for (size_t i = 0; i < bytes; i++) l->text[from + i] = letter[i];
	l->len += bytes;
	l->at  += bytes;
	line_show(l, from, now, 0);
}

/* The bytes from `from` up to `to` go, and the cursor stands where they were. */
static void line_cut(struct line *l, size_t from, size_t to)
{
	const size_t now = line_letters(l, l->at);
	if (from == to) return;
	for (size_t i = to; i < l->len; i++) l->text[from + i - to] = l->text[i];
	l->len -= to - from;
	l->at   = from;
	line_show(l, from, now, 1);
}

/* Another line in its place, out of the history. */
static void line_set(struct line *l, const char *text)
{
	const size_t now = line_letters(l, l->at);
	for (l->len = 0; text[l->len]; l->len++) l->text[l->len] = text[l->len];
	l->at = l->len;
	line_show(l, 0, now, 1);
}

/*
 * Set by the SIGINT handler (installed in _start) when the user hits
 * Ctrl-C.  read_line checks it on every loop iteration, clears the
 * partial input, and re-prompts -- so the shell feels like bash:
 * type "ec" Ctrl-C, line gone, fresh prompt.
 */
/* A program that runs gets its Ctrl-C itself: it is in front then,
 * and the shell is not.  Both are for the moment of its start. */

__attribute__((used))
static void sigint_handler(int sig)
{
	(void)sig;
	if (me()->starting) { me()->starting = CTRL_C; return; }
	cwrite("^C\r\n");
	sigint_pending = 1;
}

/* SIGHUP: a telnet connection has ended.  The signal ends the read()
 * that waits for a key, and read_line does the rest. */
__attribute__((used))
static void sighup_handler(int sig)
{
	(void)sig;
	hung_up = 1;
}

/* The window has another size, so kc has to draw again.  It looks at this before it waits for
 * a key; while it waits, the signal ends the read(). */
static volatile int window_new;

__attribute__((used))
static void sigwinch_handler(int sig)
{
	(void)sig;
	window_new = 1;
}

/*
 * kc runs in the shell, so the shell's SIGINT handler would draw "^C" over
 * its panels.  These helpers install SIG_IGN while kc has the screen and put
 * the shell's handler back afterwards.  sigint_pending is also cleared on
 * enter (in case the shell saw a Ctrl-C that hadn't been observed yet) and on
 * exit.  save[1] is for SIGWINCH.
 */
static void kc_signals(struct sigaction save[2])
{
	const struct sigaction ign   = { .sa_handler = SIG_IGN_PTR };
	const struct sigaction winch = { .sa_handler = sigwinch_handler };
	sys_sigaction(SIGINT, &ign, &save[0]);
	sys_sigaction(SIGWINCH, &winch, &save[1]);
	sigint_pending = 0;
}

static void kc_signals_back(const struct sigaction save[2])
{
	sys_sigaction(SIGINT, &save[0], 0);
	sys_sigaction(SIGWINCH, &save[1], 0);
	sigint_pending = 0;
}

static void jobs_tell(void);
static void jobs_hang_up(void);

/* One line, into a buffer of LINE_MAX.  The keys are those of the terminals that everybody has: the
 * arrows, Home and End, or Ctrl-A and Ctrl-E as in Emacs and ksh, Delete and Backspace.  Ctrl-U
 * throws away what stands before the cursor, and Ctrl-D in an empty line is exit. */
static void read_line(char *buf)
{
	struct line l = { .text = buf, .echo = 1 };
	int hist_pos = -1;	/* -1 = currently editing a fresh line */
	int special = 0;	/* such a key was pressed */
	int k;

	do {
		if (sigint_pending || hung_up) {
			if (hung_up) { jobs_hang_up(); me()->arrows = 0; }
			hung_up = sigint_pending = 0;
			l.len = l.at = 0;
			hist_pos = -1;
			cwrite("\033[J");	/* the line may have had more rows */
			jobs_tell();
			prompt();
		}
		k = read_key();
		if (k == KEY_NONE) { sys_yield(); continue; }
		if (!l.len) l.echo = must_echo();
		l.cols = window().ws_col;	/* a phone may have been turned */
		special |= k < 0;

		switch (k) {
		case KEY_UP:
			if (hist_pos + 1 < hist_count) line_set(&l, hist[++hist_pos]);
			break;
		case KEY_DOWN:
			if (hist_pos > 0)       line_set(&l, hist[--hist_pos]);
			else if (hist_pos == 0) { hist_pos = -1; line_set(&l, ""); }
			break;
		case KEY_LEFT:   line_go(&l, line_left(&l));  break;
		case KEY_RIGHT:  line_go(&l, line_right(&l)); break;
		case KEY_HOME: case CTRL('A'): line_go(&l, 0);     break;
		case KEY_END:  case CTRL('E'): line_go(&l, l.len); break;
		case KEY_DELETE: line_cut(&l, l.at, line_right(&l)); break;
		case 0x08: case 0x7F: line_cut(&l, line_left(&l), l.at); break;
		case CTRL('U'):  line_cut(&l, 0, l.at); break;
		case CTRL('D'):
			if (!l.len) { line_set(&l, "exit"); k = '\r'; }
			break;
		case '\t': k = ' ';
			/* fall through */
		default:
			if (k >= ' ' && !further((char)k)) {
				char letter[4] = { (char)k };
				size_t n = 1, all = k >= 0xf0 ? 4 : k >= 0xe0 ? 3 : k >= 0xc0 ? 2 : 1;
				while (n < all && further((char)(k = read_one()))) letter[n++] = (char)k;
				if (n == all && l.len + n < LINE_MAX) line_insert(&l, letter, n);
			}
		}
	} while (k != '\r' && k != '\n');

	line_go(&l, l.len);		/* what comes now begins below the whole line */
	if (l.echo) cwrite("\r\n");
	buf[l.len] = '\0';
	/* Their terminal has shown the keys and not what became of them. */
	if (special && !l.echo) {
		prompt(); cwrite(buf); cwrite("\r\n");
		if (!me()->arrows) me()->arrows = 1;
	}
	history_add(buf);
}

/* -------- tokenize on spaces -------- */

static int tokenize(char *line, char *argv[], int max)
{
	int argc = 0;
	char *p = line;
	while (*p && argc < max) {
		while (*p == ' ' || *p == '\t') p++;
		if (!*p) break;
		argv[argc++] = p;
		while (*p && *p != ' ' && *p != '\t') p++;
		if (*p) { *p = '\0'; p++; }
	}
	return argc;
}

/* -------- command implementations -------- */

/* No line is wider than 45 columns: that is what a phone shows.  In several writes, because one
 * of more than 2 KB prints nothing: allocb gets no more from kmalloc. */
static void cmd_help(int argc, char *argv[])
{
	(void)argc; (void)argv;
	cwrite(
	"kappara, a small Unix-like system for ARM\r\n"
	"\r\n"
	"Ask in your own words:\r\n"
	"  tellme how much memory is free\r\n"
	"Read the manual page of a command:\r\n"
	"  man ls       (man alone lists the pages)\r\n"
	"\r\n"
	"files\r\n"
	"  ls, ll       list a folder, ll with sizes\r\n"
	"  cd, pwd      go to a folder, where am I\r\n"
	"  cat, more    show a file, page by page\r\n"
	"  head, tail   the start or end of a file\r\n"
	"  grep, wc     search in it, count\r\n"
	"  vi, ked      edit a file\r\n"
	"  kc           file manager\r\n"
	"  cp, mv, rm   copy, move or rename, remove\r\n"
	"  touch, echo  make an empty file, write one\r\n"
	"  append       add a line to a file\r\n"
	"  mkdir, rmdir make or remove a folder\r\n"
	"  mount, mkfs  file systems and disks\r\n"
	"\r\n");
	cwrite(
	"programs\r\n"
	"  ps           what is running\r\n"
	"  status       what the system is doing now\r\n"
	"  kill         end one, by its number\r\n"
	"  load cpu &   run it in the background\r\n"
	"  jobs         what runs there or is stopped\r\n"
	"  fg, bg       go on with one, in front or not\r\n"
	"  exec, spawn  run a file, start a thread\r\n"
	"  date         date and time, set the clock\r\n"
	"  uptime, pid  since when, the shell's number\r\n"
	"  nm, ldd      look into a program,\r\n"
	"  objdump      its libraries and its code\r\n"
	"  test all     check the kernel\r\n"
	"  load all     put the system under load\r\n"
	"  ftrace       which kernel functions run\r\n"
	"\r\n"
	"network\r\n"
	"  ifconfig     addresses\r\n"
	"  netstat      connections and traffic\r\n"
	"  ping, host   is it there, its address\r\n"
	"  tcpconnect   talk to a server\r\n"
	"  dhcpagent    get an address; runs at boot\r\n"
	"  ntpd         keeps the clock; runs at boot\r\n"
	"  ntpdate      ask a time server once\r\n"
	"  modeld       offer the model over HTTP\r\n"
	"  telnet and FTP into kappara always work\r\n"
	"  exit         end a telnet connection\r\n"
	"\r\n"
	"the rest\r\n"
	"  teach        teach tellme something new\r\n"
	"  stty         how big is this window\r\n"
	"  vc           go to another terminal\r\n"
	"  mknod        make a device file\r\n"
	"  strsetup -c  show the STREAMS drivers\r\n"
	"  dispadmin    choose the scheduler\r\n"
	"  open, read, write, close, push, pop\r\n"
	"               try a device by hand\r\n"
	"  halt         switch the machine off\r\n"
	"\r\n"
	"The system shows itself in /proc, its\r\n"
	"devices are in /dev. Files you want to keep\r\n"
	"belong in /home.\r\n");
}

static void cmd_pid(int argc, char *argv[])
{
	(void)argc; (void)argv;
	cprint_long(sys_getpid());
	cwrite("\r\n");
}

/* cmd_ls and cmd_ll moved to standalone /usr/bin/ls and
 * /usr/bin/ll.  The shell dispatcher's default branch executes
 * them via execve once they're not matched by a builtin name. */

static void cmd_cd(int argc, char *argv[])
{
	const char *target = (argc > 1) ? argv[1] : "/";
	char path[128];
	resolve_path(target, path, sizeof(path));
	/* SYS_chdir does the directory check (verifies path is INODE_DIR)
	 * and updates the kernel's per-process cwd so anything we exec
	 * sees the right cwd via the same syscall. */
	if (sys_chdir(path) < 0) {
		cwrite("cd: no such directory: ");
		cwrite(path); cwrite("\r\n");
		return;
	}
	size_t i = 0;
	while (path[i] && i + 1 < sizeof(cwd)) { cwd[i] = path[i]; i++; }
	cwd[i] = '\0';
}

static void cmd_pwd(int argc, char *argv[])
{
	(void)argc; (void)argv;
	cwrite(cwd); cwrite("\r\n");
}

static void cmd_touch(int argc, char *argv[])
{
	if (argc < 2) { cwrite("usage: touch <path>\r\n"); return; }
	char path[128];
	resolve_path(argv[1], path, sizeof(path));
	long r = sys_creat(path);
	if (r < 0) {
		cwrite("touch: failed: "); cwrite(path); cwrite("\r\n");
	}
}

static void cmd_mkdir(int argc, char *argv[])
{
	if (argc < 2) { cwrite("usage: mkdir <path>\r\n"); return; }
	char path[128];
	resolve_path(argv[1], path, sizeof(path));
	long r = sys_mkdir(path);
	if (r < 0) {
		cwrite("mkdir: failed: "); cwrite(path); cwrite("\r\n");
	}
}

/* cmd_rm moved to standalone /usr/bin/rm. */

static void cmd_rmdir(int argc, char *argv[])
{
	if (argc < 2) { cwrite("usage: rmdir <path>\r\n"); return; }
	char path[128];
	resolve_path(argv[1], path, sizeof(path));
	long r = sys_rmdir(path);
	if (r < 0) {
		cwrite("rmdir: failed (not empty?): ");
		cwrite(path); cwrite("\r\n");
	}
}

static void cmd_append(int argc, char *argv[])
{
	if (argc < 3) { cwrite("usage: append <path> <text...>\r\n"); return; }
	char path[128];
	resolve_path(argv[1], path, sizeof(path));
	long fd = sys_open(path, 0);
	if (fd < 0) { cwrite("append: cannot open '");
		      cwrite(path); cwrite("'\r\n"); return; }
	if (sys_seek((int)fd, 0, SEEK_END) < 0) {
		cwrite("append: seek failed\r\n");
		sys_close((int)fd); return;
	}
	char buf[256];
	size_t off = 0;
	for (int i = 2; i < argc; i++) {
		if (i > 2 && off + 1 < sizeof(buf)) buf[off++] = ' ';
		size_t l = ustrlen(argv[i]);
		if (off + l > sizeof(buf)) l = sizeof(buf) - off;
		for (size_t j = 0; j < l; j++) buf[off + j] = argv[i][j];
		off += l;
	}
	if (off + 1 < sizeof(buf)) buf[off++] = '\n';
	long w = sys_write((int)fd, buf, off);
	cwrite("wrote "); cprint_long(w); cwrite(" bytes\r\n");
	sys_close((int)fd);
}

static void cmd_open(int argc, char *argv[])
{
	if (argc < 2) { cwrite("usage: open <path>\r\n"); return; }
	if (fd_user >= 0) { sys_close(fd_user); fd_user = -1; }
	char path[128];
	resolve_path(argv[1], path, sizeof(path));
	long fd = sys_open(path, 0);
	if (fd < 0) { cwrite("open: failed\r\n"); return; }
	fd_user = (int)fd;
	cwrite("fd="); cprint_long(fd); cwrite("\r\n");
}

static void cmd_close(int argc, char *argv[])
{
	(void)argc; (void)argv;
	if (fd_user < 0) { cwrite("no open fd\r\n"); return; }
	sys_close(fd_user);
	fd_user = -1;
}

static void cmd_read(int argc, char *argv[])
{
	if (fd_user < 0) { cwrite("no open fd\r\n"); return; }
	long want = (argc > 1) ? uparse_long(argv[1]) : 128;
	if (want <= 0 || want > 256) want = 128;
	char buf[256];
	long n = sys_read(fd_user, buf, (size_t)want);
	if (n <= 0) {
		cwrite("read: ");
		cprint_long(n);
		cwrite("\r\n");
		return;
	}
	for (long i = 0; i < n; i++) {
		if (buf[i] == '\n') cputc('\r');
		cputc(buf[i]);
	}
	if (n > 0 && buf[n - 1] != '\n')
		cwrite("\r\n");
}

static void cmd_write(int argc, char *argv[])
{
	if (fd_user < 0) { cwrite("no open fd\r\n"); return; }
	if (argc < 2) { cwrite("usage: write <text>\r\n"); return; }
	char buf[256];
	size_t off = 0;
	for (int i = 1; i < argc; i++) {
		if (i > 1 && off + 1 < sizeof(buf))
			buf[off++] = ' ';
		size_t l = ustrlen(argv[i]);
		if (off + l > sizeof(buf)) l = sizeof(buf) - off;
		for (size_t j = 0; j < l; j++) buf[off + j] = argv[i][j];
		off += l;
	}
	long w = sys_write(fd_user, buf, off);
	cprint_long(w); cwrite(" bytes\r\n");
}

static void cmd_push(int argc, char *argv[])
{
	if (fd_user < 0) { cwrite("no open fd\r\n"); return; }
	if (argc < 2) { cwrite("usage: push <module>\r\n"); return; }
	long r = sys_ioctl(fd_user, I_PUSH, (long)(unsigned long)argv[1]);
	cwrite("push: "); cprint_long(r); cwrite("\r\n");
}

static void cmd_pop(int argc, char *argv[])
{
	(void)argc; (void)argv;
	if (fd_user < 0) { cwrite("no open fd\r\n"); return; }
	long r = sys_ioctl(fd_user, I_POP, 0);
	cwrite("pop: "); cprint_long(r); cwrite("\r\n");
}

static void cmd_cat(int argc, char *argv[])
{
	if (argc < 2) { cwrite("usage: cat <path>\r\n"); return; }
	char path[128];
	resolve_path(argv[1], path, sizeof(path));
	long fd = sys_open(path, 0);
	if (fd < 0) { cwrite("cat: cannot open '"); cwrite(path);
		      cwrite("'\r\n"); return; }
	char buf[256];
	long n;
	while ((n = sys_read((int)fd, buf, sizeof(buf))) > 0) {
		for (long i = 0; i < n; i++) {
			if (buf[i] == '\n') cputc('\r');
			cputc(buf[i]);
		}
	}
	sys_close((int)fd);
}

/* vc <n> <text...>  -- write text to /dev/tty<n> without doing the
 * resolve_path / open dance the echo command does.  Lets you put
 * something into an INACTIVE tty's cell buffer; the bytes show up
 * when you switch to that tty via Ctrl-X N. */
static void cmd_vc(int argc, char *argv[])
{
	if (argc < 3) {
		cwrite("usage: vc <n> <text...>\r\n");
		return;
	}
	/* argv[1] is a single ASCII digit */
	if (argv[1][0] < '0' || argv[1][0] > '9' || argv[1][1] != '\0') {
		cwrite("vc: <n> must be a single digit\r\n");
		return;
	}
	char path[16];
	path[0] = '/'; path[1] = 'd'; path[2] = 'e'; path[3] = 'v';
	path[4] = '/'; path[5] = 't'; path[6] = 't'; path[7] = 'y';
	path[8] = argv[1][0]; path[9] = '\0';
	long fd = sys_open(path, 0);
	if (fd < 0) {
		cwrite("vc: cannot open "); cwrite(path); cwrite("\r\n");
		return;
	}
	char buf[256];
	size_t off = 0;
	for (int i = 2; i < argc; i++) {
		if (i > 2 && off + 1 < sizeof(buf)) buf[off++] = ' ';
		size_t l = ustrlen(argv[i]);
		if (off + l > sizeof(buf)) l = sizeof(buf) - off;
		for (size_t j = 0; j < l; j++) buf[off + j] = argv[i][j];
		off += l;
	}
	if (off + 2 < sizeof(buf)) { buf[off++] = '\r'; buf[off++] = '\n'; }
	(void)sys_write((int)fd, buf, off);
	sys_close((int)fd);
	cwrite("vc: wrote to "); cwrite(path); cwrite("\r\n");
}

static void cmd_echo(int argc, char *argv[])
{
	if (argc < 3) { cwrite("usage: echo <path> <text...>\r\n"); return; }
	char path[128];
	resolve_path(argv[1], path, sizeof(path));
	long fd = sys_open(path, O_TRUNC);
	if (fd < 0) { cwrite("echo: cannot open '"); cwrite(path);
		      cwrite("'\r\n"); return; }

	char buf[256];
	size_t off = 0;
	for (int i = 2; i < argc; i++) {
		if (i > 2 && off + 1 < sizeof(buf))
			buf[off++] = ' ';
		size_t l = ustrlen(argv[i]);
		if (off + l > sizeof(buf)) l = sizeof(buf) - off;
		for (size_t j = 0; j < l; j++) buf[off + j] = argv[i][j];
		off += l;
	}
	if (off + 1 < sizeof(buf)) buf[off++] = '\n';

	long w = sys_write((int)fd, buf, off);
	cwrite("wrote "); cprint_long(w); cwrite(" bytes\r\n");
	sys_close((int)fd);
}

/* A program that has the whole screen tells the terminal so: what it draws is no text to keep. */
static void vt_whole_screen(void) { cwrite("\033[?1049h\033[2J\033[H"); }
static void vt_end_screen(void)   { cwrite("\033[2J\033[H\033[?1049l"); }

/*
 * Spawnable worker.  cmd_spawn hands sys_spawn a function pointer to
 * this; the kernel sets the new thread up at EL0 with arg in x0.
 *
 * We can't legally call cwrite here without locking -- two user
 * threads writing into /dev/console at the same time interleave at
 * the byte level.  For a learning demo that's a feature, not a bug:
 * the worker's lines wind up interspersed with the shell's, which
 * proves they're real concurrent threads.
 */
__attribute__((used))
static void worker_main(long arg)
{
	/* Loop "forever" -- enough iterations that an interactive
	 * `kill <tid>` has time to land.  Each sys_yield is an SVC,
	 * so check_signals on its way back means a pending fatal
	 * signal terminates the worker within one tick. */
	for (int i = 0; i < 100000; i++) {
		if ((i % 20000) == 0) {
			char buf[80];
			const char *p = "worker: tid=";
			char *q = buf;
			while (*p) *q++ = *p++;
			q = udec(q, sys_getpid());
			const char *p2 = " arg=";
			while (*p2) *q++ = *p2++;
			q = udec(q, arg);
			const char *p3 = " iter=";
			while (*p3) *q++ = *p3++;
			udec(q, i);
			sys_log(buf);
		}
		sys_yield();
	}
	sys_exit(0);
}

static void cmd_spawn(int argc, char *argv[])
{
	long a = (argc > 1) ? uparse_long(argv[1]) : 0;
	long tid = sys_spawn(worker_main, a);
	cwrite("spawn: tid=");
	cprint_long(tid);
	cwrite("\r\n");
}

/* stty                        how big the window is
 * stty rows 40 columns 100    set it.  The iPhone app tells by itself, but a serial line,
 *                             telnet and nc cannot. */
static void cmd_stty(int argc, char *argv[])
{
	struct winsize w = window();
	if (argc < 2) {
		if (!w.ws_row && !w.ws_col) {
			cwrite("The size of this window is not known. Set it:\r\n"
			       "stty rows 24 columns 80\r\n");
			return;
		}
		cwrite("rows ");      cprint_long(w.ws_row);
		cwrite("; columns "); cprint_long(w.ws_col);
		cwrite("\r\n");
		return;
	}
	for (int i = 1; i < argc; i += 2) {
		long n = i + 1 < argc ? uparse_long(argv[i + 1]) : 0;
		if (n > 0 && n < 1000 && !ustrcmp(argv[i], "rows")) {
			w.ws_row = (uint16_t)n;
		} else if (n > 0 && n < 1000 && !ustrcmp(argv[i], "columns")) {
			w.ws_col = (uint16_t)n;
		} else {
			cwrite("usage: stty [rows N] [columns N]\r\n");
			return;
		}
	}
	if (sys_ioctl(fd_console, TIOCSWINSZ, (long)(unsigned long)&w) < 0)
		cwrite("stty: failed\r\n");
}

/* halt -- switch the machine off. */
static void cmd_halt(int argc, char *argv[])
{
	(void)argc; (void)argv;
	sys_halt();
}

/* -------- jobs (ADR-0030) --------
 *
 * What one line starts is a job: a program, or the two of a pipe.  A job is a process group,
 * and the terminal belongs to one group at a time, the one in front: the shell itself, or the
 * job that it waits for.  Ctrl-C and Ctrl-Z reach that group and no other, and a job in the
 * background that wants to read a key is stopped (tty_access in uts/os/io/tty.c).
 *
 * The shell does not hear when something happens to a job in the background.  It asks for each
 * one before it prompts. */

#define JOBS_MAX	64	/* for each terminal */
#define STOPPED		256	/* see job_run */

struct job {
	int  pgrp;		/* the group: see job_group.  0: a free place */
	int  tid[2];		/* the programs.  0: ended, or there is none */
	int  stopped[2];
	int  status;		/* what the last program ended with, as waitpid says it */
	int  news;		/* the user has not been told yet */
	int  turn;		/* fg and bg take the highest */
	int  has_keys;		/* it was stopped, and had set the terminal like this */
	struct termios keys;
	char line[LINE_MAX];
};

/* On the stack of its shell: 12 KB each. */
struct jobs {
	struct job     job[JOBS_MAX];
	int            turns;
	unsigned       started;	/* so many until now */
	int            group;	/* the shell's own */
	struct termios mine;	/* the terminal as the shell wants it: see tty_line */
};

/* The shell edits its line itself, so its terminal passes on each key and shows
 * nothing.  A program expects what Unix gives it: the terminal shows what is
 * typed, Backspace works, and read() returns a line. */
static struct termios tty_line(void)
{
	struct termios t = me()->jobs->mine;
	t.c_lflag |= ICANON | ECHO | ECHOE | ECHOK;
	return t;
}

/* EXTPROC is not the shell's and not a program's: telnetd sets it for nc. */
static void tty_set(struct termios t)
{
	struct termios is;
	if (sys_ioctl(fd_console, TCGETA, (long)(unsigned long)&is) < 0) return;
	t.c_lflag = (t.c_lflag & ~(unsigned)EXTPROC) | (is.c_lflag & EXTPROC);
	(void)sys_ioctl(fd_console, TCSETA, (long)(unsigned long)&t);
}

static int job_ended(const struct job *j)
{
	return !j->tid[0] && !j->tid[1];
}

/* As in all Unix shells: none of its programs runs. */
static int job_stopped(const struct job *j)
{
	return !job_ended(j) && (!j->tid[0] || j->stopped[0]) && (!j->tid[1] || j->stopped[1]);
}

/* Ask the kernel about a program of the job.  1: there was news. */
static int job_ask(struct job *j, int i, int options)
{
	int  how = 0;
	long r = sys_waitpid(j->tid[i], &how, options);
	if (r == 0 || r == -EINTR) return 0;
	if (r > 0 && (how & 0xff) == 0177) {
		j->stopped[i] = 1;
	} else if (r > 0 && how == 0177777) {
		j->stopped[i] = 0;
	} else {
		if (i || !j->tid[1]) j->status = r > 0 ? how : 0;
		j->tid[i] = 0;
	}
	j->news = 1;
	return 1;
}

/* [2] Stopped   vi notes.txt */
static void job_show(struct job *j)
{
	char text[32], *p = text;
	const int code = j->status >> 8 & 0xff, sig = j->status & 0x7f;
	const char *word = !job_ended(j) ? job_stopped(j) ? "Stopped" : "Running"
			 : sig ? "Signal " : code ? "Exit " : "Done";
	*p++ = '[';
	p = udec(p, j - me()->jobs->job + 1);
	*p++ = ']';
	*p++ = ' ';
	char *const start = p;
	while (*word) *p++ = *word++;
	if (job_ended(j) && (sig || code)) p = udec(p, sig ? sig : code);
	do *p++ = ' '; while (p < start + 10);
	*p = '\0';
	cwrite(text); cwrite(j->line); cwrite("\r\n");
	j->news = 0;
	if (job_ended(j)) j->pgrp = 0;
}

/* What has happened since the last prompt. */
static void jobs_look(void)
{
	for (struct job *j = me()->jobs->job; j < me()->jobs->job + JOBS_MAX; j++)
		for (int i = 0; j->pgrp && i < 2; i++)
			while (j->tid[i] && job_ask(j, i, WNOHANG | WUNTRACED | WCONTINUED)) ;
}

static void jobs_tell(void)
{
	jobs_look();
	for (struct job *j = me()->jobs->job; j < me()->jobs->job + JOBS_MAX; j++)
		if (j->pgrp && j->news && (job_ended(j) || job_stopped(j))) job_show(j);
}

/* The line of the terminal is gone.  The kernel has told the job in front already.  The stopped
 * ones could never be asked for again, so they end too.  What runs in the background goes on, and
 * the next one who comes to this terminal finds it with jobs. */
static void jobs_hang_up(void)
{
	jobs_look();
	for (struct job *j = me()->jobs->job; j < me()->jobs->job + JOBS_MAX; j++)
		if (j->pgrp && job_stopped(j)) {
			(void)sys_kill(-j->pgrp, SIGHUP);
			(void)sys_kill(-j->pgrp, SIGCONT);
		}
}

static int jobs_stopped(void)
{
	int n = 0;
	jobs_look();
	for (struct job *j = me()->jobs->job; j < me()->jobs->job + JOBS_MAX; j++)
		n += j->pgrp && job_stopped(j);
	return n;
}

/* The job has the terminal.  Wait until it ends or stops, and take the terminal back. */
static void job_front(struct job *j)
{
	j->stopped[0] = j->stopped[1] = 0;
	for (int i = 0; i < 2; i++)
		while (j->tid[i] && !j->stopped[i])
			(void)job_ask(j, i, WUNTRACED);
	(void)sys_tcsetpgrp(fd_console, me()->jobs->group);

	const int sig = j->status & 0x7f;
	if (job_ended(j)) {
		/* Whoever pressed Ctrl-C knows why it ended. */
		if (sig && sig != SIGINT && sig != SIGPIPE) job_show(j);
		j->pgrp = 0;
	} else {
		j->has_keys = sys_ioctl(fd_console, TCGETA, (long)(unsigned long)&j->keys) >= 0;
		j->turn = ++me()->jobs->turns;
		if (!(j->keys.c_lflag & ECHO)) cwrite("\r\n");	/* else ldterm has done it */
	}
	tty_set(me()->jobs->mine);
}

/* The group for a new job.
 *
 * In other Unix systems a group has the number of its first program, which puts itself into it
 * between fork and exec.  Here execve starts the program at once, so whoever started it could
 * only move it afterwards.  By then it may have started another one, which would stay behind,
 * and Ctrl-C may have been pressed.  So the shell goes into the group first, and the programs
 * are born in it.  Its number is above those of all programs (MAXPID in uts/os/proc/sched.c),
 * and different for each shell and each job. */
static int job_group(void)
{
	struct jobs *jobs = me()->jobs;
	int group;
	do group = (int)(30000 * (1 + jobs->started++ % 60000)) + jobs->group;
	while (sys_kill(-group, 0) >= 0);	/* a job of long ago still has it */
	return group;
}

/* Start one more program in the job.  0: there is no such program. */
static int job_start(struct job *j, const char *path, char *const *argv)
{
	long tid = sys_execve(path, (const char *const *)argv);
	if (tid < 0) return 0;
	j->tid[j->tid[0] != 0] = (int)tid;
	return 1;
}

/* The line of a job: its words, with one space between them. */
static size_t job_words(char *line, size_t at, char *const *argv)
{
	for (; *argv; argv++) {
		if (at && at + 1 < LINE_MAX) line[at++] = ' ';
		for (const char *p = *argv; *p && at + 1 < LINE_MAX; p++) line[at++] = *p;
	}
	line[at] = '\0';
	return at;
}

/* Run a program, or two with a pipe between them when `right` is not NULL.  They inherit the
 * shell's fds.  Like a real shell's fork+exec but without the fork: sys_execve makes a new
 * process here.  argv ends with a NULL, and argv[0] is the name.
 *
 * In front, the shell waits.  What the last program ended with, from 0 to 255; STOPPED when it
 * was stopped, or runs in the background; -1 when one of them cannot be loaded, and then `bad`
 * says which.
 *
 * The pipe is SVR4's pipe(2) + dup2(2) dance.  The shell mutates its OWN fd table around each
 * sys_execve so the child inherits the right view:
 *   - left  child: fd 1 (stdout) -> pipe write end
 *   - right child: fd 0 (stdin)  -> pipe read end
 * Neither child gets the two ends themselves (FD_CLOEXEC, ADR-0037), only the one that stands on its
 * fd 0 or 1.  With a read end of its own the left one would wait for ever at a full pipe when the
 * right one has ended, and with a write end of its own the right one would never see EOF. */
static int job_run(const char *lpath, char *const *left, const char *rpath, char *const *right,
		   int background, const char **bad)
{
	struct job *j = me()->jobs->job, *const end = j + JOBS_MAX;
	while (j < end && j->pgrp) j++;
	if (j == end) {
		cwrite("64 jobs are the most for one terminal.\r\nEnd one first: jobs, kill %1\r\n");
		return STOPPED;
	}
	j->tid[0] = j->tid[1] = j->stopped[0] = j->stopped[1] = 0;
	j->status = j->news = j->has_keys = 0;
	size_t at = job_words(j->line, 0, left);
	if (right) {
		char *const pipe_sign[] = { "|", 0 };
		at = job_words(j->line, at, pipe_sign);
		(void)job_words(j->line, at, right);
	}

	int fds[2], started;
	if (right && sys_pipe(fds) < 0) {
		cwrite("pipe: failed\r\n");
		return STOPPED;
	}
	if (right) {
		(void)sys_fcntl(fds[0], F_SETFD, FD_CLOEXEC);
		(void)sys_fcntl(fds[1], F_SETFD, FD_CLOEXEC);
	}
	me()->starting = 1;
	j->pgrp = job_group();
	(void)sys_setpgid(0, j->pgrp);
	if (!background) {
		tty_set(tty_line());
		(void)sys_tcsetpgrp(fd_console, j->pgrp);
	}
	if (!right) {
		started = job_start(j, lpath, left);
		if (!started) *bad = left[0];
	} else {
		long saved = sys_dup(1);
		sys_dup2(fds[1], 1);
		started = job_start(j, lpath, left);
		if (!started) *bad = left[0];
		sys_dup2((int)saved, 1);
		sys_close((int)saved);
		sys_close(fds[1]);
		if (started) {
			saved = sys_dup(0);
			sys_dup2(fds[0], 0);
			started = job_start(j, rpath, right);
			if (!started) *bad = right[0];
			sys_dup2((int)saved, 0);
			sys_close((int)saved);
		}
		sys_close(fds[0]);
	}
	(void)sys_setpgid(0, me()->jobs->group);
	const int ctrl_c = me()->starting == CTRL_C;
	me()->starting = 0;
	if (!started) {
		(void)sys_kill(-j->pgrp, SIGTERM);
		(void)sys_kill(-j->pgrp, SIGCONT);	/* it may have been stopped */
		while (j->tid[0]) (void)job_ask(j, 0, 0);
		j->pgrp = 0;
		if (!background) {
			(void)sys_tcsetpgrp(fd_console, me()->jobs->group);
			tty_set(me()->jobs->mine);
		}
		return -1;
	}
	if (background) {
		j->turn = ++me()->jobs->turns;
		cputc('['); cprint_long(j - me()->jobs->job + 1); cwrite("] ");
		cprint_long(j->tid[0]);
		if (j->tid[1]) { cputc(' '); cprint_long(j->tid[1]); }
		cwrite("\r\n");
		return STOPPED;
	}
	/* These may have come before the programs were there. */
	if (ctrl_c)  (void)sys_kill(-j->pgrp, SIGINT);
	if (hung_up) (void)sys_kill(-j->pgrp, SIGHUP);
	job_front(j);
	if (j->pgrp) return STOPPED;
	return j->status & 0x7f ? 255 : j->status >> 8 & 0xff;
}

/* One program, in front. */
static int run_program(const char *path, char *const *argv)
{
	const char *bad;
	return job_run(path, argv, 0, 0, 0, &bad);
}

/* Which job a command means: "%2" or "2", and without a number the one that was stopped last,
 * or, if `any`, the one that was started last in the background. */
static struct job *job_named(const char *command, const char *name, int any)
{
	struct job *const jobs = me()->jobs->job, *best = 0;
	jobs_look();
	if (name) {
		long n = uparse_long(name + (*name == '%'));
		if (n > 0 && n <= JOBS_MAX && jobs[n - 1].pgrp && !job_ended(&jobs[n - 1]))
			return &jobs[n - 1];
	} else for (struct job *j = jobs; j < jobs + JOBS_MAX; j++) {
		if (!j->pgrp || job_ended(j) || (!any && !job_stopped(j))) continue;
		if (!best || job_stopped(j) > job_stopped(best)
		    || (job_stopped(j) == job_stopped(best) && j->turn > best->turn)) best = j;
	}
	if (!best) { cwrite(command); cwrite(": there is no such job\r\n"); }
	return best;
}

/* jobs -- what runs in the background, and what is stopped. */
static void cmd_jobs(int argc, char *argv[])
{
	(void)argc; (void)argv;
	jobs_look();
	for (struct job *j = me()->jobs->job; j < me()->jobs->job + JOBS_MAX; j++)
		if (j->pgrp) job_show(j);
}

/* fg [%n] -- go on with a job in front. */
static void cmd_fg(int argc, char *argv[])
{
	struct job *j = job_named(argv[0], argc > 1 ? argv[1] : 0, 1);
	if (!j) return;
	cwrite(j->line); cwrite("\r\n");
	j->news = 0;
	tty_set(j->has_keys ? j->keys : tty_line());
	(void)sys_tcsetpgrp(fd_console, j->pgrp);
	(void)sys_kill(-j->pgrp, SIGCONT);
	job_front(j);
}

/* bg [%n] -- go on with a stopped job, in the background. */
static void cmd_bg(int argc, char *argv[])
{
	struct job *j = job_named(argv[0], argc > 1 ? argv[1] : 0, 0);
	if (!j) return;
	j->turn = ++me()->jobs->turns;
	(void)sys_kill(-j->pgrp, SIGCONT);
	jobs_look();
	job_show(j);
}

/* exec <path> [args] -- load and run an ELF from /bin (or any path). */
static void exec_path(char *argv[], int background)
{
	if (!argv[1]) { cwrite("usage: exec <path> [args...]\r\n"); return; }
	char path[128];
	const char *bad;
	resolve_path(argv[1], path, sizeof(path));
	if (job_run(path, argv + 1, 0, 0, background, &bad) < 0) {
		cwrite("exec: failed to load '"); cwrite(path); cwrite("'\r\n");
	}
}

static void cmd_exec(int argc, char *argv[])
{
	(void)argc;
	exec_path(argv, 0);
}

/* ftrace, ftrace dump: what it has written down.  Every other word goes into /proc/ftrace as it is
 * (man ftrace), and when it was wrong, the first line of that file says so. */
static void cmd_ftrace(int argc, char *argv[])
{
	static const char file[] = "/proc/ftrace", no[] = "# ftrace: ";
	char buf[128];
	size_t n = 0;

	if (argc < 2 || !ustrcmp(argv[1], "dump")) {
		char *catargv[2] = { "cat", "/proc/ftrace" };
		cmd_cat(2, catargv);
		return;
	}
	for (int i = 1; i < argc; i++) {
		for (const char *s = argv[i]; *s && n + 1 < sizeof buf; s++) buf[n++] = *s;
		if (n + 1 < sizeof buf) buf[n++] = ' ';
	}
	long fd = sys_open(file, 0);
	if (fd < 0) { cwrite("ftrace: cannot open /proc/ftrace\r\n"); return; }
	sys_write((int)fd, buf, n);
	sys_close((int)fd);

	fd = sys_open(file, 0);
	long got = fd < 0 ? 0 : sys_read((int)fd, buf, sizeof buf);
	if (fd >= 0) sys_close((int)fd);
	for (long i = 0; i < got && buf[i] != '\n'; i++) {
		if (i < (long)sizeof no - 1 && buf[i] != no[i]) return;
		if (i >= 2) cputc(buf[i]);
	}
	cwrite("\r\n");
}

/* exit -- end the telnet connection of this terminal.  The shell stays, for the next caller.
 * It hangs up as 4BSD does it with a modem (TIOCCDTR).  A terminal of the screen has no line. */
static void cmd_exit(int argc, char *argv[])
{
	(void)argc; (void)argv;
	if (jobs_stopped() && !me()->leaving) {		/* as csh and ksh do */
		cwrite("There are stopped jobs.  They end with the next exit.\r\n");
		me()->leaving = 1;
	} else if (sys_ioctl(fd_console, TIOCCDTR, 0) < 0) {
		cwrite("exit ends a telnet connection, and this terminal has none.\r\n"
		       "halt switches kappara off.\r\n");
	} else {
		while (!hung_up) sys_yield();		/* SIGHUP comes at the end of it */
	}
}

/* kill <tid> [sig]  -- POSIX numbering; default is SIGTERM (15).
 * kill %<job> [sig] -- all programs of a job. */
static void cmd_kill(int argc, char *argv[])
{
	const int is_job = argc > 1 && argv[1][0] == '%';
	int tid = argc > 1 ? (int)uparse_long(argv[1] + is_job) : 0;
	int sig = (argc > 2) ? (int)uparse_long(argv[2]) : SIGTERM;
	/* A negative number would be a whole group for the kernel. */
	if (tid <= 0) { cwrite("usage: kill <tid> [sig], kill %<job> [sig]\r\n"); return; }
	if (is_job) {
		struct job *j = job_named(argv[0], argv[1], 1);
		if (!j) return;
		if (sys_kill(-j->pgrp, sig) < 0) { cwrite("kill: failed\r\n"); return; }
		/* A stopped program ends only when it goes on. */
		if (sig != SIGSTOP && sig != SIGTSTP && sig != SIGTTIN && sig != SIGTTOU)
			(void)sys_kill(-j->pgrp, SIGCONT);
	} else if (sys_kill(tid, sig) < 0) {
		cwrite("kill: failed\r\n");
		return;
	}
	cwrite("kill: sig "); cprint_long(sig);
	cwrite(is_job ? " -> job " : " -> tid "); cprint_long(tid); cwrite("\r\n");
}

/* -------- kc: Norton-Commander-style two-panel file manager --------
 *
 * Textual include keeps kc.c isolated as its own file while sharing
 * cwd / cwrite / cputc / vt_move / path_canon / resolve_path / udec
 * / ustrlen with the shell.  Defining kc_main here as a function (not
 * a separate exec) means the shell can call it without our nascent
 * spawn-and-wait model getting involved.
 */
#include "kc.c"

/* -------- dispatch -------- */

/* Is `name` in /bin?  Reads the listing rather than trying to open the
 * file, because the kernel logs every failed open. */
static int in_bin(const char *name)
{
	char list[256];
	long n = sys_ls("/bin", list, sizeof(list) - 1);
	if (n <= 0) return 0;
	list[n] = '\0';
	for (const char *p = list; *p; ) {
		const char *a = p, *b = name;
		while (*b && *a == *b) { a++; b++; }
		if (!*b && (*a == '\n' || *a == '\r' || *a == '\0')) return 1;
		while (*p && *p != '\n') p++;
		if (*p) p++;
	}
	return 0;
}

/* Build "/usr/bin/<name>" (or the verbatim path if `name` is
 * absolute) into `out`; "/bin/<name>" if that exists.  Shared between the default-dispatch
 * path and the pipeline executor. */
static void resolve_cmd_path(const char *name, char *out, size_t cap)
{
	size_t i = 0;
	if (name[0] == '/') {
		while (*name && i + 1 < cap) out[i++] = *name++;
	} else {
		const char *prefix = "/usr/bin/";
		while (prefix[i] && i + 1 < cap) { out[i] = prefix[i]; i++; }
		const char *n = name;
		while (*n && i + 1 < cap) out[i++] = *n++;
		out[i] = '\0';
		/* "/usr/bin/x" + 4 is "/bin/x". */
		if (in_bin(name))
			for (i = 0; out[i + 4]; i++) out[i] = out[i + 4];
	}
	out[i] = '\0';
}

/* What the shell does itself.  The basic file operators (ls, ll, cat, cp, mv, rm) live in
 * /usr/bin as standalone ELFs now.  Kept here are things that change the shell's own state (cd,
 * pwd, open/close/read/write around $fd, push/pop, vc, jobs) -- those can't usefully be separate
 * processes -- and kc.  They cannot run in the background, and not in a pipe. */
static const struct command {
	const char *name;
	void (*run)(int argc, char *argv[]);
} commands[] = {
	{ "help",   cmd_help },   { "pid",    cmd_pid },    { "vc",     cmd_vc },
	{ "pwd",    cmd_pwd },    { "cd",     cmd_cd },     { "open",   cmd_open },
	{ "close",  cmd_close },  { "read",   cmd_read },   { "write",  cmd_write },
	{ "push",   cmd_push },   { "pop",    cmd_pop },    { "echo",   cmd_echo },
	{ "kc",     cmd_kc },     { "touch",  cmd_touch },  { "mkdir",  cmd_mkdir },
	{ "rmdir",  cmd_rmdir },  { "append", cmd_append }, { "spawn",  cmd_spawn },
	{ "kill",   cmd_kill },   { "exec",   cmd_exec },   { "stty",   cmd_stty },
	{ "halt",   cmd_halt },   { "ftrace", cmd_ftrace }, { "jobs",   cmd_jobs },
	{ "fg",     cmd_fg },     { "bg",     cmd_bg },     { "exit",   cmd_exit },
};

static const struct command *command_named(const char *name)
{
	for (size_t i = 0; i < sizeof(commands) / sizeof(*commands); i++)
		if (!ustrcmp(name, commands[i].name)) return &commands[i];
	return 0;
}

static void dispatch(char *line)
{
	/* +1 so we always have room for a NULL sentinel even when the
	 * caller filled TOK_MAX slots; sys_execve walks until NULL. */
	char *argv[TOK_MAX + 1];
	int argc = tokenize(line, argv, TOK_MAX);

	/* An & at the end of the line, with or without a space before it. */
	int background = 0;
	if (argc > 0) {
		char *last = argv[argc - 1];
		size_t n = ustrlen(last);
		if (last[n - 1] == '&') {
			background = 1;
			last[n - 1] = '\0';
			if (n == 1) argc--;
		}
	}
	argv[argc] = 0;
	if (argc == 0) return;
	if (ustrcmp(argv[0], "exit")) me()->leaving = 0;

	/* Pipe detection: scan for a "|" token.  Single pipe only --
	 * splits argv into left ([0..pipe)) and right ((pipe..argc)). */
	char **right = 0;
	for (int i = 1; i < argc - 1 && !right; i++)
		if (argv[i][0] == '|' && argv[i][1] == '\0') {
			argv[i] = 0;	/* terminate left stage's argv */
			right = &argv[i + 1];
		}

	const struct command *c = right ? 0 : command_named(argv[0]);
	if (c && background && c->run == cmd_exec) {
		exec_path(argv, 1);
	} else if (c && background) {
		cwrite(argv[0]);
		cwrite(": part of the shell, not a program.\r\n"
		       "It cannot run in the background.\r\n");
	} else if (c) {
		c->run(argc, argv);
	} else {
		/* Absolute path -> use as-is; bare name -> prepend
		 * `/usr/bin/`: see resolve_cmd_path above. */
		char lpath[128], rpath[128];
		const char *bad;
		resolve_cmd_path(argv[0], lpath, sizeof(lpath));
		if (right) resolve_cmd_path(right[0], rpath, sizeof(rpath));
		if (job_run(lpath, argv, rpath, right, background, &bad) < 0) {
			cwrite(bad); cwrite(": command not found\r\n");
		}
	}
}

/* -------- the first start -------- */

/* The time zone of all programs, in the file of System V.  The C library reads it (ADR-0041).  The
 * file is whole before it gets its name. */
static void make_timezone(void)
{
	static const char path[] = "/etc/TIMEZONE", part[] = "/etc/TIMEZONE.new";
	static const char text[] =
		"# The time zone of all programs.  Examples:\n"
		"#  TZ=EST5EDT                     New York\n"
		"#  TZ=GMT0                        UTC\n"
		"#  TZ=PST8PDT                     Los Angeles\n"
		"#  TZ=GMT0BST,M3.5.0/1,M10.5.0    London\n"
		"#  TZ=CET-1CEST,M3.5.0,M10.5.0/3  Berlin\n"
		"#  TZ=JST-9                       Tokyo\n"
		"TZ=EST5EDT\n";
	const long n = sizeof(text) - 1;
	long fd = sys_open(path, 0);
	if (fd >= 0) {
		sys_close((int)fd);
		return;
	}
	(void)sys_unlink(part);
	fd = sys_creat(part) < 0 ? -1 : sys_open(part, 0);
	const int ok = fd >= 0 && sys_write((int)fd, text, (size_t)n) == n;
	if (fd >= 0) sys_close((int)fd);
	if (!ok || sys_rename(part, path) < 0) (void)sys_unlink(part);
}

/* -------- entry -------- */

__attribute__((noreturn, section(".text._start")))
void _start(long my_tty)
{
	cwd[0]  = '/';
	fd_user = -1;

	/* my_tty came from the kernel via aarch64_enter_userspace's
	 * 3rd arg (lands in user x0).  Each shell binds to its own
	 * /dev/tty<my_tty>; only the active tty's bytes are routed by
	 * uart_rx_main, so the other shells sit blocked in read_line
	 * until Ctrl-X switches the active minor. */
	{
		char buf[80];
		const char *p = "init: pid=";
		char *q = buf;
		while (*p) *q++ = *p++;
		q = udec(q, sys_getpid());
		*q++ = ' '; *q++ = 't'; *q++ = 't'; *q++ = 'y'; *q++ = '=';
		udec(q, (unsigned)my_tty);
		sys_log(buf);
	}

	/*
	 * Probe the user-pointer validation.  sys_log on a kernel
	 * address used to leak kernel memory; now it returns -1 and
	 * kprintfs a rejection.
	 */
	{
		long good = sys_log("init: uaccess probe (good user pointer)");
		long bad  = sys_log((const char *)0x80000); /* kernel text */
		char buf[80];
		const char *p = "init: uaccess probe good=";
		char *q = buf;
		while (*p) *q++ = *p++;
		q = udec(q, good);
		const char *p2 = " bad=";
		while (*p2) *q++ = *p2++;
		udec(q, bad);
		sys_log(buf);
	}

	/* Phase 6: each shell binds to its own /dev/tty<my_tty>.
	 * uart_rx_main routes UART bytes to whichever /dev/tty<N> is
	 * currently active (Ctrl-X N switches), so each shell reads
	 * only when it's the active console.  ldterm above the tty
	 * driver carries termios (raw + ISIG by default). */
	char tty_path[12] = "/dev/tty?";
	tty_path[8] = (char)('0' + (my_tty & 0xf));
	tty_path[9] = '\0';
	fd_console = (int)sys_open(tty_path, 0);	/* fd 0 = stdin  */
	if (fd_console < 0) {
		/* Fall back to /dev/console if the requested tty isn't
		 * built (e.g. pre-phase-3 kernel image).  Keeps the shell
		 * bootable across kernel/userspace version mismatches. */
		fd_console = (int)sys_open("/dev/console", 0);
	}
	if (fd_console < 0) {
		sys_log("init: open tty + console failed");
		for (;;) sys_yield();
	}
	sys_open(tty_path, 0);		/* fd 1 = stdout */
	sys_open(tty_path, 0);		/* fd 2 = stderr */

	/*
	 * Catch Ctrl-C.  ldterm makes a SIGINT of it, for the process
	 * group in front (that's us at the prompt).  Without a
	 * handler installed here, SIGINT's default action is to
	 * terminate -- which would kill the shell on the first ^C.
	 *
	 * The shell itself never stops, and it takes the terminal back
	 * from a job while it is not in front, so it ignores what would
	 * stop it.  Ctrl-\ is for programs too.
	 */
	{
		struct sigaction sa;
		sa.sa_mask    = 0;
		sa.sa_flags   = 0;
		sa.sa_handler = sigint_handler;
		sys_sigaction(SIGINT, &sa, 0);
		sa.sa_handler = sighup_handler;
		sys_sigaction(SIGHUP, &sa, 0);
		sa.sa_handler = SIG_IGN_PTR;
		sys_sigaction(SIGQUIT, &sa, 0);
		sys_sigaction(SIGTSTP, &sa, 0);
		sys_sigaction(SIGTTIN, &sa, 0);
		sys_sigaction(SIGTTOU, &sa, 0);
	}

	/* A session of its own, with this terminal. */
	struct jobs jobs;
	for (int i = 0; i < JOBS_MAX; i++) jobs.job[i].pgrp = 0;
	jobs.turns = 0;
	jobs.started = 0;
	jobs.group = (int)sys_setsid();
	(void)sys_ioctl(fd_console, TCGETA, (long)(unsigned long)&jobs.mine);
	me()->jobs = &jobs;
	(void)sys_tcsetpgrp(fd_console, jobs.group);

	{
		char banner[80];
		const char *p = "\r\nkappara " KAPPARA_VERSION " shell on tty";
		char *q = banner;
		while (*p) *q++ = *p++;
		*q++ = (char)('0' + (my_tty & 0xf));
		p = " -- type 'help' for commands\r\n";
		while (*p) *q++ = *p++;
		*q = '\0';
		cwrite(banner);
	}

	/* Launch the boot daemons as sibling processes once -- only from
	 * tty0 so we get exactly one of each regardless of how many
	 * user-init threads are spawned.  kappara's sys_execve creates a
	 * fresh process from the ELF and returns; we keep running the
	 * shell here.  Fire-and-forget: a stripped image missing either
	 * binary still boots to a shell.
	 *
	 * dhcpagent first: it owns bringing eth0 up (raw datalink lease
	 * exchange + SIOCSIF* plumb -- see docs/DLPI.md), and then starts
	 * ntpd.  ftpd/telnetd
	 * bind 0.0.0.0 and start answering once the address is plumbed,
	 * so strict ordering isn't required, just polite.
	 *
	 * Each in a group of its own: the shell's gets the Ctrl-C that is
	 * typed at its prompt. */
	if (my_tty == 0) {
		/* First the settings in /etc, and they are waited for: what System V's init does with
		 * its lines of the kind sysinit. */
		const char *sched[] = { "/bin/dispadmin", "-u", 0 };
		(void)sys_waitpid((int)sys_execve(sched[0], sched), 0, 0);
		make_timezone();
		static const char *const daemons[] = { "/usr/bin/dhcpagent", "/usr/bin/ftpd" };
		for (int i = 0; i < 2; i++) {
			const char *argv[] = { daemons[i], 0 };
			long tid = sys_execve(argv[0], argv);
			if (tid > 0) (void)sys_setpgid((int)tid, (int)tid);
		}
	}

	char line[LINE_MAX];
	for (;;) {
		jobs_tell();
		if (me()->arrows == 1) { whole_lines(); me()->arrows = 2; }
		prompt();
		read_line(line);
		dispatch(line);
	}
}
