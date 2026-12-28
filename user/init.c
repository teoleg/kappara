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
 *   dispatch() at the end of this file has the list.  Any other name
 *   is a program in /usr/bin or /bin.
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
	volatile long sigint_child_tid;	/* see sigint_handler */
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
#define sigint_child_tid	(me()->sigint_child_tid)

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

/* A line that is wider than the window goes on in the next row.  `at` is how many letters stand
 * before this one, `cols` how many fit into a row, or 0 if that is not known.
 *
 * After a letter in the last column the cursor would stay there until the next one comes.  It is
 * sent on at once, so that its place is always known. */
static void echo_letter(char c, size_t at, size_t cols)
{
	cputc(c);
	if (cols && (at + 1) % cols == 0) cwrite(" \r");
}

static void echo_backspace(size_t at, size_t cols)
{
	if (!cols || (at + 1) % cols) {
		cwrite("\b \b");
		return;
	}
	cwrite("\033[A");		/* the letter is the last one of the row above */
	for (int i = 0; i < 2; i++) {
		cwrite("\033["); cprint_long((long)cols); cputc('G');
		if (i == 0) cputc(' ');
	}
}

static size_t prompt_letters(void)
{
	return ustrlen("kappara:# ") + ustrlen(cwd);
}

static void prompt(void)
{
	cwrite("kappara:"); cwrite(cwd); cwrite("#");
	echo_letter(' ', prompt_letters() - 1, window().ws_col);
}

static int read_one(void)
{
	char c;
	long n = sys_read(fd_console, &c, 1);
	if (n != 1)
		return -1;
	return (unsigned char)c;
}

/* Whether what is typed has to be shown here.  Not with nc on another computer:
 * its terminal has shown the line already, and telnetd sets EXTPROC. */
