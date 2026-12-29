/*
 * cmd/strsetup.c -- the STREAMS drivers and their device files
 *
 *     strsetup -c     show the drivers and modules that the kernel has, with their numbers
 *     strsetup -i     make the device files of /etc/strsetup.conf that are missing
 *     strsetup -d     remove the device files in /dev whose driver is not there
 *
 * The command of Digital UNIX, with its three options.  There the administrator kept the
 * table /etc/strsetup.conf, and `strsetup -i` ran at every start.  kappara's kernel makes
 * its device files itself and writes the table (ADR-0018), so -i is for after an `rm`.
 * The table lists the disks as well, which DEC's did not, so -i brings them back too.
 *
 * What the kernel has is read from /proc/streams: the modules by name, the drivers by
 * number, the disk drivers by number.  A device file is made with mknod, removed with
 * unlink, and /dev is read with ll, as any program does it.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mkdev.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_NAMES	96
#define NAME_LEN	28

struct named {
	char name[NAME_LEN];
	int  number;		/* -1: a module, which has none */
};

static struct named drivers[MAX_NAMES], disks[MAX_NAMES], modules[MAX_NAMES];
static int ndrivers, ndisks, nmodules;

static char text[16384];

/* The whole of a file as a string, or NULL. */
static char *slurp(const char *path)
{
	int fd = open(path, 0), n = 0, r;
	if (fd < 0) return NULL;
	while (n < (int)sizeof(text) - 1 && (r = (int)read(fd, text + n, sizeof(text) - 1 - n)) > 0)
		n += r;
	close(fd);
	text[n] = 0;
	return text;
}

static void add(struct named *list, int *n, const char *name, int number)
{
	if (*n == MAX_NAMES) return;
	strncpy(list[*n].name, name, NAME_LEN - 1);
	list[*n].name[NAME_LEN - 1] = 0;
	list[(*n)++].number = number;
}

static int by_name(const struct named *list, int n, const char *name)
{
	for (int i = 0; i < n; i++)
		if (!strcmp(list[i].name, name)) return list[i].number;
	return -1;
}

static int by_number(const struct named *list, int n, int number)
{
	for (int i = 0; i < n; i++)
		if (list[i].number == number) return 1;
	return 0;
}

/* The next word of a line, cut out of it; NULL at the line's end. */
static char *word(char **at)
{
	char *p = *at;
	while (*p == ' ' || *p == '\t') p++;
	if (!*p) return NULL;
	char *start = p;
	while (*p && *p != ' ' && *p != '\t') p++;
	if (*p) *p++ = 0;
	*at = p;
	return start;
}

/* /proc/streams: a list of names, then two lists of "number name", three to a line. */
static int read_kernel(void)
{
	char *s = slurp("/proc/streams");
	if (!s) {
		puts("strsetup: cannot read /proc/streams");
		return -1;
	}
	enum { NONE, MODULES, DRIVERS, DISKS } part = NONE;
	for (char *line = s; line && *line; ) {
		char *end = strchr(line, '\n');
		if (end) *end = 0;
		if      (!strcmp(line, "registered modules/drivers:")) part = MODULES;
		else if (!strcmp(line, "drivers by number:"))          part = DRIVERS;
		else if (!strcmp(line, "disk drivers by number:"))     part = DISKS;
		else if (line[0] != ' ')                               part = NONE;
		else if (part == MODULES) {
			char *name = word(&line);
			if (name) add(modules, &nmodules, name, -1);
		} else if (part != NONE) {
			char *number, *name;
			while ((number = word(&line)) && (name = word(&line)))
				add(part == DRIVERS ? drivers : disks,
				    part == DRIVERS ? &ndrivers : &ndisks, name, atoi(number));
		}
		line = end ? end + 1 : NULL;
	}
	if (!ndrivers) {
		puts("strsetup: /proc/streams has no list of drivers by number");
		return -1;
	}
	return 0;
}

/* -c: one table.  A name that is a driver and a module too, such as tcp, is a device. */
static int show(void)
{
	printf("%-14s %-8s %s\n", "name", "type", "number");
	for (int i = 0; i < ndrivers; i++)
		printf("%-14s %-8s %6d\n", drivers[i].name, "device", drivers[i].number);
	for (int i = 0; i < nmodules; i++)
		if (by_name(drivers, ndrivers, modules[i].name) < 0)
			printf("%-14s %s\n", modules[i].name, "module");
	for (int i = 0; i < ndisks; i++)
		printf("%-14s %-8s %6d\n", disks[i].name, "disk", disks[i].number);
	return 0;
}

