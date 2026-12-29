/*
 * tools/serve-model.c -- modeld on the machine that builds kappara
 *
 *     serve-model MODEL [PORT]
 *
 * The same cmd/completions.h and cmd/bigmodel.h, for whole benchmarks: this machine is
 * faster.  A sample that is also scored in kappara shows that both agree.
 */
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stddef.h>
#include <sys/socket.h>
#include "../cmd/completions.h"

static int client;

static int net_get(char *buf, int size) { return (int)read(client, buf, (size_t)size); }

static int net_put(const char *s, int len)
{
	while (len > 0) {
		ssize_t n = write(client, s, (size_t)len);
		if (n <= 0) return -1;
		s += n;
		len -= (int)n;
	}
	return 0;
}

static void *worker(void *arg) { big_worker(); return arg; }

int main(int argc, char **argv)
{
	long size;
	pthread_t t;
	int on = 1, port = argc > 2 ? atoi(argv[2]) : 8080, fd = socket(AF_INET, SOCK_STREAM, 0);
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port),
	                         .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
	if (argc < 2) die("usage: serve-model MODEL [PORT]");
	signal(SIGPIPE, SIG_IGN);
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
	if (bind(fd, (struct sockaddr *)&a, sizeof(a)) || listen(fd, 8)) die("cannot use this port");
	big_open(map_file(argv[1], &size), ROOM);
	if (pipe(big_pipe)) die("no pipe");
	for (int i = 0; i < BIG_WORKERS; i++) pthread_create(&t, 0, worker, 0);
	printf("listening on 127.0.0.1:%d\n", port);
	fflush(stdout);
	while ((client = accept(fd, 0, 0)) >= 0) {
		serve();
		close(client);
	}
	return 1;
}
