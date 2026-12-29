/*
 * tools/test-loops.c -- the loops of cmd/bigmodel.h with random numbers
 *
 * Prints a checksum of the results of each.  It is built once as usual and once with
 * -DBIG_PLAIN, and both must print the same (make check-loops).
 */
#include <fcntl.h>
#include <stddef.h>
#include "../cmd/bigmodel.h"

static uint32_t seed = 1;

static uint32_t rnd(void)
{
	seed ^= seed << 13;
	seed ^= seed >> 17;
	seed ^= seed << 5;
	return seed;
}

static uint64_t hash(const void *p, size_t n)
{
	const uint8_t *b = p;
	uint64_t h = 14695981039346656037ull;
	while (n--) h = (h ^ *b++) * 1099511628211ull;
	return h;
}

static int8_t byte(void) { return (int8_t)((int)(rnd() % 255) - 127); }

int main(void)
{
	/* Classes of 5, 1, 2 and 9 times 16 columns, with doublings between them. */
	static struct big_mul m = { .rows4 = 256, .cols = 272, .inputs = 272, .runs = 4,
	                            .run = { { 5, 3 }, { 1, 1 }, { 2, 2 }, { 9, 0 } } };
	enum { HEAD = BIG_HEAD_MAX, SEEN = 200 };
	static uint8_t w[272 * 128];
	static int8_t  keys[64 * HEAD], values[SEEN * HEAD], query[HEAD], hi[SEEN], lo[SEEN];
	static int32_t sum[BIG_BATCH][256] __attribute__((aligned(64)));
	static int32_t a[HEAD] __attribute__((aligned(64))), b[HEAD] __attribute__((aligned(64)));

#ifdef HAS_SVE_CODE
	has_sve2 = 1;
	if (!big_can_run()) { puts("this CPU has no vectors of 2048 bits"); return 1; }
#endif
	for (int t = 0; t < BIG_BATCH; t++) {
		big_in[t] = need(512);
#ifdef HAS_SVE_CODE
		big_wide[t] = need(8 * 512);
#endif
	}
	for (int round = 0; round < 20; round++) {
		for (size_t i = 0; i < sizeof(w); i++) w[i] = (uint8_t)rnd();
		for (size_t i = 0; i < sizeof(keys); i++) keys[i] = byte();
		for (size_t i = 0; i < sizeof(values); i++) values[i] = byte();
		for (int i = 0; i < HEAD; i++) query[i] = round ? byte() : 127;
		for (int i = 0; i < SEEN; i++) {
			hi[i] = (int8_t)(round ? rnd() % 128 : 127);
			lo[i] = (int8_t)(rnd() % 128);
		}
		for (big_nt = 1; big_nt <= BIG_BATCH; big_nt++) {
			for (int t = 0; t < big_nt; t++)
				for (int i = 0; i < 272; i++) big_in[t][i] = round ? byte() : 127;
			big_widen(272);
			big_rows(sum, w, &m);
			printf("rows of %d  %016llx\n", big_nt,
			       (unsigned long long)hash(sum, (size_t)big_nt * sizeof(*sum)));
		}
		for (int hd = HEAD / 2; hd <= HEAD; hd *= 2) {
			big_match(sum[0], keys, query, hd);
			printf("match %d  %016llx\n", hd, (unsigned long long)hash(sum[0], 256));
			for (int n = 4; n <= SEEN / (hd / 128); n += 92) {
				big_mix(a, b, values, hi, lo, n, hd);
				printf("mix %d %d  %016llx %016llx\n", hd, n,
				       (unsigned long long)hash(a, (size_t)hd * 4),
				       (unsigned long long)hash(b, (size_t)hd * 4));
			}
		}
	}
	return 0;
}
