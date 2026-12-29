/*
 * <termios.h> -- how the terminal treats what is typed
 *
 * While a program runs, the shell has the terminal show each key and pass on
 * whole lines.  A program that wants each key at once clears ICANON and ECHO,
 * and sets them again when it is done.
 *
 * The numbers must match include/kappara/io/termios.h.
 */
#ifndef LIBC_TERMIOS_H
#define LIBC_TERMIOS_H

#include <stropts.h>

#define ISIG	0x0001		/* Ctrl-C sends SIGINT */
#define ICANON	0x0002		/* whole lines, with Backspace */
#define ECHO	0x0008		/* show what is typed */
#define ECHOE	0x0010
#define ECHOK	0x0020
#define EXTPROC	0x10000		/* the other side of the line shows and edits it (read only) */

struct termios {
	unsigned int c_iflag, c_oflag, c_cflag, c_lflag;
	unsigned char c_cc[8];
};

#define TCSANOW	0

static inline int tcgetattr(int fd, struct termios *t)
{
	return ioctl(fd, 0x5401, (long)t);	/* TCGETA */
}

static inline int tcsetattr(int fd, int when, const struct termios *t)
{
	(void)when;
	return ioctl(fd, 0x5402, (long)t);	/* TCSETA */
}

/* How big the window is; all 0 when nobody knows.  After a change the program in front gets
 * SIGWINCH.  A read() that waits then returns -1, if the program has a handler for it. */
struct winsize {
	unsigned short ws_row, ws_col, ws_xpixel, ws_ypixel;
};

static inline int tcgetwinsize(int fd, struct winsize *w)
{
	return ioctl(fd, 0x5468, (long)w);	/* TIOCGWINSZ */
}

static inline int tcsetwinsize(int fd, const struct winsize *w)
{
	return ioctl(fd, 0x5467, (long)w);	/* TIOCSWINSZ */
}

#endif
