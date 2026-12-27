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
 * top of init's memory down (user_spawn in uts/os/user/user.c).  The editors'
 * buffers are not here: vi, ked and kc are for one shell at a time. */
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

/* The window has another size, so vi or kc has to draw again.  They look at this before they
 * wait for a key; while they wait, the signal ends the read(). */
static volatile int window_new;

__attribute__((used))
static void sigwinch_handler(int sig)
{
	(void)sig;
	window_new = 1;
}

/*
 * Editors (ked / vi / kc) share the shell's address space, so the
 * shell's SIGINT handler would draw "^C" over their display if the
 * user hits Ctrl-C mid-edit.  These helpers install SIG_IGN for the
 * duration of an edit and put the original handler back afterwards.
 * sigint_pending is also cleared on enter (in case the shell saw a
 * Ctrl-C that hadn't been observed yet) and on exit (any Ctrl-Cs that
 * landed during the edit are intentionally swallowed -- the editor
 * runs to its own quit command).  save[1] is for SIGWINCH.
 */
static void editor_signals(struct sigaction save[2])
{
	const struct sigaction ign   = { .sa_handler = SIG_IGN_PTR };
	const struct sigaction winch = { .sa_handler = sigwinch_handler };
	sys_sigaction(SIGINT, &ign, &save[0]);
	sys_sigaction(SIGWINCH, &winch, &save[1]);
	sigint_pending = 0;
}

static void editor_signals_back(const struct sigaction save[2])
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

/* -------- ked: a tiny ed-like line editor -------- */

/*
 * ked: tiny line editor in the spirit of Unix ed(1).
 *
 * The buffer is a fixed 2-D char array (no malloc in userland).  Line
 * numbers are 1-based; line 0 means "before the first line" -- used
 * by `0a` to append at the very top.  `$` and `.` are addresses for
 * "last line" and "current line" respectively, the same ed shorthand.
 *
 * Commands (only what's actually useful)
 * --------------------------------------
 *   <addr>            move to addr and print that line
 *   p, <range>p       print line(s); `,p` is `1,$p`
 *   a, <addr>a        append after addr (or current); end with a "." line
 *   i, <addr>i        insert before addr
 *   d, <range>d       delete line(s)
 *   w                 write back to the file
 *   q                 quit (refuses if dirty)
 *   q!                force quit
 *   empty             advance one line and print
 *
 * The split between command-mode read (one line at the ed prompt) and
 * insert-mode read (text lines until ".") both use simple_read_line --
 * no history, no arrow keys -- because that's what ed feels like and
 * we don't want stray VT100 escapes ending up in the file.
 */

#define KED_MAX_LINES	64
#define KED_MAX_LINE	120

static struct {
	char	path[128];	/* as long as cmd_ked and cmd_vi make it */
	char	lines[KED_MAX_LINES][KED_MAX_LINE];
	int	nlines;
	int	cur;	/* 1..nlines; 0 means "no current line" (empty buf) */
	int	dirty;
} ked;

/* Bare-bones line read: backspace works, no history, no escape parsing.
 * Suitable for ed insert mode where stray VT100 sequences would land
 * in the file, and for the ed command line itself.  `before` is how many
 * letters stand in the row already. */
static void simple_read_line(char *buf, size_t cap, size_t before)
{
	size_t i = 0;
	int echo = 1;
	for (;;) {
		int c = read_one();
		if (c < 0) { sys_yield(); continue; }
		if (i == 0) echo = must_echo();
		size_t cols = window().ws_col;
		if (c == '\r' || c == '\n') { if (echo) cwrite("\r\n"); break; }
		if (c == 0x08 || c == 0x7F) {
			if (i > 0) { i--; if (echo) echo_backspace(before + i, cols); }
			continue;
		}
		if (i + 1 < cap) {
			if (echo) echo_letter((char)c, before + i, cols);
			buf[i++] = (char)c;
		}
	}
	buf[i] = '\0';
}

static void ked_copy_str(char *dst, const char *src, size_t cap)
{
	size_t i = 0;
	for (; src[i] && i < cap - 1; i++) dst[i] = src[i];
	dst[i] = '\0';
}

