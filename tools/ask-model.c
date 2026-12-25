/*
 * tools/ask-model.c -- run cmd/bigmodel.h on the machine that builds kappara
 *
 *     ask-model MODEL [SYSTEM]     one question per line on stdin, \n in it is a new line
 *     ask-model -p MODEL           read cmd/rules.h ahead and add that to the file
 *     ask-model -c MODEL           how fast is this machine, and does it compute the same
 *                                  as others?  (make model-check)
 *
 * It gives exactly the same numbers as in kappara.
 */
#include <fcntl.h>
#include <pthread.h>
#include <stddef.h>
#include "../cmd/bigmodel.h"
#include "../cmd/rules.h"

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

/* Put what big_ahead() wants at the end of the file, in place of what was there. */
static void read_ahead(const char *path)
{
	const char *const rules[] = { use_rules, how_rules };
	struct big_file head = *big;
	FILE *f = fopen(path, "r+b");
	size_t at = head.ahead ? (size_t)head.ahead * 4096 : (head.size + 4095) & ~4095ul;
	if (!f || fseek(f, (long)at, SEEK_SET)) die("cannot write the model");
	head.ahead = (uint32_t)(at / 4096);
	for (int i = 0; i < 2; i++) {
		int token[ROOM + 1], n = big_ask(rules[i], 0, token + 1, ROOM);
		size_t first = (4 * ((size_t)n + 1) + 255) & ~255ul, bytes = big_ahead_bytes(n);
		char *kept = calloc(1, bytes);
		read_all(token + 1, 0, n);
		big_ahead_copy(kept, n, 1);
		token[0] = n;
		fwrite(token, 1, first, f);
		fwrite(kept, 1, bytes, f);
		free(kept);
		printf("read %d tokens ahead\n", n);
	}
	static const char end[4096];
	fwrite(end, 1, 4096 - (size_t)ftell(f) % 4096, f);
	head.size = (uint64_t)ftell(f);
	head.shape_sum = crc32(&head.dim, sizeof(head) - offsetof(struct big_file, dim));
	head.sum = crc32(&head, offsetof(struct big_file, sum));
	fseek(f, 0, SEEK_SET);
	fwrite(&head, 1, sizeof(head), f);
	if (fflush(f) || ftruncate(fileno(f), (long)head.size) || fclose(f))
		die("cannot write the model");
}

/* The checksum is over all scores after each of 133 tokens: any bit that differs shows. */
static void check(void)
{
	int token[ROOM], n = big_encode(use_rules, token, 0, ROOM);
	n = big_encode(how_rules, token, n, ROOM);
	while (n < 128) { token[n] = token[n - 40]; n++; }

	long start = big_ms();
	read_all(token, 0, 128);
	long read = big_ms();
	for (int i = 0; i < 32; i++) {
		int next = big_next();
		big_read(&next, 1, 128 + i);
	}
	long end = big_ms();
	printf("read %.1f tokens/s, wrote %.1f tokens/s\n",
	       128e3 / (double)(read - start), 32e3 / (double)(end - read));

	uint32_t sum = 0;
	for (int at = 0; at < 133; ) {
		int k = at < 128 ? BIG_BATCH : 1;
		big_read(token + at % 128, k, at);
		for (int t = 0; t < k; t++, at++) {
			big_after(t);
			sum = sum * 31 + crc32(big_logits, big->vocab * sizeof(float));
		}
	}
	printf("checksum %08x\n", sum);
}

int main(int argc, char **argv)
{
	char line[8192], text[8192];
	int token[ROOM], quiet = getenv("TOKENS") == 0, ahead = argc > 2 && !strcmp(argv[1], "-p"),
	    checks = argc > 2 && !strcmp(argv[1], "-c");
	long size;
	pthread_t t;
	if (argc < 2) die("usage: ask-model [-p | -c] MODEL [SYSTEM]");
	big_open(map_file(argv[1 + (ahead || checks)], &size), ROOM);
	if (pipe(big_pipe)) die("no pipe");
	for (int i = 0; i < BIG_WORKERS; i++) pthread_create(&t, 0, worker, 0);
	if (ahead) {
		read_ahead(argv[2]);
		return 0;
	}
	if (checks) {
		check();
		return 0;
	}

	while (fgets(line, sizeof(line), stdin)) {
		int len = 0;
		for (char *s = line; *s && *s != '\n'; s++)
			text[len++] = s[0] == '\\' && s[1] == 'n' ? (s++, '\n') : *s;
		text[len] = 0;
		int n = big_ask(argc > 2 ? argv[2] : "You are a helpful AI assistant named SmolLM,"
		                " trained by Hugging Face", text, token, ROOM);
		if (!quiet) for (int i = 0; i < n; i++) printf("%d%c", token[i], i + 1 < n ? ' ' : '\n');
		long start = big_ms();
		int at = big_ahead(token, n), next, wrote = 0;
		read_all(token, at, n);
		long read = big_ms();
		fprintf(stderr, "read %d in %ld ms, ", n - at, read - start);
		for (at = n; (next = big_next()) != TOK_END && wrote < 60; wrote++) {
			const char *p = big_text + big_text_at[next];
			for (uint32_t i = big_text_at[next]; i < big_text_at[next + 1]; i++, p++)
				putchar(*p == '\n' ? ' ' : *p);
			big_read(&next, 1, at++);
		}
		printf("\n");
		fprintf(stderr, "wrote %d in %ld ms\n", wrote, big_ms() - read);
		fflush(stdout);
	}
	return 0;
}
