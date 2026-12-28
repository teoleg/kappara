/*
 * cmd/more.c -- paginate input one screenful at a time.
 *
 * Usage:
 *   more <file> [...]    -- page through each named file
 *   more                 -- page through stdin (e.g. `cat foo | more`)
 *
 * After each page the program prompts "--More--" and waits for one
 * keystroke on the controlling tty:
 *   SPACE / ENTER  -- next page
 *   q              -- quit
 *
 * Keys are read from the terminal of stderr, NOT from the pipe --
 * otherwise `cat foo | more` couldn't tell user input from input data.
 * Real more(1) does the same.
 *
 * A page is as long as the window, less one row for the prompt.  A line that
 * is wider than the window takes more than one row.  Without a known size
 * (see stty) a page has 20 lines.
 *
 * After Ctrl-Z and fg the page is shown again: the shell has written below it.
 */

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

static int page = 20, cols;	/* rows, and columns if they are known */

static void look_at_window(void)
{
	struct winsize w;
	if (tcgetwinsize(1, &w) < 0 || w.ws_row < 3 || w.ws_col < 9) return;
	page = w.ws_row - 1;
	cols = w.ws_col;
}

/* The page on the screen. */
static struct { char *text; size_t have, room; } shown;

static void show(const char *s, size_t n)
{
	write(1, s, n);
	if (shown.have + n > shown.room) {
		char *more = realloc(shown.text, shown.have + n + 4096);
		if (!more) return;
		shown.text = more;
		shown.room = shown.have + n + 4096;
	}
	memcpy(shown.text + shown.have, s, n);
	shown.have += n;
}

static volatile int again;		/* the page has to be shown again */
static volatile int interrupted;	/* ... and a read() has ended for that reason only */

static void on_continue(int sig)
{
	(void)sig;
	again = interrupted = 1;
}

/* A stream takes 2 KB at once and not more. */
static void show_again(void)
{
	for (size_t i = 0; i < shown.have; i += 1024)
		write(1, shown.text + i, shown.have - i < 1024 ? shown.have - i : 1024);
}

/* Show the prompt, read one byte from the tty.  Returns:
 *    0  = continue (space / enter / anything else)
 *   -1  = quit (q / Q / EOF on the tty)
 *    1  = it was stopped, and goes on */
static int prompt_continue(void)
{
	write(1, "--More--", 8);
	const int fd = 2;	/* stdin might be the pipe */
	char c = 0;
	/* One key, without Enter and without showing it. */
	struct termios was, key;
	int set = tcgetattr(fd, &was) == 0;
	if (set) {
		key = was;
		key.c_lflag &= ~(unsigned)(ICANON | ECHO);
		tcsetattr(fd, TCSANOW, &key);
	}
	long n = again ? -1 : read(fd, &c, 1);
	/* nc on another computer sends whole lines: this Enter is no second key. */
	char rest = c;
	while (n == 1 && set && was.c_lflag & EXTPROC && rest != '\n'
	       && read(fd, &rest, 1) == 1) ;
	if (set) tcsetattr(fd, TCSANOW, &was);
	/* Erase the "--More--" prompt by overwriting with spaces + CR
	 * so the next page starts at column 0 without the artifact. */
	write(1, "\r        \r", 10);
	if (n != 1 && again) {
		again = 0;
		return 1;
	}
	if (n != 1) return -1;
	if (c == 'q' || c == 'Q') return -1;
	return 0;
}

static int page_fd(int fd)
{
	char buf[1024];
	int  rows = 0, x = 0;
	for (;;) {
		interrupted = 0;
		long r = read(fd, buf, sizeof(buf)), out = 0;
		if (r < 0 && interrupted) continue;
		if (r <= 0) break;
		for (long i = 0; i < r; i++) {
			char c = buf[i];
			if (c == '\n') { rows++; x = 0; }
			else if (c == '\r') x = 0;
			else if (c == '\t') x = cols && (x | 7) + 1 >= cols ? cols - 1 : (x | 7) + 1;
			else if ((c & 0xc0) != 0x80) x++;	/* not inside a letter */
			if (cols && x > cols) { rows++; x = 1; }
			if (rows < page) continue;
			/* This letter still belongs to the page if it ends a row. */
			long end = c == '\n' ? i + 1 : i;
			show(buf + out, (size_t)(end - out));
			if (c != '\n') show("\n", 1);
			out = end;
			int key;
			while ((key = prompt_continue()) > 0) show_again();
			if (key < 0) return 1;
			look_at_window();
			rows = 0;
			shown.have = 0;
		}
		if (out < r) show(buf + out, (size_t)(r - out));
	}
	return 0;
}

static int page_path(const char *path)
{
	int fd = open(path, 0);
	if (fd < 0) {
		write(2, "more: cannot open '", 19);
		write(2, path, (size_t)strlen(path));
		write(2, "'\n", 2);
		return -1;
	}
	int r = page_fd(fd);
	close(fd);
	return r;
}

int main(int argc, char **argv)
{
	const struct sigaction sa = { .sa_handler = on_continue };
	sigaction(SIGCONT, &sa, NULL);
	look_at_window();
	if (argc < 2) {
		/* No file argument -- page stdin.  Matches the
		 * `cat foo | more` use case. */
		return page_fd(0);
	}
	int rc = 0;
	for (int i = 1; i < argc; i++) {
		int r;
		if (!strcmp(argv[i], "-")) r = page_fd(0);
		else                        r = page_path(argv[i]);
		if (r < 0) rc = 1;
		if (r > 0) break;	/* user hit q */
	}
	return rc;
}