/* For ked and vi: the whole file into `lines`, and the number of them.  A file
 * that is not there has none.  -1 with the reason in *why if it does not fit:
 * saving would then throw away what is missing (ADR-0011). */
static int text_load(const char *path, char (*lines)[KED_MAX_LINE], const char **why)
{
	long fd = sys_open(path, 0);
	if (fd < 0) return 0;
	char buf[256];
	int  li = 0, col = 0;
	long n;
	*why = 0;
	while (!*why && (n = sys_read((int)fd, buf, sizeof(buf))) > 0) {
		for (long i = 0; i < n && !*why; i++) {
			char c = buf[i];
			if (li == KED_MAX_LINES)
				*why = "it has more than 64 lines";
			else if (c == '\0')
				*why = "it is not a text file";
			else if (c == '\n') {
				lines[li++][col] = '\0';
				col = 0;
			} else if (col == KED_MAX_LINE - 1)
				*why = "a line has more than 119 letters";
			else
				lines[li][col++] = c;
		}
	}
	if (!*why && n < 0) *why = "it cannot be read";
	sys_close((int)fd);
	if (*why) return -1;
	/* File without trailing newline -- keep the last partial line. */
	if (col > 0) lines[li++][col] = '\0';
	return li;
}

static void text_refuse(const char *who, const char *path, const char *why)
{
	cwrite(who); cwrite(": cannot edit '"); cwrite(path); cwrite("': ");
	cwrite(why); cwrite(".\r\n");
}

/* The number of bytes written, or -1. */
static long text_save(const char *path, char (*lines)[KED_MAX_LINE], int nlines)
{
	(void)sys_creat(path);		/* fails when it is there */
	long fd = sys_open(path, O_TRUNC);
	if (fd < 0) return -1;
	long total = 0;
	for (int i = 0; i < nlines; i++) {
		char line[KED_MAX_LINE + 1];
		size_t len = ustrlen(lines[i]);
		for (size_t k = 0; k < len; k++) line[k] = lines[i][k];
		line[len++] = '\n';
		if (sys_write((int)fd, line, len) != (long)len) { total = -1; break; }
		total += (long)len;
	}
	sys_close((int)fd);
	return total;
}

static int ked_load(const char *path)
{
	const char *why;
	int n = text_load(path, ked.lines, &why);
	if (n < 0) { text_refuse("ked", path, why); return -1; }
	ked.nlines = ked.cur = n;	/* ed: addr after load = last line */
	ked.dirty  = 0;
	ked_copy_str(ked.path, path, sizeof(ked.path));
	return 0;
}

static int ked_save(void)
{
	long total = text_save(ked.path, ked.lines, ked.nlines);
	if (total < 0) {
		cwrite("ked: NOT saved: '"); cwrite(ked.path);
		cwrite("' cannot be written, or the disk is full\r\n");
		return -1;
	}
	ked.dirty = 0;
	cprint_long(total); cwrite(" bytes\r\n");
	return 0;
}

static void ked_print_range(int from, int to)
{
	if (from < 1) from = 1;
	if (to > ked.nlines) to = ked.nlines;
	for (int i = from; i <= to; i++) {
		cprint_long(i); cwrite(": ");
		cwrite(ked.lines[i - 1]);
		cwrite("\r\n");
	}
	if (to >= from) ked.cur = to;
}

/* Read insert-mode lines until a lone "." and splice them in after
 * the given address (0 = at the very top). */
static void ked_insert_after(int after)
{
	for (;;) {
		char line[KED_MAX_LINE];
		simple_read_line(line, sizeof(line), 0);
		if (line[0] == '.' && line[1] == '\0') break;
		if (ked.nlines >= KED_MAX_LINES) {
			cwrite("ked: buffer full\r\n"); break;
		}
		for (int i = ked.nlines; i > after; i--)
			ked_copy_str(ked.lines[i], ked.lines[i - 1],
				     KED_MAX_LINE);
		ked_copy_str(ked.lines[after], line, KED_MAX_LINE);
		ked.nlines++;
		after++;
		ked.cur   = after;
		ked.dirty = 1;
	}
}

