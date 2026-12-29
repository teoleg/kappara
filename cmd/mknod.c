/*
 * cmd/mknod.c -- make a device file
 *
 *     mknod /dev/t c 30 19      a second name for /dev/tcp
 *     mknod /dev/d b 3 1        a second name for the disk /dev/ramdisk1
 *
 * The command of Research Unix, where it was /etc/mknod: a name, c for a character device
 * or b for a block device (a disk), the number of the driver and the number of the device.
 * `ll /dev` shows the two numbers of each file that is there, and `strsetup -c` the number
 * of each driver.
 *
 * The file is made whatever the numbers are.  Whether a driver has them shows at the open,
 * which then fails.  kappara makes device files in /dev only (ADR-0018), and `rm` removes
 * them.
 */

#include <stdio.h>
#include <string.h>
#include <sys/mkdev.h>
#include <sys/stat.h>
#include <unistd.h>

/* A number in decimal, or -1. */
static long number(const char *s)
{
	long v = 0;
	if (!*s) return -1;
	for (; *s; s++) {
		if (*s < '0' || *s > '9' || v > 0xffffff) return -1;
		v = v * 10 + (*s - '0');
	}
	return v;
}

/* The directory of a path and the name in it, for a path as the shell takes it. */
static void split(const char *path, char *dir, size_t cap, const char **name)
{
	char full[256] = "";
	while (path[0] == '.' && path[1] == '/') path += 2;
	if (path[0] != '/' && getcwd(full, sizeof(full) - 1) && strcmp(full, "/"))
		strncat(full, "/", sizeof(full) - strlen(full) - 1);
	strncat(full, path, sizeof(full) - strlen(full) - 1);

	const char *slash = strrchr(full, '/');
	size_t n = slash ? (size_t)(slash - full) : 0;
	if (n == 0) n = 1;			/* the root */
	if (n >= cap) n = cap - 1;
	memcpy(dir, full, n);
	dir[n] = 0;
	slash = strrchr(path, '/');
	*name = slash ? slash + 1 : path;
}

/* Has the directory a file of this name? */
static int there(const char *dir, const char *name)
{
	static char names[8192];
	long n = ls(dir, names, sizeof(names) - 1);
	size_t want = strlen(name);
	if (n <= 0) return 0;
	names[n] = 0;
	for (char *p = names; *p; ) {
		char *end = strchr(p, '\n');
		size_t len = end ? (size_t)(end - p) : strlen(p);
		if (len == want && !memcmp(p, name, len)) return 1;
		p += len;
		while (*p == '\n') p++;
	}
	return 0;
}

int main(int argc, char **argv)
{
	if (argc != 5 || (strcmp(argv[2], "c") && strcmp(argv[2], "b"))) {
		puts("usage: mknod name c|b major minor");
		puts("  c: a character device   b: a block device (a disk)");
		puts("  major: the driver's number   minor: the device's number");
		return 1;
	}
	long driver = number(argv[3]), device = number(argv[4]);
	if (driver < 0 || driver > 255 || device < 0 || device > 0xffffff) {
		puts("mknod: the driver's number is 0 to 255, the device's 0 to 16777215");
		return 1;
	}
	mode_t kind = argv[2][0] == 'c' ? S_IFCHR : S_IFBLK;
	if (mknod(argv[1], kind, makedev(driver, device)) == 0)
		return 0;

	/* Say why, as far as a program can see it. */
	char dir[256];
	const char *name;
	split(argv[1], dir, sizeof(dir), &name);
	if (strcmp(dir, "/dev"))
		printf("mknod: cannot make '%s': device files are made in /dev only\n", argv[1]);
	else if (there(dir, name))
		printf("mknod: cannot make '%s': the name is taken\n", argv[1]);
	else
		printf("mknod: cannot make '%s'\n", argv[1]);
	return 1;
}
