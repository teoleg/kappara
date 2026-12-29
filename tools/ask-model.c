/*
 * tools/ask-model.c -- run cmd/bigmodel.h on the machine that builds kappara
 *
 *     ask-model MODEL [SYSTEM]     one question per line on stdin, \n in it is a new line
 *     ask-model -c MODEL           how fast is this machine, and does it compute the same
 *                                  as others?  (make model-check)
 *
 * It gives exactly the same numbers as in kappara.
 */
#include <fcntl.h>
#include <pthread.h>
#include <stddef.h>
#include "../cmd/bigmodel.h"

#define ROOM 2048

static void *worker(void *arg) { big_worker(); return arg; }

static void read_all(const int *token, int at, int n)
{
	while (at < n) {
		int k = n - at >= BIG_BATCH ? BIG_BATCH : 1;
		big_read(token + at, k, at);
		at += k;
	}
}

static uint32_t crc32(const void *data, size_t n)
{
	const uint8_t *p = data;
	uint32_t c = ~0u;
	while (n--) {
		c ^= *p++;
		for (int i = 0; i < 8; i++) c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0);
	}
	return ~c;
}

/* The checksum is over all scores after some tokens: any bit that differs shows. */
static void check(void)
{
	static int token[ROOM];
	int n = big_ask("You answer questions about the computer system kappara.",
	                "How do I see which programs are running, and how much memory is left?", token, ROOM);
	while (n < 128) { token[n] = token[n - 24]; n++; }

	long start = big_ms();
	read_all(token, 0, 128);
	long read = big_ms();
	for (int i = 0; i < 16; i++) {
		int next = big_next();
		big_read(&next, 1, 128 + i);
	}
	long end = big_ms();
	printf("read %.1f tokens/s, wrote %.1f tokens/s\n",
	       128e3 / (double)(read - start), 16e3 / (double)(end - read));

	uint32_t sum = 0;
	for (int at = 0; at < 133; ) {
		int k = at < 128 ? BIG_BATCH : 1;
		big_read(token + at % 128, k, at);
		for (int t = 0; t < k; t++, at++) {
			if (at % 16 && at < 128) continue;	/* the layers after cost the most */
			big_after(t);
			sum = sum * 31 + crc32(big_logits, big->vocab * sizeof(float));
		}
	}
	printf("checksum %08x\n", sum);
}

int main(int argc, char **argv)
{
	static char line[16384], text[16384];
	static int token[ROOM];
	int quiet = getenv("TOKENS") == 0, checks = argc > 2 && !strcmp(argv[1], "-c");
	int most = getenv("MOST") ? atoi(getenv("MOST")) : 170;
	int cpus = getenv("CPUS") ? atoi(getenv("CPUS")) : BIG_WORKERS + 1;
	long size;
	pthread_t t;
	if (argc < 2) die("usage: ask-model [-c] MODEL [SYSTEM]");
	big_open(map_file(argv[1 + checks], &size), ROOM);
	if (!big_can_run()) die("this CPU cannot run the model");
	if (pipe(big_pipe)) die("no pipe");
	for (int i = 1; i < cpus; i++) pthread_create(&t, 0, worker, 0);
	if (checks) {
		check();
		return 0;
	}

	while (fgets(line, sizeof(line), stdin)) {
		int len = 0;
		for (char *s = line; *s && *s != '\n'; s++)
			text[len++] = s[0] == '\\' && s[1] == 'n' ? (s++, '\n') : *s;
		text[len] = 0;
		int n = big_ask(argc > 2 ? argv[2] : "You are a helpful assistant.", text, token, ROOM - most);
		if (!quiet) for (int i = 0; i < n; i++) printf("%d%c", token[i], i + 1 < n ? ' ' : '\n');
		long start = big_ms();
		int next, wrote = 0;
		read_all(token, 0, n);
		long read = big_ms();
		fprintf(stderr, "read %d in %ld ms, ", n, read - start);
		for (int at = n; !big_ends(next = big_next()) && wrote < most; wrote++) {
			const char *p = big_text + big_text_at[next];
			for (uint32_t i = big_text_at[next]; i < big_text_at[next + 1]; i++, p++)
				putchar(*p == '\n' ? ' ' : *p);
			fflush(stdout);
			big_read(&next, 1, at++);
		}
		printf("\n");
		fprintf(stderr, "wrote %d in %ld ms\n", wrote, big_ms() - read);
		fflush(stdout);
	}
	return 0;
}
