/*
 * <fcntl.h> -- how a file is open, as in System V Release 4.
 *
 * A call on a pipe, a terminal, a network stream or any other stream waits when it
 * cannot go on: read when nothing is there, write when the stream is full.  With
 * O_NONBLOCK it does not wait.  It answers -1 with errno EAGAIN, and the program
 * decides what to do:
 *
 *	fcntl(fd, F_SETFL, O_NONBLOCK);		never wait
 *	fcntl(fd, F_SETFL, 0);			wait again
 *	fd = open("/dev/tcp", O_NONBLOCK);	never wait, from the start
 *
 * It belongs to the open file: descriptors that dup made of it, and a child of fork,
 * see the same.
 *
 *	fcntl(fd, F_SETFD, FD_CLOEXEC);		a program started by execve does not get fd
 */

#ifndef LIBC_FCNTL_H
#define LIBC_FCNTL_H

/* For open.  A program may read and write each file it opens.  O_TRUNC makes it empty. */
#define O_TRUNC		0x01
#define O_NONBLOCK	0x80

#define F_GETFD		1
#define F_SETFD		2
#define F_GETFL		3
#define F_SETFL		4
#define FD_CLOEXEC	1

int open (const char *path, int flags);
int fcntl(int fd, int cmd, ...);

#endif /* LIBC_FCNTL_H */
