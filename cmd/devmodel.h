/*
 * cmd/devmodel.h -- the big model as programs in kappara get it (ADR-0005)
 *
 * It is mapped from /dev/model, and threads on the other CPUs help with it.
 */
#ifndef CMD_DEVMODEL_H
#define CMD_DEVMODEL_H

#include "bigmodel.h"
#include "../user/syscall.h"

/* The mapped model, or 0 when there is none or this CPU cannot run it. */
static const struct big_file *big_from_kernel(void)
{
	static char names[1024];
	long n = ls("/dev", names, sizeof(names) - 1);	/* the kernel logs a failed open */
	names[n > 0 ? n : 0] = 0;
	if (!strstr(names, "model") || !big_can_run()) return 0;

	int fd = open("/dev/model", 0);
	const struct big_file *f = mmap(0, 4096, PROT_READ, MAP_SHARED, fd, 0);
	if (fd < 0 || f == MAP_FAILED) return 0;
	f = mmap(0, f->size, PROT_READ, MAP_SHARED, fd, 0);
	close(fd);
	return f == MAP_FAILED ? 0 : f;
}

static void big_thread(long unused)
{
	(void)unused;
	close(big_pipe[1]);
	big_worker();
	_exit(0);
}

/* One helper for each CPU but this one.  They end with the program. */
static int big_helpers(int cpus)
{
	if (pipe(big_pipe) < 0) return 0;
	for (int i = 1; i < cpus && i <= BIG_WORKERS; i++)
		if (sys_spawn(big_thread, 0) < 0) break;
	return 1;
}

#endif /* CMD_DEVMODEL_H */