static int must_echo(void)
{
	struct termios t;
	return sys_ioctl(fd_console, TCGETA, (long)(unsigned long)&t) < 0
	       || !(t.c_lflag & EXTPROC);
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

/* Replace the displayed line, which may have several rows, with
 * `new_line` -- clear it, redraw the prompt, then write the new bytes.
 * Updates *i_inout to reflect the new content length. */
static void replace_line(char *buf, size_t *i_inout, const char *new_line, size_t cols)
{
	size_t before = prompt_letters();
	for (size_t up = cols ? (before + *i_inout) / cols : 0; up; up--) cwrite("\033[A");
	cwrite("\r\033[J");
	prompt();
	size_t j = 0;
	while (new_line[j] && j < LINE_MAX - 1) {
		buf[j] = new_line[j];
		echo_letter(new_line[j], before + j, cols);
		j++;
	}
	buf[j] = '\0';
	*i_inout = j;
}

/*
 * Line input with VT100 cursor-key support.  After reading a byte
 * we feed it through a tiny state machine:
 *   ESC               -> set in_esc
 *   in_esc and '['    -> set in_csi (CSI = Control Sequence Introducer)
 *   in_csi and 'A'    -> up arrow  -> previous history entry
 *   in_csi and 'B'    -> down arrow -> next entry / blank
 * All other bytes go through the normal echo+buffer path.
 */
/*
 * Set by the SIGINT handler (installed in _start) when the user hits
 * Ctrl-C.  read_line checks it on every loop iteration, clears the
 * partial input, and re-prompts -- so the shell feels like bash:
 * type "ec" Ctrl-C, line gone, fresh prompt.
 */
/* tid of the child currently sitting in sys_wait below us; 0 when
 * the shell is just at its prompt.  Tracked so the SIGINT handler
 * can forward the interrupt -- ldterm signals the foreground tty
 * reader (the shell), but our running command (e.g. a hung `host`
 * waiting on a UDP reply) needs to die too. */

__attribute__((used))
static void sigint_handler(int sig)
{
	(void)sig;
	cwrite("^C\r\n");
	sigint_pending = 1;
	long t = sigint_child_tid;
	if (t > 0)
		(void)sys_kill((int)t, SIGINT);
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

static void read_line(char *buf, size_t cap)
{
	size_t i = 0;
	int hist_pos = -1;	/* -1 = currently editing a fresh line */
	int in_esc = 0;
	int in_csi = 0;
	int echo = 1;

	for (;;) {
		if (sigint_pending) {
			sigint_pending = 0;
			i = 0;
			hist_pos = -1;
			prompt();
		}
		int c = read_one();
		if (c < 0) { sys_yield(); continue; }
		if (i == 0) echo = must_echo();
		size_t cols = window().ws_col;	/* a phone may have been turned */

		if (in_csi) {
			in_csi = 0;
			if (c == 'A') {		/* up */
				if (hist_pos + 1 < hist_count) {
					hist_pos++;
					replace_line(buf, &i, hist[hist_pos], cols);
				}
			} else if (c == 'B') {	/* down */
				if (hist_pos > 0) {
					hist_pos--;
					replace_line(buf, &i, hist[hist_pos], cols);
				} else if (hist_pos == 0) {
					hist_pos = -1;
					replace_line(buf, &i, "", cols);
				}
			}
			continue;
		}
		if (in_esc) {
			in_esc = 0;
			if (c == '[') { in_csi = 1; continue; }
			continue;
		}
		if (c == 0x1B) { in_esc = 1; continue; }

		if (c == '\r' || c == '\n') {
			if (echo) cwrite("\r\n");
			break;
		}
		if (c == 0x08 || c == 0x7F) {
			if (i > 0) { i--; if (echo) echo_backspace(prompt_letters() + i, cols); }
			continue;
		}
		if (i + 1 < cap) {
			if (echo) echo_letter((char)c, prompt_letters() + i, cols);
			buf[i++] = (char)c;
		}
	}
	buf[i] = '\0';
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
static void cmd_help(void)
{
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
	"  kill         stop one, by its number\r\n"
	"  exec, spawn  run a file, start a thread\r\n"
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
	"  modeld       offer the model over HTTP\r\n"
	"  telnet and FTP into kappara always work\r\n"
	"\r\n"
	"the rest\r\n"
	"  teach        teach tellme something new\r\n"
	"  stty         how big is this window\r\n"
	"  vc           go to another terminal\r\n"
	"  mknod        make a device file\r\n"
	"  strsetup -c  show the STREAMS drivers\r\n"
	"  open, read, write, close, push, pop\r\n"
	"               try a device by hand\r\n"
	"  halt         switch the machine off\r\n"
	"\r\n"
	"The system shows itself in /proc, its\r\n"
	"devices are in /dev. Files you want to keep\r\n"
	"belong in /home.\r\n");
}

static void cmd_pid(void)
{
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

static void cmd_pwd(void)
{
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

static void cmd_close(void)
{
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

static void cmd_pop(void)
{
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

/* The shell edits its line itself, so its terminal passes on each key and shows
 * nothing.  A program expects what Unix gives it: the terminal shows what is
 * typed, Backspace works, and read() returns a line. */
static void tty_for_program(int on)
{
	const unsigned line = ICANON | ECHO | ECHOE | ECHOK;
	struct termios t;
	if (sys_ioctl(fd_console, TCGETA, (long)(unsigned long)&t) < 0) return;
	t.c_lflag = on ? t.c_lflag | line : t.c_lflag & ~line;
	(void)sys_ioctl(fd_console, TCSETA, (long)(unsigned long)&t);
}

/* Run a program, which inherits the fds, and wait for its end.  Like a
 * real shell's fork+exec+wait but without the fork: sys_execve makes a
 * new process here.  argv ends with a NULL, and argv[0] is the name.
 * What it ends with, from 0 to 255, or -1 if it cannot be loaded. */
static int run_program(const char *path, char *const *argv)
{
	int status = -1;
	tty_for_program(1);
	long tid = sys_execve(path, (const char *const *)argv);
	if (tid >= 0) {
		sigint_child_tid = tid;
		status = (int)sys_wait((int)tid) & 0xff;
		sigint_child_tid = 0;
	}
	tty_for_program(0);
	return status;
}

/* exec <path> [args] -- load and run an ELF from /bin (or any path). */
static void cmd_exec(int argc, char *argv[])
{
	if (argc < 2) { cwrite("usage: exec <path> [args...]\r\n"); return; }
	char path[128];
	resolve_path(argv[1], path, sizeof(path));
	if (run_program(path, argv + 1) < 0) {
		cwrite("exec: failed to load '"); cwrite(path); cwrite("'\r\n");
	}
}

/* ftrace <on|off|reset|dump>  -- control the per-CPU function tracer.
 *
 *   on / off   flip the global recording switch
 *   reset      drop all events
 *   dump       cat /proc/ftrace (default if no arg)
 *
 * Writes the verb to /proc/ftrace; the kernel side parses it.  When
 * the kernel was built without TRACE=1 the ring is permanently empty
 * but the verbs still work (they just flip a no-op flag).
 */
static void cmd_ftrace(int argc, char *argv[])
{
	const char *verb = (argc >= 2) ? argv[1] : "dump";
	if (!ustrcmp(verb, "dump")) {
		char *catargv[2] = { "cat", "/proc/ftrace" };
		cmd_cat(2, catargv);
		return;
	}
	long fd = sys_open("/proc/ftrace", 0);
	if (fd < 0) { cwrite("ftrace: cannot open /proc/ftrace\r\n"); return; }
	long w = sys_write((int)fd, verb, ustrlen(verb));
	sys_close((int)fd);
	cwrite("ftrace: "); cwrite(verb); cwrite(" -> ");
	cprint_long(w); cwrite("\r\n");
}

/* kill <tid> [sig]  -- POSIX numbering; default is SIGTERM (15). */
static void cmd_kill(int argc, char *argv[])
{
	if (argc < 2) { cwrite("usage: kill <tid> [sig]\r\n"); return; }
	int tid = (int)uparse_long(argv[1]);
	int sig = (argc > 2) ? (int)uparse_long(argv[2]) : SIGTERM;
	long r  = sys_kill(tid, sig);
	if (r < 0) { cwrite("kill: failed\r\n"); return; }
	cwrite("kill: sig "); cprint_long(sig);
	cwrite(" -> tid "); cprint_long(tid); cwrite("\r\n");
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

/* Two-stage pipeline:  <argv_l ...> | <argv_r ...>
 *
 * SVR4 pipe(2) + dup2(2) dance.  Shell mutates its OWN fd table
 * around each sys_execve so the child inherits the right view:
 *   - left  child: fd 1 (stdout) -> pipe write end
 *   - right child: fd 0 (stdin)  -> pipe read end
 * Both children run in parallel.  Shell holds the original
 * stdin/stdout in saved fds and restores them between the two
 * execves.  The shell closes the write end before it starts the right
 * child: a child gets a copy of every fd, and with a write end of its
 * own the right one would wait for itself and never see EOF.
 *
 * Single pipe only -- `a | b | c` is a future extension; the
 * iterative version of this same dance generalises trivially.
 */
static void run_pipeline(int argc_l, char **argv_l,
			 int argc_r, char **argv_r)
{
	(void)argc_l; (void)argc_r;	/* argv is NULL-terminated for execve */

	char lpath[128], rpath[128];
	resolve_cmd_path(argv_l[0], lpath, sizeof(lpath));
	resolve_cmd_path(argv_r[0], rpath, sizeof(rpath));

	int fds[2];
	if (sys_pipe(fds) < 0) {
		cwrite("pipe: failed\r\n");
		return;
	}

	/* Stage left: stdout -> pipe write end (fds[1]). */
	long saved_out = sys_dup(1);
	sys_dup2(fds[1], 1);
	long tid_l = sys_execve(lpath, (const char *const *)argv_l);
	sys_dup2((int)saved_out, 1);
	sys_close((int)saved_out);
	if (tid_l < 0) {
		cwrite(argv_l[0]); cwrite(": command not found\r\n");
		sys_close(fds[0]); sys_close(fds[1]);
		return;
	}

	sys_close(fds[1]);

	/* Stage right: stdin -> pipe read end (fds[0]). */
	long saved_in = sys_dup(0);
	sys_dup2(fds[0], 0);
	long tid_r = sys_execve(rpath, (const char *const *)argv_r);
	sys_dup2((int)saved_in, 0);
	sys_close((int)saved_in);
	if (tid_r < 0) {
		cwrite(argv_r[0]); cwrite(": command not found\r\n");
		sys_close(fds[0]);
		sys_kill((int)tid_l, SIGTERM);
		sys_wait((int)tid_l);
		return;
	}

	sys_close(fds[0]);

	/* Wait for both.  Ctrl-C still forwards to whichever the
	 * sigint handler last latched (left); right will die when
	 * left's EOF reaches it.  Good enough. */
	sigint_child_tid = tid_l;
	sys_wait((int)tid_l);
	sigint_child_tid = tid_r;
	sys_wait((int)tid_r);
	sigint_child_tid = 0;
}

static void dispatch(char *line)
{
	/* +1 so we always have room for a NULL sentinel even when the
	 * caller filled TOK_MAX slots; sys_execve walks until NULL. */
	char *argv[TOK_MAX + 1];
	int argc = tokenize(line, argv, TOK_MAX);
	argv[argc] = 0;
	if (argc == 0) return;

	/* Pipe detection: scan for a "|" token.  Single pipe only --
	 * splits argv into left ([0..pipe)) and right ((pipe..argc)).
	 * Hands off to run_pipeline; never touches the builtin
	 * dispatch below (builtins in pipes wouldn't compose with the
	 * fd-redirection dance anyway). */
	for (int i = 1; i < argc - 1; i++) {
		if (argv[i][0] == '|' && argv[i][1] == '\0') {
			argv[i] = 0;	/* terminate left stage's argv */
			tty_for_program(1);
			run_pipeline(i, argv,
				     argc - i - 1, &argv[i + 1]);
			tty_for_program(0);
			return;
		}
	}

	/* The basic file operators (ls, ll, cat, cp, mv, rm) live in
	 * /usr/bin as standalone ELFs now; the dispatcher's default
	 * branch executes them via execve.  Builtins kept for things
	 * that mutate shell state (cd, pwd, open/close/read/write
	 * around $fd, push/pop, vc) -- those can't usefully be
	 * separate processes -- and for kc. */
	if      (!ustrcmp(argv[0], "help"))   cmd_help();
	else if (!ustrcmp(argv[0], "pid"))    cmd_pid();
	else if (!ustrcmp(argv[0], "vc"))     cmd_vc(argc, argv);
	else if (!ustrcmp(argv[0], "pwd"))    cmd_pwd();
	else if (!ustrcmp(argv[0], "cd"))     cmd_cd(argc, argv);
	else if (!ustrcmp(argv[0], "open"))   cmd_open(argc, argv);
	else if (!ustrcmp(argv[0], "close"))  cmd_close();
	else if (!ustrcmp(argv[0], "read"))   cmd_read(argc, argv);
	else if (!ustrcmp(argv[0], "write"))  cmd_write(argc, argv);
	else if (!ustrcmp(argv[0], "push"))   cmd_push(argc, argv);
	else if (!ustrcmp(argv[0], "pop"))    cmd_pop();
	else if (!ustrcmp(argv[0], "echo"))   cmd_echo(argc, argv);
	else if (!ustrcmp(argv[0], "kc"))     cmd_kc(argc, argv);
	else if (!ustrcmp(argv[0], "touch"))  cmd_touch(argc, argv);
	else if (!ustrcmp(argv[0], "mkdir"))  cmd_mkdir(argc, argv);
	else if (!ustrcmp(argv[0], "rmdir"))  cmd_rmdir(argc, argv);
	else if (!ustrcmp(argv[0], "append")) cmd_append(argc, argv);
	else if (!ustrcmp(argv[0], "spawn"))  cmd_spawn(argc, argv);
	else if (!ustrcmp(argv[0], "kill"))   cmd_kill(argc, argv);
	else if (!ustrcmp(argv[0], "exec"))   cmd_exec(argc, argv);
	else if (!ustrcmp(argv[0], "stty"))   cmd_stty(argc, argv);
	else if (!ustrcmp(argv[0], "halt"))   cmd_halt(argc, argv);
	else if (!ustrcmp(argv[0], "ftrace")) cmd_ftrace(argc, argv);
	else {
		/* Absolute path -> use as-is; bare name -> prepend
		 * `/usr/bin/`.  Shared with the pipeline executor;
		 * see resolve_cmd_path above. */
		char path[128];
		resolve_cmd_path(argv[0], path, sizeof(path));
		if (run_program(path, argv) < 0) {
			cwrite(argv[0]); cwrite(": command not found\r\n");
		}
	}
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
	 * Catch Ctrl-C.  The kernel thread uart_rx intercepts byte
	 * 0x03 and SIGINTs the foreground process group of the terminal
	 * (that's us at the prompt).  Without a
	 * handler installed here, SIGINT's default action is to
	 * terminate -- which would kill the shell on the first ^C.
	 */
	{
		struct sigaction sa;
		sa.sa_handler = sigint_handler;
		sa.sa_mask    = 0;
		sa.sa_flags   = 0;
		sys_sigaction(SIGINT, &sa, 0);
	}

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
	 * exchange + SIOCSIF* plumb -- see docs/DLPI.md).  ftpd/telnetd
	 * bind 0.0.0.0 and start answering once the address is plumbed,
	 * so strict ordering isn't required, just polite. */
	if (my_tty == 0) {
		const char *dhcp_argv0 = "/usr/bin/dhcpagent";
		const char *dhcp_argv[] = { dhcp_argv0, 0 };
		(void)sys_execve(dhcp_argv0, dhcp_argv);

		const char *argv0 = "/usr/bin/ftpd";
		const char *argv[] = { argv0, 0 };
		(void)sys_execve(argv0, argv);
	}

	char line[LINE_MAX];
	for (;;) {
		prompt();
		read_line(line, sizeof(line));
		dispatch(line);
	}
}