/* The files of /dev: for each "chr|blk  major, minor name" of ll, call what(). */
static int each_file(void (*what)(int block, int driver, int device, const char *name))
{
	static char rows[16384];
	long n = ll("/dev", rows, sizeof(rows) - 1);
	if (n < 0) {
		puts("strsetup: cannot read /dev");
		return -1;
	}
	rows[n] = 0;
	for (char *line = rows; line && *line; ) {
		char *end = strchr(line, '\n');
		if (end) *end = 0;
		char *kind = word(&line), *driver = word(&line), *device = word(&line),
		     *name = word(&line);
		if (kind && name && (!strcmp(kind, "chr") || !strcmp(kind, "blk")))
			what(kind[0] == 'b', atoi(driver), atoi(device), name);
		line = end ? end + 1 : NULL;
	}
	return 0;
}

static struct named present[160];
static int npresent;

static void note_present(int block, int driver, int device, const char *name)
{
	(void)block; (void)driver; (void)device;
	if (npresent < (int)(sizeof(present) / sizeof(present[0])))
		add(present, &npresent, name, 0);
}

/* -i: what the table has and /dev has not. */
static int make_missing(void)
{
	if (each_file(note_present) < 0) return 1;
	char *s = slurp("/etc/strsetup.conf");
	if (!s) {
		puts("strsetup: cannot read /etc/strsetup.conf");
		return 1;
	}
	int made = 0, bad = 0, clone = by_name(drivers, ndrivers, "clone");
	for (char *line = s; line && *line; ) {
		char *end = strchr(line, '\n');
		if (end) *end = 0;
		char *driver = word(&line), *file = word(&line), *kind = word(&line),
		     *device = word(&line);
		line = end ? end + 1 : NULL;
		if (!driver || driver[0] == '#' || !device || strncmp(file, "/dev/", 5))
			continue;
		if (by_name(present, npresent, file + 5) >= 0)
			continue;
		int block  = kind[0] == 'b';
		int number = block ? by_name(disks, ndisks, driver)
				   : by_name(drivers, ndrivers, driver);
		int cloned = !block && !strcmp(device, "clone");
		if (number < 0 || (cloned && clone < 0)) {
			printf("strsetup: %s is not made: the kernel has no driver %s\n",
			       file, cloned && number >= 0 ? "clone" : driver);
			bad = 1;
			continue;
		}
		dev_t dev = cloned ? makedev(clone, number) : makedev(number, atoi(device));
		if (mknod(file, block ? S_IFBLK : S_IFCHR, dev) < 0) {
			printf("strsetup: cannot make %s\n", file);
			bad = 1;
			continue;
		}
		printf("made %s (%c %u, %u)\n", file, block ? 'b' : 'c', major(dev), minor(dev));
		made++;
	}
	if (!made && !bad) puts("strsetup: no device file is missing");
	return bad;
}

static int removed, not_removed;

static void remove_orphan(int block, int driver, int device, const char *name)
{
	int clone = by_name(drivers, ndrivers, "clone"), wanted = driver;
	if (block) {
		if (by_number(disks, ndisks, driver)) return;
	} else {
		if (driver == clone && clone >= 0) wanted = device;
		if (by_number(drivers, ndrivers, driver) && by_number(drivers, ndrivers, wanted))
			return;
	}
	char path[64];
	snprintf(path, sizeof(path), "/dev/%s", name);
	if (unlink(path) < 0) {
		printf("strsetup: cannot remove %s\n", path);
		not_removed = 1;
		return;
	}
	printf("removed %s (%c %d, %d): the kernel has no %s %d\n", path, block ? 'b' : 'c',
	       driver, device, block ? "disk driver" : "driver", wanted);
	removed++;
}

/* -d: what /dev has and no driver stands behind. */
static int remove_orphans(void)
{
	if (each_file(remove_orphan) < 0) return 1;
	if (!removed && !not_removed) puts("strsetup: every device file in /dev has its driver");
	return not_removed;
}

int main(int argc, char **argv)
{
	if (argc != 2 || argv[1][0] != '-' || !argv[1][1] || argv[1][2]
	    || !strchr("cid", argv[1][1])) {
		puts("usage: strsetup -c | -i | -d");
		puts("  -c  show the drivers and modules that the kernel has");
		puts("  -i  make the device files of /etc/strsetup.conf that are missing");
		puts("  -d  remove the device files in /dev whose driver is not there");
		return 1;
	}
	if (read_kernel() < 0) return 1;
	switch (argv[1][1]) {
	case 'c': return show();
	case 'i': return make_missing();
	default:  return remove_orphans();
	}
}
