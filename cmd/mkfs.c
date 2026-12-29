/*
 * cmd/mkfs.c -- erase a disk, so that the next start gives it a new filesystem
 *
 * kappara formats a disk only when its first 64 KB are zeros, because anything else
 * may be somebody's files (ADR-0003).  This writes those zeros, after asking.
 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define BLANK	(64 * 1024)

/* Is this disk, or a part of it, in use? */
static int mounted(const char *name)
{
	static char text[2048];
	int fd = open("/proc/mounts", 0);
	long n = 0, k;
	if (fd < 0) return 1;		/* cannot tell */
	while (n < (long)sizeof(text) - 1 && (k = read(fd, text + n, sizeof(text) - 1 - n)) > 0)
		n += k;
	close(fd);
	text[n] = 0;
	for (const char *l = text; l; l = strchr(l, '\n')) {
		if (*l == '\n') l++;
		if (!strncmp(l, name, strlen(name))) return 1;
	}
	return 0;
}

int main(int argc, char **argv)
{
	static char zero[4096], reply[16];
	if (argc != 2 || strncmp(argv[1], "/dev/", 5)) {
		printf("usage: mkfs /dev/DISK\n");
		return 1;
	}
	if (mounted(argv[1] + 5)) {
		printf("mkfs: %s is in use\n", argv[1]);
		return 1;
	}
	int fd = open(argv[1], 0);
	if (fd < 0) {
		printf("mkfs: there is no %s\n", argv[1]);
		return 1;
	}
	printf("All files on %s will be lost. Type yes to go on: ", argv[1]);
	fflush(stdout);
	if (!fgets(reply, sizeof(reply), stdin) || strncmp(reply, "yes", 3)) {
		printf("Nothing was changed.\n");
		return 1;
	}
	for (int at = 0; at < BLANK; at += (int)sizeof(zero))
		if (write(fd, zero, sizeof(zero)) != (long)sizeof(zero)) {
			printf("mkfs: cannot write to %s\n", argv[1]);
			return 1;
		}
	close(fd);
	printf("%s is empty now. It gets a new filesystem when kappara starts again.\n", argv[1]);
	return 0;
}
