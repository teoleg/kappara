/*
 * cmd/devmodel.h -- the big model as programs in kappara get it (ADR-0005)
 *
 * It is mapped from /dev/model, and threads on the other CPUs help with it.  In the
 * iPhone app the machine computes it, and the program only asks (ADR-0007): it maps no more
 * than the tables that turn text into tokens.
 */
#ifndef CMD_DEVMODEL_H
#define CMD_DEVMODEL_H

#include "bigmodel.h"
#include "../user/syscall.h"

static int big_fd;

static void big_ask_machine(const struct model_req *r, struct model_ans *a)
{
	if (write(big_fd, r, sizeof(*r)) != (long)sizeof(*r)
	 || read(big_fd, a, sizeof(*a)) != (long)sizeof(*a) || a->error)
		die("the model does not answer");
}

/* The mapped model, or 0 when there is none or this CPU cannot run it. */
static const struct big_file *big_from_kernel(void)
{
	static char names[1024];
	long n = ls("/dev", names, sizeof(names) - 1);	/* the kernel logs a failed open */
	names[n > 0 ? n : 0] = 0;
	if (!strstr(names, "model")) return 0;

	struct model_req hello = { .op = MODEL_HELLO };
	struct model_ans a;
	big_fd = open("/dev/model", 2);
	if (big_fd < 0) return 0;
	if (write(big_fd, &hello, sizeof(hello)) == (long)sizeof(hello)
	 && read(big_fd, &a, sizeof(a)) == (long)sizeof(a))
		big_remote = big_ask_machine;
	else if (!big_can_run())
		return 0;

	const struct big_file *f = mmap(0, 4096, PROT_READ, MAP_SHARED, big_fd, 0);
	if (f == MAP_FAILED) return 0;
	f = mmap(0, big_remote ? big_tables(f) : f->size, PROT_READ, MAP_SHARED, big_fd, 0);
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
	if (big_remote) return 1;
	if (pipe(big_pipe) < 0) return 0;
	for (int i = 1; i < cpus && i <= BIG_WORKERS; i++)
		if (sys_spawn(big_thread, 0) < 0) break;
	return 1;
}

#endif /* CMD_DEVMODEL_H */