static void ked_delete_line(int n)
{
	if (n < 1 || n > ked.nlines) return;
	for (int i = n - 1; i < ked.nlines - 1; i++)
		ked_copy_str(ked.lines[i], ked.lines[i + 1], KED_MAX_LINE);
	ked.nlines--;
	ked.dirty = 1;
	if (ked.cur > ked.nlines) ked.cur = ked.nlines;
}

/* Parse a single ed address from *p (numeric, '.', '$').  Returns the
 * resolved line number, or -1 if no address was present.  Advances *p
 * past whatever it consumed. */
static int ked_parse_addr(const char **p)
{
	if (**p == '.') { (*p)++; return ked.cur; }
	if (**p == '$') { (*p)++; return ked.nlines; }
	int n = 0, has = 0;
	while (**p >= '0' && **p <= '9') {
		n = n * 10 + (**p - '0');
		(*p)++;
		has = 1;
	}
	return has ? n : -1;
}

/* Returns 1 if the command was `q` or `q!` and we should exit ked. */
static int ked_dispatch(const char *line)
{
	const char *p = line;
	int from = ked_parse_addr(&p);
	int to   = from;
	if (*p == ',') {
		p++;
		int t = ked_parse_addr(&p);
		to   = (t   < 0) ? ked.nlines : t;
		if (from < 0) from = 1;
	}
	char cmd = *p ? *p++ : '\0';
	int force = 0;
	if (*p == '!') { force = 1; p++; }

	if (cmd == '\0') {
		/* Empty input + no address -> advance one line. */
		int n = (from > 0) ? from : ked.cur + 1;
		if (n < 1 || n > ked.nlines) { cwrite("?\r\n"); return 0; }
		ked.cur = n;
		ked_print_range(n, n);
		return 0;
	}

	switch (cmd) {
	case 'p':
		if (from < 0) from = ked.cur;
		if (to   < 0) to   = from;
		if (from < 1 || from > ked.nlines) { cwrite("?\r\n"); break; }
		ked_print_range(from, to);
		break;
	case 'a':
		ked_insert_after(from > 0 ? from : ked.cur);
		break;
	case 'i': {
		int at = (from > 0) ? from : ked.cur;
		if (at > 0) at--;
		ked_insert_after(at);
		break;
	}
	case 'd':
		if (from < 0) from = ked.cur;
		if (to   < 0) to   = from;
		if (from < 1 || from > ked.nlines) { cwrite("?\r\n"); break; }
		for (int i = to; i >= from; i--) ked_delete_line(i);
		break;
	case 'w':
		ked_save();
		break;
	case 'q':
		if (ked.dirty && !force) {
			cwrite("ked: unsaved changes (use q!)\r\n");
			return 0;
		}
		return 1;
	default:
		cwrite("?\r\n");
		break;
	}
	return 0;
}

static void cmd_ked(int argc, char *argv[])
{
	if (argc < 2) { cwrite("usage: ked <path>\r\n"); return; }
	char path[128];
	resolve_path(argv[1], path, sizeof(path));
	if (ked_load(path) < 0) return;
	cwrite("ked: "); cwrite(path); cwrite(" (");
	cprint_long(ked.nlines); cwrite(" lines)\r\n");

	struct sigaction saved[2];
	editor_signals(saved);
	for (;;) {
		cwrite("* ");
		char cmd[80];
		simple_read_line(cmd, sizeof(cmd), 2);
		if (ked_dispatch(cmd)) break;
	}
	editor_signals_back(saved);
}

/* -------- vi: tiny modal editor -------- */

/*
 * vi is a stripped-down modal editor in the spirit of vi(1).  Three
 * modes (NORMAL / INSERT / COMMAND), a fixed line buffer (same shape
 * as ked), a status bar in the last row of the window.
 *
 *   NORMAL  -- hjkl + arrows move; 0/$ jump; gg/G jump file edges;
 *              i/a/I/A open INSERT at various positions; o/O open a
 *              line; x deletes the char under the cursor; dd deletes
 *              the line; : opens COMMAND mode.
 *   INSERT  -- printable chars typed in at the cursor; backspace
 *              eats one; ESC returns to NORMAL.
 *   COMMAND -- after `:`, type `w` to save, `q`/`q!` to quit,
 *              `wq` (or `x`) to save and quit; ESC or Enter on an
 *              empty line cancels.
 *
 * It fills the window, and draws again when that gets another size; 24 rows
 * of 80 letters when nobody knows it.  A line that is too wide goes on in
 * the next row, as in the real vi.
 *
 * No undo, no search, no yank/paste, no movement repeats (3w etc).
 * Plenty of headroom for follow-ups.
 */

