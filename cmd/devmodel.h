/*
 * cmd/devmodel.h -- the big model as programs in kappara get it (ADR-0005)
 *
 * The weights are mapped from /dev/weights, and threads on the other CPUs help with them.
 * In the iPhone app the machine computes the model, and the program only asks it, through
 * /dev/model (ADR-0007): it maps no more than the tables that turn text into tokens.
 *
 * Asking is a message each way (ADR-0019): the request is the control part of a putmsg(),
 * and the answer is the control part that getmsg() gives.  This is the one place where
 * tellme, modeld and the self-test say it.
 */
#ifndef CMD_DEVMODEL_H
#define CMD_DEVMODEL_H

#include <stropts.h>

#include "bigmodel.h"
#include "../user/syscall.h"

static int big_fd;

/* One request to the machine and its answer.  -1 when none came. */
static int big_request(int fd, const struct model_req *r, struct model_ans *a)
{
	struct strbuf req = { .len = sizeof(*r), .buf = (void *)r };
	struct strbuf ans = { .maxlen = sizeof(*a), .buf = a };
	int flags = 0;
	return putmsg(fd, &req, NULL, 0) < 0 || getmsg(fd, &ans, NULL, &flags) < 0
	    || ans.len != (int)sizeof(*a) ? -1 : 0;
}

static void big_ask_machine(const struct model_req *r, struct model_ans *a)
{
	if (big_request(big_fd, r, a) < 0 || a->error) die("the model does not answer");
}

/* The mapped model, or 0 when there is none or this CPU cannot run it. */
static const struct big_file *big_from_kernel(void)
{
	static char names[1024];
	long n = ls("/dev", names, sizeof(names) - 1);	/* the kernel logs a failed open */
	names[n > 0 ? n : 0] = 0;
	if (!strstr(names, "weights")) return 0;

	/* /dev/model is there only where a machine computes. */
	if (strstr(names, "model")) {
		struct model_req hello = { .op = MODEL_HELLO };
		struct model_ans a;
		big_fd = open("/dev/model", 2);
		if (big_fd >= 0 && big_request(big_fd, &hello, &a) == 0)
			big_remote = big_ask_machine;
	}
	if (!big_remote && !big_can_run()) return 0;

	int weights = open("/dev/weights", 0);
	if (weights < 0) return 0;
	const struct big_file *f = mmap(0, 4096, PROT_READ, MAP_SHARED, weights, 0);
	if (f == MAP_FAILED) return 0;
	f = mmap(0, big_remote ? big_tables(f) : f->size, PROT_READ, MAP_SHARED, weights, 0);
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
