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

int main(void)
{
	enum { COLS = 1024 };
	static uint8_t w[COLS * 136];
	static int8_t  in[COLS / 64 * 76 * BIG_BATCH], keys[64 * 256], query[64], hi[64], lo[64];
	static int32_t sum[BIG_BATCH][256];
	static float   scale[256], out[256];

	big_in = in;
	for (int round = 0; round < 20; round++) {
		for (size_t i = 0; i < sizeof(w); i++) w[i] = (uint8_t)rnd();
		for (size_t i = 0; i < sizeof(keys); i++) keys[i] = (int8_t)((int)(rnd() % 255) - 127);
		for (int i = 0; i < 64; i++) {
			query[i] = (int8_t)((int)(rnd() % 255) - 127);
			hi[i] = (int8_t)((int)(rnd() % 256) - 128);
			lo[i] = (int8_t)(rnd() % 128);
		}
		for (int i = 0; i < 256; i++) scale[i] = (float)rnd() * 1e-12f;
		for (big_n = 1; big_n <= BIG_BATCH; big_n += BIG_BATCH - 1) {
			int8_t *to = in;
			for (int c = 0; c < COLS; c += 64) {
				for (int g = 0; g < 2; g++, to += 36 * big_n)
					for (int t = 0; t < big_n; t++) {
						int all = 0;
						for (int i = 0; i < 32; i++) {
							int x = round ? (int)(rnd() % 255) - 127 : 127;
							to[4 * big_n + 16 * (i / 16 * big_n + t) + i % 16] = (int8_t)x;
							all += x;
						}
						((int32_t *)to)[t] = -8 * all;
					}
				for (int t = 0; t < big_n; t++, to += 4) *(int32_t *)to = (int32_t)(rnd() >> 1);
			}
			big_rows(sum, w, COLS);
			printf("rows of %d  %016llx\n", big_n,
			       (unsigned long long)hash(sum, (size_t)big_n * sizeof(*sum)));
		}
		big_floats(out, sum[3], scale, 0.37f);
		printf("floats     %016llx\n", (unsigned long long)hash(out, sizeof(out)));
		big_match(sum[0], keys, query);
		printf("match      %016llx\n", (unsigned long long)hash(sum[0], 256));
		big_mix(sum[0], keys, hi, lo, 64);
		printf("mix        %016llx\n", (unsigned long long)hash(sum[0], 256));
	}
	return 0;
}