#define VI_MAX_LINES	KED_MAX_LINES
#define VI_MAX_LINE	KED_MAX_LINE

enum vi_mode { VI_NORMAL, VI_INSERT, VI_COMMAND };

static struct {
	char	path[128];	/* as long as cmd_ked and cmd_vi make it */
	char	lines[VI_MAX_LINES][VI_MAX_LINE];
	int	nlines;
	int	cy;		/* cursor line, 0-based */
	int	cx;		/* cursor column, 0-based */
	int	top;		/* topmost visible line index */
	int	rows, cols;	/* the window without the status bar */
	int	dirty;
	enum vi_mode mode;
	char	cmdbuf[40];	/* COMMAND-mode line being typed */
	int	cmdlen;
	char	status[80];	/* one-shot status message */
	const char *refused;	/* why the last file was not opened; kc shows it */
} vi;

/* VT100 helpers.  Direct UART path -- we don't want history or echo
 * interfering. */
/* A program that has the whole screen tells the terminal so: what it draws is no text to keep. */
static void vt_whole_screen(void) { cwrite("\033[?1049h\033[2J\033[H"); }
static void vt_end_screen(void)   { cwrite("\033[2J\033[H\033[?1049l"); }
static void vt_move(int row, int col)
{
	/* row/col are 1-based here. */
	cwrite("\033[");
	cprint_long(row);
	cputc(';');
	cprint_long(col);
	cputc('H');
}
static void vt_clear_eol(void) { cwrite("\033[K"); }
static void vt_invert_on(void)  { cwrite("\033[7m"); }
static void vt_invert_off(void) { cwrite("\033[0m"); }

static void vi_copy_str(char *dst, const char *src, size_t cap)
{
	size_t i = 0;
	for (; src[i] && i < cap - 1; i++) dst[i] = src[i];
	dst[i] = '\0';
}

static int vi_load(const char *path)
{
	vi.refused = 0;
	int n = text_load(path, vi.lines, &vi.refused);
	if (n < 0) { text_refuse("vi", path, vi.refused); return -1; }
	vi.nlines = n; vi.cy = vi.cx = vi.top = 0; vi.dirty = 0;
	vi.mode = VI_NORMAL; vi.cmdlen = 0; vi.status[0] = '\0';
	vi_copy_str(vi.path, path, sizeof(vi.path));
	if (n == 0) {	/* one empty line to write on */
		vi.lines[0][0] = '\0';
		vi.nlines = 1;
	}
	return 0;
}

static int vi_save(void)
{
	long total = text_save(vi.path, vi.lines, vi.nlines);
	if (total < 0) {
		vi_copy_str(vi.status, "NOT saved: cannot write, or disk full",
			    sizeof(vi.status));
		return -1;
	}
	vi.dirty = 0;
	/* Format a status: "saved N bytes". */
	char *p = vi.status;
	const char *s = "saved ";
	while (*s) *p++ = *s++;
	p = udec(p, total);
	*p++ = ' '; *p++ = 'b'; *p++ = 'y'; *p++ = 't'; *p++ = 'e'; *p++ = 's';
	*p = '\0';
	return 0;
}

/* The rows that a line takes.  In its own one the cursor needs room after the last letter. */
static int vi_height(int li)
{
	int last = (int)ustrlen(vi.lines[li]);
	if (li != vi.cy && last > 0) last--;
	return last / vi.cols + 1;
}

/* The rows from the top of the window down to the end of the cursor's line. */
static int vi_rows_used(void)
{
	int rows = 0;
	for (int li = vi.top; li <= vi.cy; li++) rows += vi_height(li);
	return rows;
}

/* Append to the status bar what still fits. */
static int vi_bar(int at, const char *s)
{
	int n = 0;
	while (s[n] && at + n < vi.cols - 1) n++;
	cwriten(s, (size_t)n);
	return at + n;
}

