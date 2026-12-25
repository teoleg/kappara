/*
 * cmd/modeld.c -- let other machines use the big model: modeld [PORT]
 *
 * For benchmarks, see docs/BENCHMARK.md.  It answers HTTP requests on TCP port 8080, one
 * at a time, until Ctrl-C.  Nothing starts it by itself, and there is no password.
 */
#include <stddef.h>
#include <sys/auxv.h>

#include "completions.h"
#include "devmodel.h"
#include "tpi.h"

static int client;
static int have, at;		/* what net_get has and how much of it is given out */

static int net_get(char *buf, int size)
{
	static char data[4096];		/* a whole segment, or getmsg drops the rest */
	while (at == have) {
		uint8_t ctl[16];
		int clen = 0;
		at = have = 0;
		if (recv_msg(client, ctl, sizeof(ctl), &clen, data, sizeof(data), &have) < 0) return 0;
		if (clen > 0 && ctl[0] != T_TCP_DATA_IND) return have = 0;
	}
	int n = have - at < size ? have - at : size;
	memcpy(buf, data + at, (size_t)n);
	at += n;
	return n;
}

static int net_put(const char *s, int len)
{
	struct t_tcp_data_req r = { .prim = T_TCP_DATA_REQ };
	return put_prim_data(client, &r, sizeof(r), s, len) < 0 ? -1 : 0;
}

static int cpus_online(void)
{
	static char text[4096];
	int n = 0, got, fd = open("/proc/cpuload", 0);
	if (fd < 0) return 1;
	while (n < (int)sizeof(text) - 1 && (got = (int)read(fd, text + n, sizeof(text) - 1 - (size_t)n)) > 0)
		n += got;
	close(fd);
	text[n] = 0;
	const char *p = strstr(text, "cores online:");
	return p ? atoi(p + strlen("cores online: ")) : 1;
}

int main(int argc, char **argv, char **envp)
{
	int port = argc > 1 ? atoi(argv[1]) : 8080;
	prog = "modeld";
	if (port < 1 || port > 65535) die("usage: modeld [PORT]");
	unsigned long cap = getauxval_from(envp, AT_HWCAP), cap2 = getauxval_from(envp, AT_HWCAP2);
	has_sve  = (cap & HWCAP_SVE) != 0;
	has_sve2 = has_sve && (cap2 & HWCAP2_SVE2) && (cap2 & HWCAP2_SVEI8MM);
	const struct big_file *f = big_from_kernel();
	if (!f) die("this version has no big model, or this CPU cannot run it");

	int fd = open_tcp();
	if (fd < 0 || do_bind(fd, (uint16_t)port) != port || do_listen(fd) < 0)
		die("cannot use this port");
	big_open(f, ROOM);
	if (!big_helpers(cpus_online())) die("cannot start the helpers");
	printf("modeld: listening on TCP port %d. Ctrl-C ends it.\n", port);
	fflush(stdout);
	for (;;) {
		client = do_accept(fd);
		if (client < 0) continue;
		at = have = 0;		/* nothing of the one before */
		serve();
		do_close(client);
	}
}
