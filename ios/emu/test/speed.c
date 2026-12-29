/*
 * ios/emu/test/speed.c -- how fast is an emulator?  (make emu-speed)
 *
 * Small programs like those that kappara runs, without an operating system.  The
 * number in brackets is their result: it has to be the same everywhere.
 */

#include <arm_neon.h>
#include <stddef.h>
#include <stdint.h>

__asm__ (
"	.section .text.start, \"ax\"\n"
"	.global _start\n"
"_start:	ldr	x0, =stack_top\n"
"	mov	sp, x0\n"
"	mov	x0, #(3 << 20)\n"
"	msr	cpacr_el1, x0\n"
"	isb\n"
"	bl	main\n"
"	ldr	x0, =0x84000008\n"		/* PSCI: switch off */
"	hvc	#0\n"
"1:	b	1b\n"
"	.bss\n"
"	.balign	16\n"
"	.space	65536\n"
"stack_top:\n"
"	.text\n"
);

static void putch(char c) { *(volatile uint32_t *)0x09000000 = (uint32_t)c; }
static void putstr(const char *s) { while (*s) putch(*s++); }
static void putnum(uint64_t v)
{
	char b[24];
	int n = 0;
	do b[n++] = (char)('0' + v % 10); while (v /= 10);
	while (n) putch(b[--n]);
}
static uint64_t microseconds(void)
{
	uint64_t t, hz;
	__asm__ volatile ("isb; mrs %0, cntvct_el0; mrs %1, cntfrq_el0" : "=r"(t), "=r"(hz));
	return t * 1000 / (hz / 1000);
}

static uint32_t words[4096];
static float fa[4096], fb[4096];
static int8_t ba[4096], bb[4096];

static uint32_t next(uint32_t *s)
{
	*s ^= *s << 13;
	*s ^= *s >> 17;
	*s ^= *s << 5;
	return *s;
}

static void sort(uint32_t *v, int n)
{
	if (n < 2) return;
	uint32_t p = v[n / 2];
	int i = 0, j = n - 1;
	while (i <= j) {
		while (v[i] < p) i++;
		while (v[j] > p) j--;
		if (i <= j) { uint32_t t = v[i]; v[i++] = v[j]; v[j--] = t; }
	}
	sort(v, j + 1);
	sort(v + i, n - i);
}

static uint32_t crc(const uint8_t *p, int n)
{
	uint32_t c = ~0u;
	while (n--) {
		c ^= *p++;
		for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xedb88320 & -(c & 1));
	}
	return ~c;
}

static int count_words(const char *s)
{
	int n = 0, in = 0;
	for (; *s; s++) {
		int letter = (*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z');
		n += letter && !in;
		in = letter;
	}
	return n;
}

#define MEASURE(name, ...) do { \
	uint64_t r = 0, t = microseconds(); \
	__VA_ARGS__ \
	t = microseconds() - t; \
	putstr(name); putnum(t / 1000); putstr(" ms  ("); putnum(r); putstr(")\r\n"); \
} while (0)

int main(void)
{
	uint32_t s = 1;
	MEASURE("sorting         ", for (int k = 0; k < 240; k++) {
		for (int i = 0; i < 4096; i++) words[i] = next(&s);
		sort(words, 4096);
		r += words[100];
	});
	MEASURE("checksum        ", for (int k = 0; k < 240; k++) r += crc((uint8_t *)words, 16384););
	MEASURE("text            ", for (int k = 0; k < 80000; k++)
		r += (uint64_t)count_words("The quick brown fox jumps over the lazy dog, "
		                           "and then some more words follow here."););
	for (int i = 0; i < 4096; i++) {
		fa[i] = (float)i * .5f;
		fb[i] = 1.f / (float)(i + 1);
		ba[i] = (int8_t)i;
		bb[i] = (int8_t)(i * 7);
	}
	MEASURE("floating point  ", for (int k = 0; k < 6000; k++) {
		float x = 0;
		for (int i = 0; i < 4096; i++) x += fa[i] * fb[i];
		r += (uint64_t)x;
	});
	MEASURE("vectors         ", for (int k = 0; k < 24000; k++) {
		int32x4_t x = vdupq_n_s32(0);
		for (int i = 0; i < 4096; i += 16) {
			int8x16_t p = vld1q_s8(ba + i), q = vld1q_s8(bb + i);
			x = vpadalq_s16(x, vmull_s8(vget_low_s8(p), vget_low_s8(q)));
			x = vpadalq_s16(x, vmull_high_s8(p, q));
		}
		r += (uint64_t)vaddvq_s32(x);
	});
	return 0;
}