static void vi_draw(void)
{
	struct winsize w = window();
	vi.rows = (w.ws_row > 2 ? w.ws_row : 24) - 1;
	vi.cols =  w.ws_col > 9 ? w.ws_col : 80;

	if (vi.cy < vi.top) vi.top = vi.cy;
	while (vi.top < vi.cy && vi_rows_used() > vi.rows) vi.top++;

	/* Row by row over what was there: clearing the screen first would flicker. */
	int row = 1, cursor = 1;
	for (int li = vi.top; row <= vi.rows; li++) {
		const char *s = li < vi.nlines ? vi.lines[li] : "~";	/* ~: the end */
		int len  = (int)ustrlen(s);
		int rows = li < vi.nlines ? vi_height(li) : 1;
		if (li == vi.cy) cursor = row;
		for (int from = 0; rows-- > 0 && row <= vi.rows; from += vi.cols, row++) {
			int n = len - from < vi.cols ? len - from : vi.cols;
			vt_move(row, 1);
			cwriten(s + from, (size_t)n);
			if (n < vi.cols) vt_clear_eol();
		}
	}

	/* The status bar.  First what counts most: a phone has 45 columns. */
	const char *name = vi.path;
	for (const char *p = name; *p; p++) if (*p == '/') name = p + 1;
	char place[32], *p = place;
	*p++ = ' ';
	p = udec(p, vi.cy + 1);
	*p++ = ':';
	udec(p, vi.cx + 1);
	vt_move(vi.rows + 1, 1);
	if (vi.mode == VI_COMMAND) {
		vi.cmdbuf[vi.cmdlen] = '\0';
		cputc(':');
		vi_bar(1, vi.cmdbuf);
		vt_clear_eol();
		return;			/* the cursor stays here */
	}
	vt_invert_on();
	int at = vi_bar(0, vi.status[0] ? vi.status : vi.mode == VI_INSERT ? "INSERT" : "NORMAL");
	at = vi_bar(at, " ");
	at = vi_bar(at, name);
	if (vi.dirty) at = vi_bar(at, " [+]");
	at = vi_bar(at, place);
	if (!vi.status[0])
		vi_bar(at, vi.mode == VI_INSERT ? "  Esc=stop writing" : "  i=write :wq=save+quit");
	vt_clear_eol();
	vt_invert_off();
	vt_move(cursor + vi.cx / vi.cols, vi.cx % vi.cols + 1);
}

/* ---- key handling ---- */

static void vi_clamp_cx(void)
{
	int len = (int)ustrlen(vi.lines[vi.cy]);
	if (vi.cx > len) vi.cx = len;
	if (vi.cx < 0)   vi.cx = 0;
}

static void vi_move_left(void)  { if (vi.cx > 0) vi.cx--; }
static void vi_move_right(void) { vi.cx++; vi_clamp_cx(); }
static void vi_move_up(void)
{
	if (vi.cy > 0) { vi.cy--; vi_clamp_cx(); }
}
static void vi_move_down(void)
{
	if (vi.cy + 1 < vi.nlines) { vi.cy++; vi_clamp_cx(); }
}

static void vi_insert_char(char c)
{
	char *ln = vi.lines[vi.cy];
	int len = (int)ustrlen(ln);
	if (len + 1 >= VI_MAX_LINE) {
		vi_copy_str(vi.status, "this line is full", sizeof(vi.status));
		return;
	}
	for (int i = len + 1; i > vi.cx; i--) ln[i] = ln[i - 1];
	ln[vi.cx] = c;
	vi.cx++;
	vi.dirty = 1;
}

static void vi_backspace(void)
{
	if (vi.cx == 0) return;
	char *ln = vi.lines[vi.cy];
	int len = (int)ustrlen(ln);
	for (int i = vi.cx - 1; i < len; i++) ln[i] = ln[i + 1];
	vi.cx--;
	vi.dirty = 1;
}

static void vi_delete_char(void)
{
	char *ln = vi.lines[vi.cy];
	int len = (int)ustrlen(ln);
	if (vi.cx >= len) return;
	for (int i = vi.cx; i < len; i++) ln[i] = ln[i + 1];
	vi.dirty = 1;
}

