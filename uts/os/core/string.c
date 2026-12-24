/*
 * uts/os/core/string.c -- kmemset, kmemcpy and friends
 * ================================================
 *
 * kmemset and kmemcpy work 8 bytes at a time when everything is aligned,
 * which page zeroing and page copies always are, and by the byte otherwise.
 *
 * Why exist separately at all?  Because freestanding C doesn't give us
 * a memset/memcpy, and some compiler optimisations (loop-to-memset
 * pattern rewrites) actually expect to *find* one and emit a call to
 * "memset".  We provide our own with k* names so we control the
 * implementation; if the compiler ever inserts a real memset call we
 * can `__attribute__((alias("kmemset")))` here in one place.
 */

#include <stdint.h>

#include "kappara/core/string.h"

typedef uint64_t __attribute__((may_alias)) word_t;

void *kmemset(void *dst, int c, size_t n)
{
	unsigned char *d = dst;
	unsigned char v = (unsigned char)c;
	if (((uintptr_t)d & 7) == 0) {
		uint64_t v8 = v * 0x0101010101010101UL;
		for (; n >= 8; n -= 8, d += 8)
			*(word_t *)d = v8;
	}
	while (n--)
		*d++ = v;
	return dst;
}

/* GCC emits calls to memset for large struct {0} initializers even
 * under -ffreestanding.  Alias to kmemset so the linker resolves them
 * to our impl. */
void *memset(void *dst, int c, size_t n) __attribute__((alias("kmemset")));
void *memcpy(void *dst, const void *src, size_t n) __attribute__((alias("kmemcpy")));

void *kmemcpy(void *dst, const void *src, size_t n)
{
	unsigned char *d = dst;
	const unsigned char *s = src;
	if ((((uintptr_t)d | (uintptr_t)s) & 7) == 0) {
		for (; n >= 8; n -= 8, d += 8, s += 8)
			*(word_t *)d = *(const word_t *)s;
	}
	while (n--)
		*d++ = *s++;
	return dst;
}

int kmemcmp(const void *a, const void *b, size_t n)
{
	const unsigned char *p = a;
	const unsigned char *q = b;
	while (n--) {
		if (*p != *q) return (int)*p - (int)*q;
		p++; q++;
	}
	return 0;
}

int kstrcmp(const char *a, const char *b)
{
	while (*a && *a == *b) { a++; b++; }
	return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

size_t kstrlen(const char *s)
{
	size_t n = 0;
	while (s[n])
		n++;
	return n;
}
