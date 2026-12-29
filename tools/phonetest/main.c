/*
 * tools/phonetest/main.c -- what can this phone give a virtual machine?
 *
 * Not a part of kappara: a machine of its own, which prints how fast the inner
 * loops of a language model run on 1, 2 and 4 CPUs, and then uses more and
 * more memory until iOS ends the app or all of it is used.  See docs/PHONE.md.
 *
 * It runs at the level it was entered at, without an MMU.
 */
#include <stdint.h>

#define RAM		0x40000000UL
#define WEIGHTS		0x41000000UL	/* PASS bytes for each CPU */
#define PASS		(16UL << 20)
#define MB		(1UL << 20)
#define FROM		256UL		/* MB; what is below is in use */
#define STEP		128UL

void pass_8bit(const void *weights, unsigned long bytes);
void pass_4bit(const void *weights, unsigned long bytes);
void pass_matrix(const void *weights, unsigned long bytes);
unsigned long matrix(const int8_t *a, const int8_t *b, int32_t *out);
void fill(void *at, unsigned long bytes, unsigned long seed);
void cpu_entry(void);

static void put(const char *s)
{
	for (; *s; s++) {
		if (*s == '\n') *(volatile uint32_t *)0x09000000UL = '\r';
		*(volatile uint32_t *)0x09000000UL = (uint32_t)*s;
	}
}

static void num(unsigned long n, int width)
{
	char t[24];
	int i = 23;
	t[i] = 0;
	do t[--i] = (char)('0' + n % 10); while (n /= 10);
	while (23 - i < width) t[--i] = ' ';
	put(t + i);
}

static uint64_t now(void)	/* milliseconds */
{
	uint64_t t, f;
	__asm__ volatile ("isb; mrs %0, cntvct_el0; mrs %1, cntfrq_el0"
			  : "=r"(t), "=r"(f));
	return t / (f / 1000);
}

static long psci(uint64_t call, uint64_t a, uint64_t b, uint64_t c)
{
	register uint64_t x0 __asm__("x0") = call;
	register uint64_t x1 __asm__("x1") = a;
	register uint64_t x2 __asm__("x2") = b;
	register uint64_t x3 __asm__("x3") = c;
	uint64_t el;
	__asm__ volatile ("mrs %0, CurrentEL" : "=r"(el));
	if (el == 2 << 2)
		__asm__ volatile ("smc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3)
				  :: "memory");
	else
		__asm__ volatile ("hvc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3)
				  :: "memory");
	return (long)x0;
}

/* ---- Speed ---------------------------------------------------------- */

static void (*volatile job)(const void *, unsigned long);
static volatile uint64_t until;
static volatile unsigned long passes[4];
static volatile int done[4];

static void work(unsigned long cpu)
{
	unsigned long n = 0;
	do job((const void *)(WEIGHTS + cpu * PASS), PASS), n++; while (now() < until);
	passes[cpu] = n;
	__asm__ volatile ("dmb ish");
	done[cpu] = 1;
}

void other_cpu(unsigned long cpu)
{
	work(cpu);
	psci(0x84000002, 0, 0, 0);	/* CPU_OFF */
	for (;;) __asm__ volatile ("wfi");
}

/* Millions of weights per second. */
static unsigned long speed(void (*what)(const void *, unsigned long),
			   unsigned long per_byte, int cpus)
{
	uint64_t start = now();
	job = what;
	until = start + 1500;
	for (int i = 0; i < 4; i++) done[i] = i >= cpus;
	for (int i = 1; i < cpus; i++) {
		long r;			/* -4: it is still switching off */
		while ((r = psci(0xC4000003, (uint64_t)i, (uint64_t)cpu_entry,
				 (uint64_t)i)) == -4 && now() < until) ;
		if (r) return 0;
	}
	work(0);
	unsigned long n = 0;
	for (int i = 0; i < cpus; i++) {
		while (!done[i]) ;
		n += passes[i];
	}
	return n * PASS * per_byte / 1000 / (now() - start);
}

static void speeds(const char *name, void (*what)(const void *, unsigned long),
		   unsigned long per_byte)
{
	put(name);
	for (int cpus = 1; cpus <= 4; cpus *= 2) num(speed(what, per_byte, cpus), 7);
	put("\n");
}

/* Does the emulator compute SMOPA correctly with vectors of 16 * (len + 1) bytes? */
static int matrix_ok(uint64_t len)
{
	uint64_t el;
	__asm__ volatile ("mrs %0, CurrentEL" : "=r"(el));
	if (el == 2 << 2) __asm__ volatile ("msr S3_4_C1_C2_6, %0; isb" :: "r"(len));
	else __asm__ volatile ("msr S3_0_C1_C2_6, %0; isb" :: "r"(len));
	static int8_t a[256] __attribute__((aligned(256)));
	static int8_t b[256] __attribute__((aligned(256)));
	static int32_t out[64 * 64] __attribute__((aligned(256)));
	for (int i = 0; i < 256; i++) {
		a[i] = (int8_t)(i * 73 + 11);
		b[i] = (int8_t)(i * 151 + 5);
	}
	int n = (int)matrix(a, b, out);
	for (int r = 0; r < n; r++)
		for (int c = 0; c < n; c++) {
			int32_t want = 0;
			for (int k = 0; k < 4; k++) want += a[4 * r + k] * b[4 * c + k];
			if (out[r * n + c] != want) return 0;
		}
	return 1;
}

/* ---- Memory --------------------------------------------------------- */

static void memory(void)
{
	unsigned long mb;
	put("\nMemory in use. If the app closes, the last number counts.\n");
	for (mb = FROM; mb < TEST_MB; mb += STEP) {
		fill((void *)(RAM + mb * MB), STEP * MB, mb);
		for (unsigned long p = 0; p < STEP * MB; p += 4096)
			*(volatile uint64_t *)(RAM + mb * MB + p) = mb * MB + p;
		num(mb + STEP, 6);
		put((mb - FROM) / STEP % 8 == 7 ? " MB\n" : "");
		for (uint64_t t = now() + 700; now() < t; ) ;
	}
	put("\nIs it all still there? ");
	for (unsigned long p = FROM * MB; p < mb * MB; p += 4096)
		if (*(volatile uint64_t *)(RAM + p) != p) {
			put("NO\n");
			return;
		}
	put("yes\n");
}

void main(void)
{
	put("\nkappara phone test. It takes about a minute.\n"
	    "Watch the numbers, please, and take a screenshot at the end.\n\n"
	    "Million weights per second, on   1      2      4 CPUs\n");
	fill((void *)WEIGHTS, 4 * PASS, 1);
	speeds("  8-bit, writing the answer", pass_8bit, 1);
	speeds("  4-bit, writing the answer", pass_4bit, 2);
	speeds("  8-bit, reading the text  ", pass_matrix, 64);
	put("  matrix instruction:");
	for (uint64_t len = 1; len < 16; len = 2 * len + 1) {
		num(128 * (len + 1), 5);
		put(matrix_ok(len) ? " ok" : " WRONG");
	}
	put("\n");
	memory();
	put("\nDone. Please send me a screenshot of this.\n");
	for (;;) __asm__ volatile ("wfi");
}