static void vi_delete_line(void)
{
	if (vi.nlines == 1) { vi.lines[0][0] = '\0'; vi.cx = 0; vi.dirty = 1; return; }
	for (int i = vi.cy; i < vi.nlines - 1; i++)
		vi_copy_str(vi.lines[i], vi.lines[i + 1], VI_MAX_LINE);
	vi.nlines--;
	if (vi.cy >= vi.nlines) vi.cy = vi.nlines - 1;
	vi_clamp_cx();
	vi.dirty = 1;
}

static int vi_full(void)
{
	if (vi.nlines < VI_MAX_LINES) return 0;
	vi_copy_str(vi.status, "vi holds 64 lines, not more", sizeof(vi.status));
	return 1;
}

static void vi_open_line_below(void)
{
	if (vi_full()) return;
	for (int i = vi.nlines; i > vi.cy + 1; i--)
		vi_copy_str(vi.lines[i], vi.lines[i - 1], VI_MAX_LINE);
	vi.nlines++;
	vi.cy++;
	vi.lines[vi.cy][0] = '\0';
	vi.cx = 0;
	vi.dirty = 1;
	vi.mode = VI_INSERT;
}

static void vi_open_line_above(void)
{
	if (vi_full()) return;
	for (int i = vi.nlines; i > vi.cy; i--)
		vi_copy_str(vi.lines[i], vi.lines[i - 1], VI_MAX_LINE);
	vi.nlines++;
	vi.lines[vi.cy][0] = '\0';
	vi.cx = 0;
	vi.dirty = 1;
	vi.mode = VI_INSERT;
}

/* Returns 1 to quit ("q" / "q!" / "wq" / "x"), 0 to stay. */
static int vi_run_command(const char *cmd)
{
	if (cmd[0] == '\0') return 0;
	if (!ustrcmp(cmd, "w"))   { vi_save(); return 0; }
	if (!ustrcmp(cmd, "wq") || !ustrcmp(cmd, "x")) return vi_save() == 0;
	if (!ustrcmp(cmd, "q!"))  { return 1; }
	if (!ustrcmp(cmd, "q")) {
		if (vi.dirty) {
			vi_copy_str(vi.status,
				    "unsaved changes (use q!)",
				    sizeof(vi.status));
			return 0;
		}
		return 1;
	}
	vi_copy_str(vi.status, "?", sizeof(vi.status));
	return 0;
}

static int vi_normal_key(int c, int prev_g)
{
	vi.status[0] = '\0';	/* clear stale status on next key */
	switch (c) {
	case 'h': vi_move_left(); break;
	case 'l': vi_move_right(); break;
	case 'k': vi_move_up(); break;
	case 'j': vi_move_down(); break;
	case '0': vi.cx = 0; break;
	case '$':
		vi.cx = (int)ustrlen(vi.lines[vi.cy]);
		if (vi.cx > 0) vi.cx--;
		break;
	case 'G': vi.cy = vi.nlines - 1; vi_clamp_cx(); break;
	case 'g':
		if (prev_g) { vi.cy = 0; vi_clamp_cx(); }
		return 'g';	/* tell caller we saw the first g */
	case 'i': vi.mode = VI_INSERT; break;
	case 'a': if (vi.cx < (int)ustrlen(vi.lines[vi.cy])) vi.cx++;
		  vi.mode = VI_INSERT; break;
	case 'I': vi.cx = 0; vi.mode = VI_INSERT; break;
	case 'A': vi.cx = (int)ustrlen(vi.lines[vi.cy]);
		  vi.mode = VI_INSERT; break;
	case 'o': vi_open_line_below(); break;
	case 'O': vi_open_line_above(); break;
	case 'x': vi_delete_char(); break;
	case 'd':
		if (prev_g == 'd') vi_delete_line();
		else               return 'd';
		break;
	case ':':
		vi.mode = VI_COMMAND;
		vi.cmdlen = 0;
		break;
	default: break;
	}
	return 0;
}

static void cmd_vi(int argc, char *argv[])
{
	if (argc < 2) { cwrite("usage: vi <path>\r\n"); return; }
	char path[128];
	resolve_path(argv[1], path, sizeof(path));
	if (vi_load(path) < 0) return;

	struct sigaction saved[2];
	editor_signals(saved);

	int prev_g = 0;
	int in_esc = 0, in_csi = 0;
	enum vi_mode esc_mode = VI_NORMAL;	/* mode an arrow key goes back to */
	window_new = 1;
	for (;;) {
		if (window_new) {
			window_new = 0;
			vt_whole_screen();
		}
		vi_draw();
		if (window_new) continue;

		int c = read_one();
		if (c < 0) { sys_yield(); continue; }

		if (in_csi) {
			in_csi = 0;
			/* Arrow keys translate to hjkl */
			if      (c == 'A') vi_move_up();
			else if (c == 'B') vi_move_down();
			else if (c == 'C') vi_move_right();
			else if (c == 'D') vi_move_left();
			vi.mode = esc_mode;
			prev_g = 0;
			continue;
		}
		if (in_esc) {
			in_esc = 0;
			if (c == '[') { in_csi = 1; continue; }
			/*
			 * Lone ESC: the prior byte was the user asking to
			 * return to NORMAL, which it did.  FALL THROUGH,
			 * so c is dispatched as a fresh keypress.  Without
			 * the fall-through (older code did `continue;` here)
			 * the byte after ESC was silently swallowed -- so
			 * ESC':' looked like a no-op instead of entering
			 * COMMAND mode.
			 */
			prev_g = 0;
			/* fall through to the dispatch below */
		}
		if (c == 0x1B) {	/* ESC */
			/* Show NORMAL at once.  If this is the start of an
			 * arrow key, writing goes on after it. */
			esc_mode = vi.mode == VI_INSERT ? VI_INSERT : VI_NORMAL;
			vi.mode = VI_NORMAL;
			vi.cmdlen = 0;
			in_esc = 1;
			continue;
		}

		if (vi.mode == VI_INSERT) {
			if (c == '\r' || c == '\n') {
				/* Split the line at cx. */
				if (vi_full()) continue;
				char *ln = vi.lines[vi.cy];
				char tail[VI_MAX_LINE];
				vi_copy_str(tail, ln + vi.cx, sizeof(tail));
				ln[vi.cx] = '\0';
				for (int i = vi.nlines; i > vi.cy + 1; i--)
					vi_copy_str(vi.lines[i],
						    vi.lines[i - 1],
						    VI_MAX_LINE);
				vi.nlines++;
				vi.cy++;
				vi_copy_str(vi.lines[vi.cy], tail, VI_MAX_LINE);
				vi.cx = 0;
				vi.dirty = 1;
				continue;
			}
			if (c == 0x08 || c == 0x7F) {
				vi_backspace();
				continue;
			}
			if (c >= 0x20 && c < 0x7F) vi_insert_char((char)c);
			continue;
		}

		if (vi.mode == VI_COMMAND) {
			if (c == '\r' || c == '\n') {
				vi.cmdbuf[vi.cmdlen] = '\0';
				int quit = vi_run_command(vi.cmdbuf);
				vi.cmdlen = 0;
				vi.mode = VI_NORMAL;
				if (quit) break;
				continue;
			}
			if (c == 0x08 || c == 0x7F) {
				if (vi.cmdlen > 0) vi.cmdlen--;
				continue;
			}
			if (c >= 0x20 && c < 0x7F
			    && vi.cmdlen + 1 < (int)sizeof(vi.cmdbuf)) {
				vi.cmdbuf[vi.cmdlen++] = (char)c;
			}
			continue;
		}

		/* NORMAL mode */
		prev_g = vi_normal_key(c, prev_g);
	}
	vt_end_screen();

	editor_signals_back(saved);
}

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
 * -1 if it cannot be loaded. */
static int run_program(const char *path, char *const *argv)
{
	tty_for_program(1);
	long tid = sys_execve(path, (const char *const *)argv);
	if (tid >= 0) {
		sigint_child_tid = tid;
		sys_wait((int)tid);
		sigint_child_tid = 0;
	}
	tty_for_program(0);
	return tid < 0 ? -1 : 0;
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
	 * around $fd, push/pop, vc) or share the editor's display
	 * (ked/vi/kc) -- those can't usefully be separate processes
	 * yet. */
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
	else if (!ustrcmp(argv[0], "ked"))    cmd_ked(argc, argv);
	else if (!ustrcmp(argv[0], "vi"))     cmd_vi(argc, argv);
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
