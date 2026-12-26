/*
 * ios/emu/cpu.c -- decode instructions and run them
 *
 * emu.h explains the idea.  Every function below runs one op and then jumps to
 * the next one with a tail call.  `s` is the CPU and `o` the op, always in the
 * same two registers of the host.
 *
 * Nothing unusual happens inside an op.  Exceptions, interrupts, flushes and code
 * that is not in the TLB all set s->pc and return to cpu_run, which goes on
 * from there.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "emu.h"

#if defined(__has_attribute)
#if __has_attribute(musttail)
#define TAIL __attribute__((musttail)) return
#endif
#endif
#ifndef TAIL
#error "needs a compiler with musttail (clang)"
#endif

#define OP(name)	static void name(struct cpu *s, const struct op *o)
#define SLOW_OP(name)	static __attribute__((noinline, cold)) void name(struct cpu *s, const struct op *o)
#define RUN(op_)	do { const struct op *n_ = (op_); TAIL n_->fn(s, n_); } while (0)
#define NEXT		RUN(o + 1)

#define A	(s->x[o->a])
#define B	(s->x[o->b])
#define C	(s->x[o->c])
#define D	(s->x[o->d])
#define IMM	((int64_t)o->imm)
#define VA	(s->v[o->a])
#define VB	(s->v[o->b])
#define VC	(s->v[o->c])
#define VD	(s->v[o->d])

/* An op has 16 bytes and an instruction 4. */
#define HERE		(s->page_va + (((const char *)o - (const char *)s->page) >> 2))
_Static_assert(sizeof(struct op) == 16 && offsetof(struct page, ops) == 0, "HERE");

#define ATTENTION	unlikely(__atomic_load_n(&s->attention, __ATOMIC_RELAXED))

#define JUMP(target) do { \
	uint64_t t_ = (target); \
	struct itlbe *e_ = &s->itlb[t_ / PAGE % ITLB_SIZE]; \
	if (unlikely(e_->tag != (t_ & ~0xffcUL)) || ATTENTION) { s->pc = t_; return; } \
	s->page_va = e_->tag; \
	s->page    = e_->page; \
	RUN(&e_->page->ops[t_ / 4 % 1024]); \
} while (0)

static void undefined(struct cpu *s, uint32_t w)
{
	if (machine.verbose)
		fprintf(stderr, "\r\nemulator: unknown instruction %08x at 0x%lx, EL%u\r\n",
			w, (unsigned long)s->pc, s->el);
	raise_sync(s, ESR(0, 0), 0, s->pc);
}

SLOW_OP(op_undefined)
{
	s->pc = HERE;
	undefined(s, (uint32_t)o->imm);
}

SLOW_OP(fp_trap)
{
	s->pc = HERE;
	raise_sync(s, ESR(0x07, 0x1e00000), 0, s->pc);
}
#define FP	do { if (unlikely(!s->fp_ok)) TAIL fp_trap(s, o); } while (0)

/* ---- flags --------------------------------------------------------- */

static inline uint64_t top32(uint64_t v) { return v << 32; }

static inline uint64_t sub64(struct cpu *s, uint64_t a, uint64_t b)
{
	uint64_t r = a - b;
	s->nf = s->zf = r;
	s->cf = a >= b;
	s->vf = (a ^ b) & (a ^ r);
	return r;
}
static inline uint64_t add64(struct cpu *s, uint64_t a, uint64_t b)
{
	uint64_t r = a + b;
	s->nf = s->zf = r;
	s->cf = r < a;
	s->vf = ~(a ^ b) & (a ^ r);
	return r;
}
static inline uint64_t sub32(struct cpu *s, uint32_t a, uint32_t b)
{
	uint32_t r = a - b;
	s->nf = top32(r);
	s->zf = r;
	s->cf = a >= b;
	s->vf = top32((a ^ b) & (a ^ r));
	return r;
}
static inline uint64_t add32(struct cpu *s, uint32_t a, uint32_t b)
{
	uint32_t r = a + b;
	s->nf = top32(r);
	s->zf = r;
	s->cf = r < a;
	s->vf = top32(~(a ^ b) & (a ^ r));
	return r;
}
static inline uint64_t adc64(struct cpu *s, uint64_t a, uint64_t b)
{
	uint64_t r = a + b + s->cf;
	s->cf = s->cf ? r <= a : r < a;
	s->nf = s->zf = r;
	s->vf = ~(a ^ b) & (a ^ r);
	return r;
}
static inline uint64_t adc32(struct cpu *s, uint32_t a, uint32_t b)
{
	uint32_t r = a + b + (uint32_t)s->cf;
	s->cf = s->cf ? r <= a : r < a;
	s->nf = top32(r);
	s->zf = r;
	s->vf = top32(~(a ^ b) & (a ^ r));
	return r;
}
static inline uint64_t logic64(struct cpu *s, uint64_t r)
{
	s->nf = s->zf = r;
	s->cf = s->vf = 0;
	return r;
}
static inline uint64_t logic32(struct cpu *s, uint32_t r)
{
	s->nf = top32(r);
	s->zf = r;
	s->cf = s->vf = 0;
	return r;
}

#define COND_eq	(s->zf == 0)
#define COND_ne	(s->zf != 0)
#define COND_cs	(s->cf != 0)
#define COND_cc	(s->cf == 0)
#define COND_mi	((int64_t)s->nf < 0)
#define COND_pl	((int64_t)s->nf >= 0)
#define COND_vs	((int64_t)s->vf < 0)
#define COND_vc	((int64_t)s->vf >= 0)
#define COND_hi	(s->cf && s->zf)
#define COND_ls	(!s->cf || !s->zf)
#define COND_ge	((int64_t)(s->nf ^ s->vf) >= 0)
#define COND_lt	((int64_t)(s->nf ^ s->vf) < 0)
#define COND_gt	(s->zf && COND_ge)
#define COND_le	(!s->zf || COND_lt)
#define COND_al	1
/* In the order of the encoding.  "Never" (15) means always, too. */
#define CONDS(X) X(eq) X(ne) X(cs) X(cc) X(mi) X(pl) X(vs) X(vc) \
	X(hi) X(ls) X(ge) X(lt) X(gt) X(le) X(al)
#define TABLE(prefix)	{ prefix##eq, prefix##ne, prefix##cs, prefix##cc, \
	prefix##mi, prefix##pl, prefix##vs, prefix##vc, prefix##hi, prefix##ls, \
	prefix##ge, prefix##lt, prefix##gt, prefix##le, prefix##al, prefix##al }

static bool holds(const struct cpu *s, unsigned cond)
{
	switch (cond) {
#define X(name) case CC_##name: return COND_##name;
	enum { CC_eq, CC_ne, CC_cs, CC_cc, CC_mi, CC_pl, CC_vs, CC_vc,
	       CC_hi, CC_ls, CC_ge, CC_lt, CC_gt, CC_le, CC_al };
	CONDS(X)
#undef X
	}
	return true;
}

/* ---- arithmetic ---------------------------------------------------- */

#define ALU(name, value)	OP(name) { A = (value); NEXT; }
#define ALU32(name, value)	OP(name) { A = (uint32_t)(value); NEXT; }

ALU(op_adrp,   s->page_va + (uint64_t)(IMM * 4096))
ALU(op_adr,    s->page_va + (uint64_t)IMM)
ALU(op_addi,   B + (uint64_t)IMM)		/* also sub, with -imm */
ALU32(op_addi32, B + (uint64_t)IMM)
ALU(op_addsi,  add64(s, B, (uint64_t)IMM))
ALU(op_addsi32, add32(s, (uint32_t)B, (uint32_t)IMM))
ALU(op_subsi,  sub64(s, B, (uint64_t)IMM))
ALU(op_subsi32, sub32(s, (uint32_t)B, (uint32_t)IMM))
ALU(op_movi,   (uint64_t)(uint32_t)o->imm << o->b)
ALU(op_movni,  ~((uint64_t)(uint32_t)o->imm << o->b))
ALU32(op_movni32, ~((uint32_t)o->imm << o->b))
OP(op_movk) { A = (A & ~(0xffffUL << o->b)) | (uint64_t)(uint32_t)o->imm << o->b; NEXT; }
OP(op_movk32) { A = (uint32_t)((A & ~(0xffffUL << o->b)) | (uint64_t)(uint32_t)o->imm << o->b); NEXT; }

/* Bit masks for the immediates of and, orr, eor: by N:immr:imms. */
static uint64_t masks[8192];
#define MASK	(masks[o->imm])
ALU(op_andi,   B & MASK)
ALU(op_orri,   B | MASK)
ALU(op_eori,   B ^ MASK)
ALU(op_andsi,  logic64(s, B & MASK))
ALU32(op_andi32, B & MASK)
ALU32(op_orri32, B | MASK)
ALU32(op_eori32, B ^ MASK)
ALU(op_andsi32, logic32(s, (uint32_t)(B & MASK)))

/* ubfm and sbfm: a shift to the left and one to the right.  c and d. */
ALU(op_ubfm,   B << o->c >> o->d)
ALU(op_sbfm,   (uint64_t)((int64_t)(B << o->c) >> o->d))
ALU32(op_sbfm32, (int64_t)(B << o->c) >> o->d)
ALU(op_lsli,   B << o->c)
ALU(op_lsri,   B >> o->c)
ALU(op_sxtw,   (uint64_t)(int64_t)(int32_t)B)
/* bfm: c = rotate, imm = mask. */
OP(op_bfm)
{
	uint64_t v = B >> o->c | (o->c ? B << (64 - o->c) : 0);
	A = (A & ~MASK) | (v & MASK);
	NEXT;
}
OP(op_bfm32)
{
	uint32_t b = (uint32_t)B, m = (uint32_t)MASK;
	uint32_t v = b >> o->c | (o->c ? b << (32 - o->c) : 0);
	A = ((uint32_t)A & ~m) | (v & m);
	NEXT;
}
OP(op_extr) { A = o->d ? B << (64 - o->d) | C >> o->d : C; NEXT; }
OP(op_extr32)
{
	uint32_t b = (uint32_t)B, c = (uint32_t)C;
	A = o->d ? b << (32 - o->d) | c >> o->d : c;
	NEXT;
}

/* Second operand: register c shifted by d.  imm: which shift. */
static inline uint64_t shifted(uint64_t v, unsigned how, unsigned by)
{
	switch (how) {
	case 0:  return v << by;
	case 1:  return v >> by;
	case 2:  return (uint64_t)((int64_t)v >> by);
	default: return by ? v >> by | v << (64 - by) : v;
	}
}
static inline uint32_t shifted32(uint32_t v, unsigned how, unsigned by)
{
	switch (how) {
	case 0:  return v << by;
	case 1:  return v >> by;
	case 2:  return (uint32_t)((int32_t)v >> by);
	default: return by ? v >> by | v << (32 - by) : v;
	}
}
#define SHIFTED		shifted(C, (unsigned)o->imm, o->d)
#define SHIFTED32	shifted32((uint32_t)C, (unsigned)o->imm, o->d)

/* Three forms of each: plain register, shifted left, any shift. */
#define ALU_REG(name, expr64, expr32) \
	OP(op_##name)   { uint64_t b = B, c = C; A = (expr64); NEXT; } \
	OP(op_##name##_l) { uint64_t b = B, c = C << o->d; A = (expr64); NEXT; } \
	OP(op_##name##_s) { uint64_t b = B, c = SHIFTED; A = (expr64); NEXT; } \
	OP(op_##name##32) { uint32_t b = (uint32_t)B, c = (uint32_t)C; A = (uint32_t)(expr32); NEXT; } \
	OP(op_##name##32_l) { uint32_t b = (uint32_t)B, c = (uint32_t)C << o->d; A = (uint32_t)(expr32); NEXT; } \
	OP(op_##name##32_s) { uint32_t b = (uint32_t)B, c = SHIFTED32; A = (uint32_t)(expr32); NEXT; }
#define REG_FORMS(name)	{ { op_##name##32, op_##name##32_l, op_##name##32_s }, \
			  { op_##name,     op_##name##_l,   op_##name##_s } }
ALU_REG(add,  b + c, b + c)
ALU_REG(sub,  b - c, b - c)
ALU_REG(adds, add64(s, b, c), add32(s, b, c))
ALU_REG(subs, sub64(s, b, c), sub32(s, b, c))
ALU_REG(and,  b & c, b & c)
ALU_REG(bic,  b & ~c, b & ~c)
ALU_REG(orr,  b | c, b | c)
ALU_REG(orn,  b | ~c, b | ~c)
ALU_REG(eor,  b ^ c, b ^ c)
ALU_REG(eon,  b ^ ~c, b ^ ~c)
ALU_REG(ands, logic64(s, b & c), logic32(s, b & c))
ALU_REG(bics, logic64(s, b & ~c), logic32(s, b & ~c))

ALU(op_mov,    C)
ALU32(op_mov32, C)

/* Second operand extended.  imm: kind of extension; d: shift. */
static inline uint64_t extended(uint64_t v, unsigned how, unsigned by)
{
	switch (how) {
	case 0:  v = (uint8_t)v; break;
	case 1:  v = (uint16_t)v; break;
	case 2:  v = (uint32_t)v; break;
	case 4:  v = (uint64_t)(int64_t)(int8_t)v; break;
	case 5:  v = (uint64_t)(int64_t)(int16_t)v; break;
	case 6:  v = (uint64_t)(int64_t)(int32_t)v; break;
	}
	return v << by;
}
#define EXTENDED	extended(C, (unsigned)o->imm, o->d)
ALU(op_add_x,  B + EXTENDED)
ALU(op_sub_x,  B - EXTENDED)
ALU(op_adds_x, add64(s, B, EXTENDED))
ALU(op_subs_x, sub64(s, B, EXTENDED))
ALU(op_add_sxtw, B + (uint64_t)((int64_t)(int32_t)C << o->d))
ALU32(op_add32_x, B + EXTENDED)
ALU32(op_sub32_x, B - EXTENDED)
ALU(op_adds32_x, add32(s, (uint32_t)B, (uint32_t)EXTENDED))
ALU(op_subs32_x, sub32(s, (uint32_t)B, (uint32_t)EXTENDED))

ALU(op_adc,    B + C + s->cf)
ALU32(op_adc32, B + C + s->cf)
ALU(op_sbc,    B + ~C + s->cf)
ALU32(op_sbc32, B + ~C + s->cf)
ALU(op_adcs,   adc64(s, B, C))
ALU(op_adcs32, adc32(s, (uint32_t)B, (uint32_t)C))
ALU(op_sbcs,   adc64(s, B, ~C))
ALU(op_sbcs32, adc32(s, (uint32_t)B, ~(uint32_t)C))

ALU(op_madd,   D + B * C)
ALU(op_msub,   D - B * C)
ALU32(op_madd32, D + B * C)
ALU32(op_msub32, D - B * C)
ALU(op_smaddl, D + (uint64_t)((int64_t)(int32_t)B * (int32_t)C))
ALU(op_smsubl, D - (uint64_t)((int64_t)(int32_t)B * (int32_t)C))
ALU(op_umaddl, D + (uint64_t)(uint32_t)B * (uint32_t)C)
ALU(op_umsubl, D - (uint64_t)(uint32_t)B * (uint32_t)C)
ALU(op_umulh,  (uint64_t)((unsigned __int128)B * C >> 64))
ALU(op_smulh,  (uint64_t)((__int128)(int64_t)B * (int64_t)C >> 64))
ALU(op_udiv,   C ? B / C : 0)
ALU32(op_udiv32, (uint32_t)C ? (uint32_t)B / (uint32_t)C : 0)
/* The smallest number divided by -1 is itself. */
ALU(op_sdiv,   !C ? 0 : C == ~0UL ? -B : (uint64_t)((int64_t)B / (int64_t)C))
ALU32(op_sdiv32, !(uint32_t)C ? 0 : (uint32_t)C == ~0U ? -(uint32_t)B
	: (uint32_t)((int32_t)B / (int32_t)C))
ALU(op_lslv,   B << (C & 63))
ALU(op_lsrv,   B >> (C & 63))
ALU(op_asrv,   (uint64_t)((int64_t)B >> (C & 63)))
ALU(op_rorv,   shifted(B, 3, C & 63))
ALU32(op_lslv32, (uint32_t)B << (C & 31))
ALU32(op_lsrv32, (uint32_t)B >> (C & 31))
ALU32(op_asrv32, (int32_t)B >> (C & 31))
ALU32(op_rorv32, shifted32((uint32_t)B, 3, C & 31))

static uint64_t rbit64(uint64_t v)
{
	v = __builtin_bswap64(v);
	v = (v >> 4 & 0x0f0f0f0f0f0f0f0fUL) | (v & 0x0f0f0f0f0f0f0f0fUL) << 4;
	v = (v >> 2 & 0x3333333333333333UL) | (v & 0x3333333333333333UL) << 2;
	return (v >> 1 & 0x5555555555555555UL) | (v & 0x5555555555555555UL) << 1;
}
static uint64_t swap16(uint64_t v)
{
	return (v >> 8 & 0x00ff00ff00ff00ffUL) | (v & 0x00ff00ff00ff00ffUL) << 8;
}
static inline uint64_t clz64(uint64_t v) { return v ? (uint64_t)__builtin_clzl(v) : 64; }
static inline uint64_t clz32(uint32_t v) { return v ? (uint64_t)__builtin_clz(v) : 32; }
ALU(op_rbit,   rbit64(B))
ALU(op_rbit32, rbit64(B) >> 32)
ALU(op_rev16,  swap16(B))
ALU32(op_rev1632, swap16(B))
ALU(op_rev32,  __builtin_bswap64(B << 32 | B >> 32))
ALU(op_rev,    __builtin_bswap64(B))
ALU(op_rev3232, __builtin_bswap32((uint32_t)B))
ALU(op_clz,    clz64(B))
ALU(op_clz32,  clz32((uint32_t)B))
ALU(op_cls,    clz64(B ^ (uint64_t)((int64_t)B >> 1)) - 1)
ALU(op_cls32,  clz32((uint32_t)B ^ (uint32_t)((int32_t)B >> 1)) - 1)

#define X(cc) \
	ALU(op_csel_##cc,    COND_##cc ? B : C) \
	ALU32(op_csel32_##cc,  COND_##cc ? B : C) \
	ALU(op_csinc_##cc,   COND_##cc ? B : C + 1) \
	ALU32(op_csinc32_##cc, COND_##cc ? B : C + 1) \
	ALU(op_csinv_##cc,   COND_##cc ? B : ~C) \
	ALU32(op_csinv32_##cc, COND_##cc ? B : ~C) \
	ALU(op_csneg_##cc,   COND_##cc ? B : -C) \
	ALU32(op_csneg32_##cc, COND_##cc ? B : -C)
CONDS(X)
#undef X

/* a: condition, d: the flags if it does not hold, imm: a number, or -1 and c. */
#define CCMP(name, type, how) OP(name) { \
	if (holds(s, o->a)) how(s, (type)B, o->imm < 0 ? (type)C : (type)o->imm); \
	else set_nzcv(s, (uint64_t)o->d << 28); \
	NEXT; }
CCMP(op_ccmp,   uint64_t, sub64)
CCMP(op_ccmp32, uint32_t, sub32)
CCMP(op_ccmn,   uint64_t, add64)
CCMP(op_ccmn32, uint32_t, add32)

/* ---- branches ------------------------------------------------------ */

/* Near: inside the page; imm counts ops.  Far: imm counts instructions, too, but
 * the op there is in another page. */
#define NEAR	do { \
	const struct op *t_ = o + o->imm; \
	if (ATTENTION) { o = t_; s->pc = HERE; return; } \
	RUN(t_); \
} while (0)
#define FAR	JUMP(HERE + (uint64_t)(IMM * 4))

#define BRANCH(name, condition) \
	OP(name##_near) { if (condition) NEAR; NEXT; } \
	OP(name##_far)  { if (condition) FAR;  NEXT; }

OP(op_b_near)  { NEAR; }
OP(op_b_far)   { FAR; }
OP(op_bl_near) { s->x[30] = HERE + 4; NEAR; }
OP(op_bl_far)  { uint64_t here = HERE; s->x[30] = here + 4; JUMP(here + (uint64_t)(IMM * 4)); }
OP(op_br)      { JUMP(B); }
OP(op_blr)     { uint64_t to = B; s->x[30] = HERE + 4; JUMP(to); }
OP(op_page_end) { (void)o; JUMP(s->page_va + PAGE); }

#define X(cc) BRANCH(op_b_##cc, COND_##cc)
CONDS(X)
#undef X
BRANCH(op_cbz,    A == 0)
BRANCH(op_cbnz,   A != 0)
BRANCH(op_cbz32,  (uint32_t)A == 0)
BRANCH(op_cbnz32, (uint32_t)A != 0)
BRANCH(op_tbz,    !(A >> o->b & 1))
BRANCH(op_tbnz,   A >> o->b & 1)

/* A comparison and the branch after it, together: most branches are like this.
 * The flags are set all the same.  The branch's own op stays, for those
 * who jump to it. */
#define NEAR2	do { \
	const struct op *t_ = o + 1 + o[1].imm; \
	if (ATTENTION) { o = t_; s->pc = HERE; return; } \
	RUN(t_); \
} while (0)
#define FUSED(cc, u, sg, compare) \
	OP(op_cmp_##cc)    { uint64_t b = B, c = C; sub64(s, b, c); \
		if ((sg)b compare (sg)c) NEAR2; RUN(o + 2); } \
	OP(op_cmp32_##cc)  { uint32_t b = (uint32_t)B, c = (uint32_t)C; sub32(s, b, c); \
		if ((u)b compare (u)c) NEAR2; RUN(o + 2); } \
	OP(op_cmpi_##cc)   { uint64_t b = B, c = (uint64_t)IMM; sub64(s, b, c); \
		if ((sg)b compare (sg)c) NEAR2; RUN(o + 2); } \
	OP(op_cmpi32_##cc) { uint32_t b = (uint32_t)B, c = (uint32_t)o->imm; sub32(s, b, c); \
		if ((u)b compare (u)c) NEAR2; RUN(o + 2); }
FUSED(eq, uint32_t, uint64_t, ==)
FUSED(ne, uint32_t, uint64_t, !=)
FUSED(cs, uint32_t, uint64_t, >=)
FUSED(cc, uint32_t, uint64_t, <)
FUSED(hi, uint32_t, uint64_t, >)
FUSED(ls, uint32_t, uint64_t, <=)
FUSED(ge, int32_t,  int64_t,  >=)
FUSED(lt, int32_t,  int64_t,  <)
FUSED(gt, int32_t,  int64_t,  >)
FUSED(le, int32_t,  int64_t,  <=)
#define FUSED_TABLE(p) { p##eq, p##ne, p##cs, p##cc, NULL, NULL, NULL, NULL, \
	p##hi, p##ls, p##ge, p##lt, p##gt, p##le, NULL, NULL }
static op_fn *const fused[4][16] = {
	FUSED_TABLE(op_cmp32_), FUSED_TABLE(op_cmp_),
	FUSED_TABLE(op_cmpi32_), FUSED_TABLE(op_cmpi_),
};

/* ---- loads and stores ---------------------------------------------- */

/* The fast way: is the page of the last byte the one in the TLB entry of
 * the first?  Then the bytes do not cross into another page, either. */
#define TLB(va)		(&s->tlb[(va) / PAGE % TLB_SIZE])
#define HIT(e, kind, va, size)	likely((((va) + (size) - 1) & ~(PAGE - 1)) == (e)->kind)

struct two32 { uint32_t a, b; };
struct two64 { uint64_t a, b; };
struct two128 { union vreg a, b; };

/* Ways to give an address, and what happens to the base register. */
#define AT_imm		(B + (uint64_t)IMM)
#define AT_pre		(B + (uint64_t)IMM)
#define AT_post		(B)
#define AT_reg		(B + (C << o->d))
#define AT_uxtw		(B + ((uint64_t)(uint32_t)C << o->d))
#define AT_sxtw		(B + ((uint64_t)(int64_t)(int32_t)C << o->d))
#define AT_lit		(s->page_va + (uint64_t)IMM)
#define BACK_imm	(void)0
#define BACK_pre	(B = va)
#define BACK_post	(B = va + (uint64_t)IMM)
#define BACK_reg	(void)0
#define BACK_uxtw	(void)0
#define BACK_sxtw	(void)0
#define BACK_lit	(void)0

/* Each has a slow twin, for a page that is not in the TLB, and for devices. */
#define LOAD(name, mode, type, check, set) \
	SLOW_OP(name##_##mode##_slow) { \
		type v; uint64_t va = AT_##mode; \
		s->pc = HERE; \
		if (!mem_read(s, va, sizeof v, &v)) return; \
		BACK_##mode; set; NEXT; \
	} \
	OP(name##_##mode) { \
		type v; uint64_t va = AT_##mode; \
		struct tlbe *e = TLB(va); check; \
		if (!HIT(e, r, va, sizeof v)) TAIL name##_##mode##_slow(s, o); \
		memcpy(&v, (void *)(va + e->add), sizeof v); \
		BACK_##mode; set; NEXT; \
	}
#define STORE(name, mode, type, check, get) \
	SLOW_OP(name##_##mode##_slow) { \
		type v; uint64_t va = AT_##mode; get; \
		s->pc = HERE; \
		if (!mem_write(s, va, sizeof v, &v)) return; \
		BACK_##mode; NEXT; \
	} \
	OP(name##_##mode) { \
		type v; uint64_t va = AT_##mode; \
		struct tlbe *e = TLB(va); check; \
		if (!HIT(e, w, va, sizeof v)) TAIL name##_##mode##_slow(s, o); \
		get; \
		memcpy((void *)(va + e->add), &v, sizeof v); \
		BACK_##mode; NEXT; \
	}

#define FIVE(what, name, type, check, code) \
	what(name, imm, type, check, code)  what(name, pre, type, check, code) \
	what(name, post, type, check, code) what(name, reg, type, check, code) \
	what(name, uxtw, type, check, code) what(name, sxtw, type, check, code)
#define THREE(what, name, type, check, code) \
	what(name, imm, type, check, code) what(name, pre, type, check, code) \
	what(name, post, type, check, code)
enum { M_IMM, M_PRE, M_POST, M_REG, M_UXTW, M_SXTW };
#define MODES(name)	{ name##_imm, name##_pre, name##_post, name##_reg, \
			  name##_uxtw, name##_sxtw }
#define MODES3(name)	{ name##_imm, name##_pre, name##_post }

#define NOCHECK	(void)0
FIVE(LOAD, ld_u8,    uint8_t,  NOCHECK, A = v)
FIVE(LOAD, ld_u16,   uint16_t, NOCHECK, A = v)
FIVE(LOAD, ld_u32,   uint32_t, NOCHECK, A = v)
FIVE(LOAD, ld_u64,   uint64_t, NOCHECK, A = v)
FIVE(LOAD, ld_s8,    int8_t,   NOCHECK, A = (uint64_t)(int64_t)v)
FIVE(LOAD, ld_s16,   int16_t,  NOCHECK, A = (uint64_t)(int64_t)v)
FIVE(LOAD, ld_s32,   int32_t,  NOCHECK, A = (uint64_t)(int64_t)v)
FIVE(LOAD, ld_s8w,   int8_t,   NOCHECK, A = (uint32_t)(int32_t)v)
FIVE(LOAD, ld_s16w,  int16_t,  NOCHECK, A = (uint32_t)(int32_t)v)
FIVE(STORE, st_8,    uint8_t,  NOCHECK, v = (uint8_t)A)
FIVE(STORE, st_16,   uint16_t, NOCHECK, v = (uint16_t)A)
FIVE(STORE, st_32,   uint32_t, NOCHECK, v = (uint32_t)A)
FIVE(STORE, st_64,   uint64_t, NOCHECK, v = A)
#define SETV(value)	(VA = (union vreg){ .d = { (value), 0 } })
FIVE(LOAD, ld_v8,    uint8_t,  FP, SETV(v))
FIVE(LOAD, ld_v16,   uint16_t, FP, SETV(v))
FIVE(LOAD, ld_v32,   uint32_t, FP, SETV(v))
FIVE(LOAD, ld_v64,   uint64_t, FP, SETV(v))
FIVE(LOAD, ld_v128,  union vreg, FP, VA = v)
FIVE(STORE, st_v8,   uint8_t,  FP, v = VA.b[0])
FIVE(STORE, st_v16,  uint16_t, FP, v = VA.h[0])
FIVE(STORE, st_v32,  uint32_t, FP, v = VA.s[0])
FIVE(STORE, st_v64,  uint64_t, FP, v = VA.d[0])
FIVE(STORE, st_v128, union vreg, FP, v = VA)
LOAD(ld_u32, lit, uint32_t, NOCHECK, A = v)
LOAD(ld_u64, lit, uint64_t, NOCHECK, A = v)
LOAD(ld_s32, lit, int32_t,  NOCHECK, A = (uint64_t)(int64_t)v)
LOAD(ld_v32, lit, uint32_t, FP, SETV(v))
LOAD(ld_v64, lit, uint64_t, FP, SETV(v))
LOAD(ld_v128, lit, union vreg, FP, VA = v)

#define SETV2	(SETV(v.a), VC = (union vreg){ .d = { v.b, 0 } })
THREE(LOAD, ldp_32,   struct two32, NOCHECK, { A = v.a; C = v.b; })
THREE(LOAD, ldp_64,   struct two64, NOCHECK, { A = v.a; C = v.b; })
THREE(LOAD, ldp_s32,  struct two32, NOCHECK, { A = (uint64_t)(int64_t)(int32_t)v.a; \
                                               C = (uint64_t)(int64_t)(int32_t)v.b; })
THREE(LOAD, ldp_v32,  struct two32, FP, SETV2)
THREE(LOAD, ldp_v64,  struct two64, FP, SETV2)
THREE(LOAD, ldp_v128, struct two128, FP, { VA = v.a; VC = v.b; })
THREE(STORE, stp_32,   struct two32, NOCHECK, { v.a = (uint32_t)A; v.b = (uint32_t)C; })
THREE(STORE, stp_64,   struct two64, NOCHECK, { v.a = A; v.b = C; })
THREE(STORE, stp_v32,  struct two32, FP, { v.a = VA.s[0]; v.b = VC.s[0]; })
THREE(STORE, stp_v64,  struct two64, FP, { v.a = VA.d[0]; v.b = VC.d[0]; })
THREE(STORE, stp_v128, struct two128, FP, { v.a = VA; v.b = VC; })

/* Where an atomic access goes in the host, or NULL after an exception. */
static inline void *atomic_at(struct cpu *s, const struct op *o, uint64_t va,
			      unsigned size, bool write)
{
	struct tlbe *e = TLB(va);
	if (likely((write ? e->w : e->r) == (va & ~(PAGE - 1)) && !(va % size)))
		return (void *)(va + e->add);
	s->pc = HERE;
	return mem_host(s, va, size, write ? WRITE : READ);
}

#define ATOMIC(bits) \
	OP(op_ldar##bits) { \
		uint##bits##_t *p = atomic_at(s, o, B, bits / 8, false); \
		if (!p) return; \
		A = __atomic_load_n(p, __ATOMIC_SEQ_CST); NEXT; \
	} \
	OP(op_stlr##bits) { \
		uint##bits##_t *p = atomic_at(s, o, B, bits / 8, true); \
		if (!p) return; \
		__atomic_store_n(p, (uint##bits##_t)A, __ATOMIC_SEQ_CST); NEXT; \
	} \
	OP(op_ldxr##bits) { \
		uint##bits##_t *p = atomic_at(s, o, B, bits / 8, false); \
		if (!p) return; \
		s->ex_at = p; s->ex_size = bits; \
		A = s->ex_val[0] = __atomic_load_n(p, __ATOMIC_SEQ_CST); NEXT; \
	} \
	/* It succeeds if the value is still the same, as in QEMU. */ \
	OP(op_stxr##bits) { \
		uint##bits##_t *p = atomic_at(s, o, B, bits / 8, true); \
		if (!p) return; \
		uint##bits##_t was = (uint##bits##_t)s->ex_val[0]; \
		bool ok = s->ex_at == p && s->ex_size == bits \
		    && __atomic_compare_exchange_n(p, &was, (uint##bits##_t)A, false, \
		                                   __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); \
		s->ex_at = NULL; D = !ok; NEXT; \
	}
ATOMIC(8) ATOMIC(16) ATOMIC(32) ATOMIC(64)

/* Exclusive pairs.  imm: size of one half.  d: where the result goes. */
OP(op_ldxp)
{
	unsigned half = (unsigned)o->imm;
	uint64_t *p = atomic_at(s, o, B, 2 * half, false);
	if (!p) return;
	s->ex_at = p;
	s->ex_size = 16 * half;
	if (half == 4) {
		uint64_t v = s->ex_val[0] = __atomic_load_n(p, __ATOMIC_SEQ_CST);
		A = (uint32_t)v;
		C = v >> 32;
	} else {
		unsigned __int128 v = 0;
		__atomic_compare_exchange_n((unsigned __int128 *)p, &v, v, false,
		                            __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
		A = s->ex_val[0] = (uint64_t)v;
		C = s->ex_val[1] = (uint64_t)(v >> 64);
	}
	NEXT;
}
OP(op_stxp)
{
	unsigned half = (unsigned)o->imm;
	uint64_t *p = atomic_at(s, o, B, 2 * half, true);
	if (!p) return;
	bool ok = s->ex_at == p && s->ex_size == 16 * half;
	if (ok && half == 4) {
		uint64_t was = s->ex_val[0], v = (uint32_t)A | C << 32;
		ok = __atomic_compare_exchange_n(p, &was, v, false,
		                                 __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
	} else if (ok) {
		unsigned __int128 was = s->ex_val[0] | (unsigned __int128)s->ex_val[1] << 64;
		unsigned __int128 v = A | (unsigned __int128)C << 64;
		ok = __atomic_compare_exchange_n((unsigned __int128 *)p, &was, v, false,
		                                 __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
	}
	s->ex_at = NULL;
	D = !ok;
	NEXT;
}

/* Vector loads and stores of whole structures: ld1..ld4, st1..st4, and the forms
 * for one element.  imm: the instruction. */
OP(op_structures)
{
	FP;
	uint32_t w = (uint32_t)o->imm;
	unsigned rt = w & 31, size = w >> 10 & 3, opcode = w >> 12 & 15;
	unsigned full = w >> 30 & 1 ? 16 : 8;
	bool load = w >> 22 & 1, single = w >> 24 & 1;
	uint8_t buf[64];
	unsigned total, regs, i, r;
	uint64_t va = B;
	s->pc = HERE;
	if (!single) {
		static const uint8_t counts[16] = { 4, 0, 4, 0, 3, 0, 3, 1, 2, 0, 2 };
		regs = counts[opcode];
		bool mixed = !(opcode & 2);	/* ld2, ld3, ld4: elements alternate */
		total = regs * full;
		unsigned bytes = 1u << size, n = full / bytes;
		if (load && !mem_read(s, va, total, buf)) return;
		for (r = 0; r < regs; r++) {
			union vreg *v = &s->v[(rt + r) & 31];
			if (load) memset(v, 0, sizeof *v);
			if (!mixed) {
				if (load) memcpy(v, buf + r * full, full);
				else      memcpy(buf + r * full, v, full);
				continue;
			}
			for (i = 0; i < n; i++) {
				uint8_t *m = buf + (i * regs + r) * bytes;
				if (load) memcpy(v->b + i * bytes, m, bytes);
				else      memcpy(m, v->b + i * bytes, bytes);
			}
		}
		if (!load && !mem_write(s, va, total, buf)) return;
	} else {
		/* Bits 15..14: size of the element, or 3: fill the register with it. */
		unsigned index = (w >> 30 & 1) << 3 | (w >> 12 & 1) << 2 | size;
		unsigned bytes, at = 0;
		bool all = opcode >> 2 == 3;
		if (all) {
			bytes = 1u << size;
		} else if (opcode >> 2 == 0) {
			bytes = 1;
			at = index;
		} else if (opcode >> 2 == 1) {
			bytes = 2;
			at = index >> 1;
		} else if (size == 0) {
			bytes = 4;
			at = index >> 2;
		} else {
			bytes = 8;
			at = index >> 3;
		}
		regs = 1 + ((w >> 13 & 1) << 1 | (w >> 21 & 1));
		total = regs * bytes;
		if (load && !mem_read(s, va, total, buf)) return;
		for (r = 0; r < regs; r++) {
			union vreg *v = &s->v[(rt + r) & 31];
			if (all) {
				memset(v, 0, sizeof *v);
				for (i = 0; i < full; i += bytes)
					memcpy(v->b + i, buf + r * bytes, bytes);
			} else if (load) {
				memcpy(v->b + at * bytes, buf + r * bytes, bytes);
			} else {
				memcpy(buf + r * bytes, v->b + at * bytes, bytes);
			}
		}
		if (!load && !mem_write(s, va, total, buf)) return;
	}
	if (w >> 23 & 1) {	/* post-index */
		unsigned rm = w >> 16 & 31;
		B = va + (rm == 31 ? total : s->x[rm]);
	}
	NEXT;
}

/* ---- floating point and vectors ------------------------------------ */

/* imm: the instruction, for simd.c.  The functions for the most frequent ones are
 * further down. */
OP(op_simd)
{
	FP;
	simd_compute(s->v, s->x, (uint32_t)o->imm);
	s->x[REG_ZERO] = 0;
	NEXT;
}
OP(op_fp)
{
	FP;
	fp_compute(s, (uint32_t)o->imm);
	s->x[REG_ZERO] = 0;
	NEXT;
}

/* The arithmetic of the host gives the same results, except that a PC has other
 * rules for which NaN comes out.  Those cases go to the slow function. */
#if defined(__aarch64__)
#define ODD(r)	0
#else
#define ODD(r)	unlikely((r) != (r))
#endif
#define SETF(value)	(VA = (union vreg){ .f = { (value) } })
#define SETG(value)	(VA = (union vreg){ .g = { (value) } })
#define FP_OP(name, expr32, expr64) \
	OP(op_##name##_s) { FP; float  r = (expr32); if (ODD(r)) TAIL op_fp(s, o); SETF(r); NEXT; } \
	OP(op_##name##_d) { FP; double r = (expr64); if (ODD(r)) TAIL op_fp(s, o); SETG(r); NEXT; }
FP_OP(fadd,  VB.f[0] + VC.f[0], VB.g[0] + VC.g[0])
FP_OP(fsub,  VB.f[0] - VC.f[0], VB.g[0] - VC.g[0])
FP_OP(fmul,  VB.f[0] * VC.f[0], VB.g[0] * VC.g[0])
FP_OP(fdiv,  VB.f[0] / VC.f[0], VB.g[0] / VC.g[0])
FP_OP(fmadd, __builtin_fmaf(VB.f[0], VC.f[0], VD.f[0]), __builtin_fma(VB.g[0], VC.g[0], VD.g[0]))
FP_OP(fmsub, __builtin_fmaf(-VB.f[0], VC.f[0], VD.f[0]), __builtin_fma(-VB.g[0], VC.g[0], VD.g[0]))
OP(op_fmov_s) { FP; SETV(VB.s[0]); NEXT; }
OP(op_fmov_d) { FP; SETV(VB.d[0]); NEXT; }
OP(op_fmov_xd) { FP; A = VB.d[0]; NEXT; }
OP(op_fmov_ws) { FP; A = VB.s[0]; NEXT; }
OP(op_fmov_dx) { FP; SETV(B); NEXT; }
OP(op_fmov_sw) { FP; SETV((uint32_t)B); NEXT; }
#define FCMP(name, field) OP(name) { \
	FP; \
	__typeof__(VB.field[0]) x = VB.field[0], y = VC.field[0]; \
	s->nf = x < y ? 1UL << 63 : 0; \
	s->zf = x != y; \
	s->cf = !(x < y); \
	s->vf = x != x || y != y ? 1UL << 63 : 0; \
	NEXT; }
FCMP(op_fcmp_s, f)
FCMP(op_fcmp_d, g)

/* Vectors of floats and the sums of products of bytes: the inner loops of the
 * small model. */
#define VF_OP(name, expr) \
	OP(name) { \
		FP; \
		union vreg r; int odd = 0; \
		for (int i = 0; i < 4; i++) { r.f[i] = (expr); odd |= ODD(r.f[i]); } \
		if (odd) TAIL op_simd(s, o); \
		VA = r; NEXT; \
	}
VF_OP(op_vfadd, VB.f[i] + VC.f[i])
VF_OP(op_vfsub, VB.f[i] - VC.f[i])
VF_OP(op_vfmul, VB.f[i] * VC.f[i])
VF_OP(op_vfmla, __builtin_fmaf(VB.f[i], VC.f[i], VA.f[i]))
VF_OP(op_vfmul_e, VB.f[i] * VC.f[o->d])
VF_OP(op_vfmla_e, __builtin_fmaf(VB.f[i], VC.f[o->d], VA.f[i]))

#define V_OP(name, count, field, expr) \
	OP(name) { \
		FP; \
		union vreg r; \
		for (int i = 0; i < (count); i++) r.field[i] = (__typeof__(r.field[0]))(expr); \
		VA = r; NEXT; \
	}
V_OP(op_smull,  8, sh, VB.sb[i] * VC.sb[i])
V_OP(op_smull2, 8, sh, VB.sb[i + 8] * VC.sb[i + 8])
V_OP(op_smull_h, 4, ss, VB.sh[i] * VC.sh[i])
V_OP(op_smull2_h, 4, ss, VB.sh[i + 4] * VC.sh[i + 4])
V_OP(op_smlal,  8, sh, VA.sh[i] + VB.sb[i] * VC.sb[i])
V_OP(op_smlal2, 8, sh, VA.sh[i] + VB.sb[i + 8] * VC.sb[i + 8])
V_OP(op_sadalp, 4, ss, (uint32_t)VA.ss[i] + (uint32_t)(VB.sh[2 * i] + VB.sh[2 * i + 1]))
V_OP(op_sdot,   4, ss, (uint32_t)VA.ss[i] \
	+ (uint32_t)(VB.sb[4 * i] * VC.sb[4 * i] + VB.sb[4 * i + 1] * VC.sb[4 * i + 1] \
	           + VB.sb[4 * i + 2] * VC.sb[4 * i + 2] + VB.sb[4 * i + 3] * VC.sb[4 * i + 3]))
V_OP(op_vadd_s, 4, s, VB.s[i] + VC.s[i])
V_OP(op_vadd_d, 2, d, VB.d[i] + VC.d[i])
V_OP(op_vand,   2, d, VB.d[i] & VC.d[i])
V_OP(op_vorr,   2, d, VB.d[i] | VC.d[i])
V_OP(op_veor,   2, d, VB.d[i] ^ VC.d[i])
/* Constants; the decoder worked them out.  imm: index into a table. */
static uint64_t vconst[8192];		/* by op, cmode, abcdefgh; see make_tables */
OP(op_vmovi) { FP; uint64_t v = vconst[o->imm]; VA = (union vreg){ .d = { v, o->c ? v : 0 } }; NEXT; }

/* ---- system instructions ------------------------------------------- */

OP(op_nop)     { NEXT; }
OP(op_barrier) { __atomic_thread_fence(__ATOMIC_SEQ_CST); NEXT; }
OP(op_clrex)   { s->ex_at = NULL; NEXT; }

/* System instructions of the kernel are undefined for programs. */
#define KERNEL	do { if (unlikely(!s->el)) TAIL op_undefined(s, o); } while (0)

OP(op_svc)     { raise_sync(s, ESR(0x15, o->imm), 0, HERE + 4); }
OP(op_brk)     { raise_sync(s, ESR(0x3c, o->imm), 0, HERE); }
OP(op_wfi)
{
	if (s->el) { s->pc = HERE + 4; cpu_wait(s); return; }
	NEXT;
}
OP(op_psci)
{
	KERNEL;
	s->pc = HERE + 4;
	s->x[0] = psci(s, s->x[0], s->x[1], s->x[2], s->x[3]);
}
OP(op_eret)
{
	KERNEL;
	uint64_t v = s->spsr;
	s->pc   = s->elr;
	s->daif = v & 0x3c0;
	s->ex_at = NULL;
	set_nzcv(s, v);
	set_mode(s, v >> 2 & 3, v & 1);
	if (s->irq_later) __atomic_store_n(&s->attention, 1, __ATOMIC_RELAXED);
	/* The most frequent way into a program: do not go through cpu_run. */
	JUMP(s->pc);
}
OP(op_daifset) { KERNEL; s->daif |= (unsigned)o->imm << 6; NEXT; }
OP(op_daifclr)
{
	KERNEL;
	s->daif &= ~((unsigned)o->imm << 6);
	if (s->irq_later) __atomic_store_n(&s->attention, 1, __ATOMIC_RELAXED);
	NEXT;
}
OP(op_mrs_daif) { KERNEL; A = s->daif; NEXT; }
OP(op_msr_daif)
{
	KERNEL;
	s->daif = A & 0x3c0;
	if (s->irq_later) __atomic_store_n(&s->attention, 1, __ATOMIC_RELAXED);
	NEXT;
}
SLOW_OP(op_spsel)
{
	KERNEL;
	set_mode(s, s->el, o->imm & 1);
	NEXT;
}
/* A register that is just a number.  imm: where it is in struct cpu. */
#define FIELD	(*(uint64_t *)((char *)s + o->imm))
OP(op_mrs_field)  { KERNEL; A = FIELD; NEXT; }
OP(op_msr_field)  { KERNEL; FIELD = A; NEXT; }
OP(op_mrs_field0) { A = FIELD; NEXT; }
OP(op_msr_field0) { FIELD = A; NEXT; }
OP(op_mrs_fp)     { FP; A = FIELD; NEXT; }	/* FPCR and FPSR trap like an FP instruction */
OP(op_msr_fp)     { FP; FIELD = A; NEXT; }
OP(op_mrs_sp0)    { KERNEL; A = s->spsel ? s->sp[0] : s->x[REG_SP]; NEXT; }
OP(op_msr_sp0)    { KERNEL; if (s->spsel) s->sp[0] = A; else s->x[REG_SP] = A; NEXT; }
OP(op_cntvct)
{
	if (!s->el && !(s->cntkctl & 2)) TAIL op_undefined(s, o);
	A = counter();
	NEXT;
}

/* What the identification registers below say, in words, for whoever shows it. */
const char *cpu_says(void) { return "Cortex-A72, NEON, dot product, no SVE"; }

static bool sys_read(struct cpu *s, unsigned reg, uint64_t *v)
{
	*v = 0;
	switch (reg) {
	case SYSREG(3, 0, 0, 0, 0):  *v = 0x410fd083; return true;	/* MIDR: Cortex-A72 */
	case SYSREG(3, 0, 0, 0, 5):  *v = 1u << 31 | s->id; return true; /* MPIDR */
	case SYSREG(3, 0, 0, 4, 0):  *v = 0x01000011; return true;	/* PFR0: EL0, EL1, GICv3 */
	case SYSREG(3, 0, 0, 6, 0):  *v = 1UL << 44; return true;	/* ISAR0: SDOT */
	case SYSREG(3, 0, 0, 7, 0):  *v = 0x1124; return true;	/* MMFR0: 44 bits, 4 KB pages */
	case SYSREG(3, 0, 4, 2, 2):  *v = s->el << 2; return true;	/* CurrentEL */
	case SYSREG(3, 0, 4, 2, 0):  *v = s->spsel; return true;
	case SYSREG(3, 0, 1, 0, 0):  *v = s->sctlr; return true;
	case SYSREG(3, 0, 1, 0, 2):  *v = s->cpacr; return true;
	}
	/* The other identification registers say: nothing special here. */
	if (reg >> 3 >= SYSREG(3, 0, 0, 1, 0) >> 3 && reg >> 3 <= SYSREG(3, 0, 0, 7, 0) >> 3)
		return true;
	return timer_read(s, reg, v) || icc_read(s, reg, v);
}

static bool sys_write(struct cpu *s, unsigned reg, uint64_t v)
{
	switch (reg) {
	case SYSREG(3, 0, 1, 0, 0): s->sctlr = v; tlb_clear(s); return true;
	case SYSREG(3, 0, 1, 0, 2): set_cpacr(s, v); return true;
	case SYSREG(3, 0, 4, 2, 0): set_mode(s, s->el, v & 1); return true;
	}
	return timer_write(s, reg, v) || icc_write(s, reg, v);
}

/* EL0 may read its FP registers, flags, thread registers, and some of cache and time. */
static bool allowed_at_el0(struct cpu *s, unsigned reg)
{
	switch (reg) {
	case SYSREG(3, 3, 4, 2, 0): return true;			/* NZCV */
	case SYSREG(3, 3, 0, 0, 1): return s->sctlr >> 15 & 1;	/* CTR */
	case SYSREG(3, 3, 0, 0, 7): return true;			/* DCZID */
	case SYSREG(3, 3, 14, 0, 0): return s->cntkctl & 3;		/* CNTFRQ */
	case SYSREG(3, 3, 14, 0, 1): return s->cntkctl & 1;		/* CNTPCT */
	case SYSREG(3, 3, 14, 0, 2): return s->cntkctl & 2;		/* CNTVCT */
	}
	return false;
}

/* imm: the instruction. */
SLOW_OP(op_mrs)
{
	uint32_t w = (uint32_t)o->imm;
	unsigned reg = w >> 5 & 0xffff;
	uint64_t v;
	s->pc = HERE;
	if (!s->el && !allowed_at_el0(s, reg)) TAIL op_undefined(s, o);
	switch (reg) {
	case SYSREG(3, 3, 4, 2, 0): v = get_nzcv(s); break;
	case SYSREG(3, 3, 0, 0, 1): v = 0x8444c004; break;
	case SYSREG(3, 3, 0, 0, 7): v = s->sctlr >> 14 & 1 || s->el ? 4 : 0x14; break;
	default:
		if (!sys_read(s, reg, &v)) TAIL op_undefined(s, o);
	}
	A = v;
	NEXT;
}
SLOW_OP(op_msr)
{
	uint32_t w = (uint32_t)o->imm;
	unsigned reg = w >> 5 & 0xffff;
	if (reg == SYSREG(3, 3, 4, 2, 0)) { set_nzcv(s, A); NEXT; }
	KERNEL;
	if (!sys_write(s, reg, A)) TAIL op_undefined(s, o);
	s->pc = HERE + 4;	/* the TLB may be empty now */
}

/* dc, ic, tlbi.  Caches hold what memory holds here, except the decoded code. */
SLOW_OP(op_sys)
{
	uint32_t w = (uint32_t)o->imm;
	unsigned op1 = w >> 16 & 7, crn = w >> 12 & 15, crm = w >> 8 & 15, op2 = w >> 5 & 7;
	uint64_t here = HERE;
	if (crn == 7 && op1 == 3 && crm == 4 && op2 == 1) {	/* dc zva */
		static const uint8_t zero[64];
		if (!s->el && !(s->sctlr >> 14 & 1)) TAIL op_undefined(s, o);
		s->pc = here;
		if (!mem_write(s, A & ~63UL, 64, zero)) return;
		NEXT;
	}
	if (!s->el && !(crn == 7 && op1 == 3 && s->sctlr >> 26 & 1)) TAIL op_undefined(s, o);
	s->pc = here + 4;
	if (crn == 7 && (crm == 1 || crm == 5))		/* ic */
		cpu_flush(s, FLUSH_CODE, op1 == 3 || crm == 1);
	else if (crn == 8 && op1 == 0)			/* tlbi */
		cpu_flush(s, FLUSH_TLB, crm == 3 || crm == 1);
	else if (crn != 7)
		TAIL op_undefined(s, o);
}

/* ---- decoding ------------------------------------------------------ */

/* Fill masks[]: what the 13 bits of a logical immediate stand for. */
static void make_tables(void)
{
	for (unsigned i = 0; i < 8192; i++) {
		unsigned n = i >> 12, r = i >> 6 & 63, ones = i & 63, len = 6;
		unsigned v = n << 6 | (~ones & 63);
		while (len && !(v >> len & 1)) len--;
		if (!len) continue;
		unsigned size = 1u << len;
		ones &= size - 1;
		r    &= size - 1;
		if (ones == size - 1) continue;
		uint64_t all  = size == 64 ? ~0UL : (1UL << size) - 1;
		uint64_t mask = (1UL << (ones + 1)) - 1;
		if (r) mask = (mask >> r | mask << (size - r)) & all;
		for (; size < 64; size *= 2) mask |= mask << size;
		masks[i] = mask;
	}
	/* The immediates of movi, mvni, orr, bic, fmov: op:cmode:abcdefgh. */
	for (unsigned i = 0; i < 8192; i++) {
		unsigned op = i >> 12, cmode = i >> 8 & 15;
		uint64_t b = i & 255, v;
		if (cmode < 8) {
			v = b << (cmode >> 1) * 8;
			v |= v << 32;
		} else if (cmode < 12) {
			v = b << (cmode >> 1 & 1) * 8;
			v |= v << 16;
			v |= v << 32;
		} else if (cmode < 14) {
			v = cmode & 1 ? b << 16 | 0xffff : b << 8 | 0xff;
			v |= v << 32;
		} else if (cmode == 14) {
			v = b * 0x0101010101010101UL;
			if (op) {
				v = 0;
				for (int k = 0; k < 8; k++)
					if (b >> k & 1) v |= 0xffUL << 8 * k;
			}
		} else if (!op) {
			v = (b >> 7) << 31 | (b >> 6 & 1 ? 0x3e000000UL : 0x40000000UL)
			  | (b & 63) << 19;
			v |= v << 32;
		} else {
			v = (b >> 7) << 63 | (b >> 6 & 1 ? 0x3fc0UL << 48 : 0x4000UL << 48)
			  | (b & 63) << 48;
		}
		vconst[i] = op && cmode < 14 ? ~v : v;
	}
}

static int32_t sbits(uint32_t w, unsigned at, unsigned n)
{
	return (int32_t)(w << (32 - at - n)) >> (32 - n);
}

/* Register 31 is a zero or the stack pointer; as a destination, nothing or that. */
static uint8_t src(unsigned r) { return (uint8_t)r; }
static uint8_t dst(unsigned r) { return r == 31 ? REG_TRASH : (uint8_t)r; }
static uint8_t sp(unsigned r)  { return r == 31 ? REG_SP : (uint8_t)r; }

static bool decode_immediate(struct op *op, uint32_t w, unsigned offset)
{
	unsigned rd = w & 31, rn = w >> 5 & 31, sf = w >> 31, opc = w >> 29 & 3;
	unsigned immr = w >> 16 & 63, imms = w >> 10 & 63;
	op->a = dst(rd);
	op->b = src(rn);
	switch (w >> 23 & 7) {
	case 0: case 1:
		op->imm = sbits(w, 5, 19) * 4 + (int32_t)(w >> 29 & 3);
		op->fn  = sf ? op_adrp : op_adr;
		if (!sf) op->imm += (int32_t)offset;
		return true;
	case 2:
		op->b   = sp(rn);
		op->imm = (int32_t)((w >> 10 & 0xfff) << (w >> 22 & 1 ? 12 : 0));
		if (opc & 1) {
			op->fn = opc & 2 ? sf ? op_subsi : op_subsi32 : sf ? op_addsi : op_addsi32;
			return true;
		}
		op->a = sp(rd);
		if (opc & 2) op->imm = -op->imm;
		op->fn = sf ? op_addi : op_addi32;
		return true;
	case 4: {
		static op_fn *const f[2][4] = {
			{ op_andi32, op_orri32, op_eori32, op_andsi32 },
			{ op_andi, op_orri, op_eori, op_andsi } };
		op->imm = w >> 10 & 0x1fff;
		if (!masks[op->imm] || (!sf && w >> 22 & 1)) return false;
		if (opc != 3) op->a = sp(rd);
		op->fn = f[sf][opc];
		return true;
	}
	case 5:
		op->b   = (uint8_t)((w >> 21 & 3) * 16);
		op->imm = w >> 5 & 0xffff;
		if (opc == 1 || (!sf && op->b >= 32)) return false;
		op->fn = opc == 0 ? sf ? op_movni : op_movni32
		       : opc == 2 ? op_movi : sf ? op_movk : op_movk32;
		return true;
	case 6: {
		unsigned left = 63 - imms, right;
		if (opc == 3 || (w >> 22 & 1) != sf || (!sf && (immr | imms) > 31)) return false;
		if (opc == 1) {
			unsigned size = sf ? 64 : 32, width, lsb = 0;
			if (imms >= immr) width = imms - immr + 1;
			else { width = imms + 1; lsb = size - immr; }
			op->c = (uint8_t)immr;
			op->imm = (int32_t)(1u << 12 | (64 - lsb) % 64 << 6 | (width - 1));
			op->fn = sf ? op_bfm : op_bfm32;
			if (width == 64) { op->c = src(rn); op->fn = op_mov; }
			return true;
		}
		right = imms >= immr ? left + immr : sf ? immr - imms - 1 : 31 - imms + immr;
		op->c = (uint8_t)left;
		op->d = (uint8_t)right;
		if (opc == 0) {
			op->fn = !sf ? op_sbfm32 : left == 32 && right == 32 ? op_sxtw : op_sbfm;
		} else {
			op->fn = op_ubfm;
			if (right == 0) op->fn = op_lsli;
			if (left == 0) { op->fn = op_lsri; op->c = op->d; }
		}
		return true;
	}
	case 7:
		if (opc || (w >> 21 & 1) || (w >> 22 & 1) != sf || (!sf && imms > 31)) return false;
		op->c  = src(w >> 16 & 31);
		op->d  = (uint8_t)imms;
		op->fn = sf ? op_extr : op_extr32;
		return true;
	}
	return false;
}

static bool decode_register(struct op *op, uint32_t w)
{
	unsigned rd = w & 31, rn = w >> 5 & 31, rm = w >> 16 & 31, sf = w >> 31;
	unsigned opc = w >> 29 & 3, imm6 = w >> 10 & 63;
	op->a = dst(rd);
	op->b = src(rn);
	op->c = src(rm);

	if ((w & 0x1f000000) == 0x0a000000 || (w & 0x1f200000) == 0x0b000000) {
		static op_fn *const f[12][2][3] = {
			REG_FORMS(and), REG_FORMS(bic), REG_FORMS(orr), REG_FORMS(orn),
			REG_FORMS(eor), REG_FORMS(eon), REG_FORMS(ands), REG_FORMS(bics),
			REG_FORMS(add), REG_FORMS(adds), REG_FORMS(sub), REG_FORMS(subs) };
		bool arithmetic = w >> 24 & 1;
		unsigned how = w >> 22 & 3;
		unsigned which = arithmetic ? 8 + opc : opc * 2 + (w >> 21 & 1);
		if ((!sf && imm6 > 31) || (arithmetic && how == 3)) return false;
		op->d   = (uint8_t)imm6;
		op->imm = (int32_t)how;
		op->fn  = f[which][sf][imm6 == 0 ? 0 : how == 0 ? 1 : 2];
		if (which == 2 && rn == 31 && imm6 == 0) op->fn = sf ? op_mov : op_mov32;
		return true;
	}
	if ((w & 0x1fe00000) == 0x0b200000) {
		static op_fn *const f[2][4] = {
			{ op_add32_x, op_adds32_x, op_sub32_x, op_subs32_x },
			{ op_add_x, op_adds_x, op_sub_x, op_subs_x } };
		op->d = w >> 10 & 7;
		if (op->d > 4) return false;
		op->imm = w >> 13 & 7;
		op->b = sp(rn);
		if (!(opc & 1)) op->a = sp(rd);
		op->fn = f[sf][opc];
		if (op->fn == op_add_x && op->imm == 6) op->fn = op_add_sxtw;
		return true;
	}
	if ((w & 0x1fe0fc00) == 0x1a000000) {
		static op_fn *const f[2][4] = { { op_adc32, op_adcs32, op_sbc32, op_sbcs32 },
		                                { op_adc, op_adcs, op_sbc, op_sbcs } };
		op->fn = f[sf][opc];
		return true;
	}
	if ((w & 0x3fe00410) == 0x3a400000) {
		op->a = w >> 12 & 15;
		op->d = w & 15;
		op->imm = w >> 11 & 1 ? (int32_t)rm : -1;
		op->fn = opc & 2 ? sf ? op_ccmp : op_ccmp32 : sf ? op_ccmn : op_ccmn32;
		return true;
	}
	if ((w & 0x3fe00800) == 0x1a800000) {
		static op_fn *const f[4][2][16] = {
			{ TABLE(op_csel32_), TABLE(op_csel_) },
			{ TABLE(op_csinc32_), TABLE(op_csinc_) },
			{ TABLE(op_csinv32_), TABLE(op_csinv_) },
			{ TABLE(op_csneg32_), TABLE(op_csneg_) } };
		op->fn = f[(opc & 2) | (w >> 10 & 1)][sf][w >> 12 & 15];
		return true;
	}
	if ((w & 0x7f000000) == 0x1b000000) {
		unsigned op31 = w >> 21 & 7, minus = w >> 15 & 1;
		op->d = src(w >> 10 & 31);
		if (op31 == 0) {
			op->fn = minus ? sf ? op_msub : op_msub32 : sf ? op_madd : op_madd32;
			return true;
		}
		if (!sf) return false;
		op->fn = op31 == 1 ? minus ? op_smsubl : op_smaddl
		       : op31 == 5 ? minus ? op_umsubl : op_umaddl
		       : op31 == 2 && !minus ? op_smulh
		       : op31 == 6 && !minus ? op_umulh : NULL;
		return op->fn != NULL;
	}
	if ((w & 0x7fe00000) == 0x1ac00000) {
		switch (imm6) {
		case 2:  op->fn = sf ? op_udiv : op_udiv32; return true;
		case 3:  op->fn = sf ? op_sdiv : op_sdiv32; return true;
		case 8:  op->fn = sf ? op_lslv : op_lslv32; return true;
		case 9:  op->fn = sf ? op_lsrv : op_lsrv32; return true;
		case 10: op->fn = sf ? op_asrv : op_asrv32; return true;
		case 11: op->fn = sf ? op_rorv : op_rorv32; return true;
		}
		return false;
	}
	if ((w & 0x7fff0000) == 0x5ac00000) {
		switch (imm6) {
		case 0: op->fn = sf ? op_rbit : op_rbit32; return true;
		case 1: op->fn = sf ? op_rev16 : op_rev1632; return true;
		case 2: op->fn = sf ? op_rev32 : op_rev3232; return true;
		case 3: op->fn = op_rev; return sf;
		case 4: op->fn = sf ? op_clz : op_clz32; return true;
		case 5: op->fn = sf ? op_cls : op_cls32; return true;
		}
	}
	return false;
}

static bool decode_memory(struct op *op, uint32_t w, unsigned offset)
{
	unsigned rt = w & 31, rn = w >> 5 & 31, size = w >> 30, opc = w >> 22 & 3;
	bool vec = w >> 26 & 1;
	op->b = sp(rn);

	if ((w & 0x3f000000) == 0x08000000) {
		static op_fn *const f[4][4] = {
			{ op_stxr8, op_stxr16, op_stxr32, op_stxr64 },
			{ op_ldxr8, op_ldxr16, op_ldxr32, op_ldxr64 },
			{ op_stlr8, op_stlr16, op_stlr32, op_stlr64 },
			{ op_ldar8, op_ldar16, op_ldar32, op_ldar64 } };
		bool load = opc & 1, plain = opc >> 1, pair = w >> 21 & 1;
		op->a = load ? dst(rt) : src(rt);
		op->d = dst(w >> 16 & 31);
		if (pair) {
			unsigned rt2 = w >> 10 & 31;
			if (plain || size < 2) return false;	/* cas */
			op->c   = load ? dst(rt2) : src(rt2);
			op->imm = 4 << (size - 2);
			op->fn  = load ? op_ldxp : op_stxp;
			return true;
		}
		if (plain && !(w >> 15 & 1)) return false;
		op->fn = f[plain * 2 + load][size];
		return true;
	}
	if ((w & 0x3b000000) == 0x18000000) {
		op->imm = sbits(w, 5, 19) * 4 + (int32_t)offset;
		if (vec) {
			static op_fn *const f[4] = { ld_v32_lit, ld_v64_lit, ld_v128_lit, NULL };
			op->a  = (uint8_t)rt;
			op->fn = f[size];
			return size < 3;
		}
		static op_fn *const f[4] = { ld_u32_lit, ld_u64_lit, ld_s32_lit, op_nop };
		op->a  = dst(rt);
		op->fn = f[size];
		return true;
	}
	if ((w & 0x3a000000) == 0x28000000) {
		static op_fn *const f[2][2][3][3] = {
			{ { MODES3(stp_32), { NULL }, MODES3(stp_64) },
			  { MODES3(ldp_32), MODES3(ldp_s32), MODES3(ldp_64) } },
			{ { MODES3(stp_v32), MODES3(stp_v64), MODES3(stp_v128) },
			  { MODES3(ldp_v32), MODES3(ldp_v64), MODES3(ldp_v128) } } };
		static const uint8_t modes[4] = { M_IMM, M_POST, M_IMM, M_PRE };
		bool load = w >> 22 & 1;
		unsigned rt2 = w >> 10 & 31;
		/* ldpsw has no form without a hint for the cache. */
		if (size == 3 || (size == 1 && !vec && !(w >> 23 & 3))) return false;
		op->a = vec ? (uint8_t)rt  : load ? dst(rt)  : src(rt);
		op->c = vec ? (uint8_t)rt2 : load ? dst(rt2) : src(rt2);
		op->imm = sbits(w, 15, 7) * (vec ? 4 << size : size == 2 ? 8 : 4);
		op->fn  = f[vec][load][size][modes[w >> 23 & 3]];
		return op->fn != NULL;
	}
	if ((w & 0x3a000000) == 0x38000000) {
		static op_fn *const f[4][4][6] = {
			{ MODES(st_8),  MODES(ld_u8),  MODES(ld_s8),  MODES(ld_s8w) },
			{ MODES(st_16), MODES(ld_u16), MODES(ld_s16), MODES(ld_s16w) },
			{ MODES(st_32), MODES(ld_u32), MODES(ld_s32), { NULL } },
			{ MODES(st_64), MODES(ld_u64), { NULL }, { NULL } } };
		static op_fn *const v[5][2][6] = {
			{ MODES(st_v8), MODES(ld_v8) }, { MODES(st_v16), MODES(ld_v16) },
			{ MODES(st_v32), MODES(ld_v32) }, { MODES(st_v64), MODES(ld_v64) },
			{ MODES(st_v128), MODES(ld_v128) } };
		unsigned mode, scale = size;
		if (vec && opc >> 1) {
			if (size) return false;
			scale = 4;
		}
		if (w >> 24 & 1) {
			mode = M_IMM;
			op->imm = (int32_t)((w >> 10 & 0xfff) << scale);
		} else if (w >> 21 & 1) {
			unsigned option = w >> 13 & 7;
			if ((w >> 10 & 3) != 2 || !(option & 2)) return false;
			mode  = option & 1 ? M_REG : option == 2 ? M_UXTW : M_SXTW;
			op->c = src(w >> 16 & 31);
			op->d = w >> 12 & 1 ? (uint8_t)scale : 0;
		} else {
			static const uint8_t modes[4] = { M_IMM, M_POST, 0xff, M_PRE };
			mode = modes[w >> 10 & 3];
			op->imm = sbits(w, 12, 9);
			if (mode == 0xff) return false;		/* ldtr, sttr */
		}
		if (vec) {
			op->a  = (uint8_t)rt;
			op->fn = v[scale][opc & 1][mode];
			return true;
		}
		if (size == 3 && opc == 2) {			/* prfm */
			op->fn = op_nop;
			return mode != M_PRE && mode != M_POST;
		}
		op->a  = opc ? dst(rt) : src(rt);
		op->fn = f[size][opc][mode];
		return op->fn != NULL;
	}
	if ((w & 0xbfbf0000) == 0x0c000000 || (w & 0xbfa00000) == 0x0c800000
	 || (w & 0xbf9f0000) == 0x0d000000 || (w & 0xbf800000) == 0x0d800000) {
		unsigned opcode = w >> 12 & 15, element = w >> 10 & 3;
		if (!(w >> 24 & 1)) {
			if (opcode > 10 || (opcode & 1 && opcode != 7)) return false;
			if (element == 3 && !(w >> 30 & 1) && !(opcode & 2)) return false;
		} else {
			switch (opcode >> 2) {
			case 1: if (element & 1) return false; break;
			case 2: if (element > 1 || (element && opcode & 1)) return false; break;
			case 3: if (opcode & 1 || !(w >> 22 & 1)) return false; break;
			}
		}
		op->imm = (int32_t)w;
		op->fn  = op_structures;
		return true;
	}
	return false;
}

static bool decode_fp(struct op *op, uint32_t w)
{
	/* Try it on registers that nobody uses: simd.c knows best what exists. */
	static __thread struct cpu *scratch;
	unsigned type = w >> 22 & 3;
	if (!scratch) scratch = calloc(1, sizeof *scratch);
	op->a = w & 31;
	op->b = w >> 5 & 31;
	op->c = w >> 16 & 31;
	op->d = w >> 10 & 31;
	op->imm = (int32_t)w;
	if ((w & 0x5e000000) == 0x1e000000 && (w >> 24 != 0x5e)) {
		if (!fp_compute(scratch, w)) return false;
		op->fn = op_fp;
		if (type > 1) return true;
#define PICK(name)	(type ? name##_d : name##_s)
		if ((w & 0xff208000) == 0x1f000000) op->fn = PICK(op_fmadd);
		if ((w & 0xff208000) == 0x1f008000) op->fn = PICK(op_fmsub);
		switch (w & 0xff20fc00) {
		case 0x1e200800: op->fn = PICK(op_fmul); break;
		case 0x1e201800: op->fn = PICK(op_fdiv); break;
		case 0x1e202800: op->fn = PICK(op_fadd); break;
		case 0x1e203800: op->fn = PICK(op_fsub); break;
		case 0x1e202000: if (!(w & 8)) op->fn = PICK(op_fcmp); break;
		}
		if ((w & 0xff3ffc00) == 0x1e204000) op->fn = PICK(op_fmov);
		switch (w & 0xfffffc00) {
		case 0x1e260000: op->fn = op_fmov_ws; op->a = dst(w & 31); break;
		case 0x1e270000: op->fn = op_fmov_sw; break;
		case 0x9e660000: op->fn = op_fmov_xd; op->a = dst(w & 31); break;
		case 0x9e670000: op->fn = op_fmov_dx; break;
		}
		return true;
	}
	if (!simd_compute(scratch->v, scratch->x, w)) return false;
	op->fn = op_simd;
	if ((w & 0x9ff80400) == 0x0f000400) {		/* a constant */
		unsigned cmode = w >> 12 & 15, inv = w >> 29 & 1;
		bool merge = cmode < 12 && cmode & 1;	/* orr, bic */
		if (!merge) {
			op->imm = (int32_t)(inv << 12 | cmode << 8 | (w >> 16 & 7) << 5 | (w >> 5 & 31));
			op->c   = w >> 30 & 1;
			op->fn  = op_vmovi;
		}
		return true;
	}
	switch (w & 0xffe0fc00) {
	case 0x4e20d400: op->fn = op_vfadd; break;
	case 0x4ea0d400: op->fn = op_vfsub; break;
	case 0x6e20dc00: op->fn = op_vfmul; break;
	case 0x4e20cc00: op->fn = op_vfmla; break;
	case 0x0e20c000: op->fn = op_smull; break;
	case 0x4e20c000: op->fn = op_smull2; break;
	case 0x0e60c000: op->fn = op_smull_h; break;
	case 0x4e60c000: op->fn = op_smull2_h; break;
	case 0x0e208000: op->fn = op_smlal; break;
	case 0x4e208000: op->fn = op_smlal2; break;
	case 0x4e809400: op->fn = op_sdot; break;
	case 0x4ea08400: op->fn = op_vadd_s; break;
	case 0x4ee08400: op->fn = op_vadd_d; break;
	case 0x4e201c00: op->fn = op_vand; break;
	case 0x4ea01c00: op->fn = op_vorr; break;
	case 0x6e201c00: op->fn = op_veor; break;
	}
	if ((w & 0xfffffc00) == 0x4e606800) op->fn = op_sadalp;
	if ((w & 0xffc0f400) == 0x4f809000 || (w & 0xffc0f400) == 0x4f801000) {
		op->d  = (uint8_t)((w >> 11 & 1) << 1 | (w >> 21 & 1));
		op->fn = w >> 15 & 1 ? op_vfmul_e : op_vfmla_e;
	}
	return true;
}

/* Registers that are just a field of struct cpu, and who may use them. */
enum { EL1_ONLY, ANY, WITH_FP };
static const struct { unsigned reg, at, who; } fields[] = {
#define F(op0, op1, crn, crm, op2, field, who) \
	{ SYSREG(op0, op1, crn, crm, op2), offsetof(struct cpu, field), who }
	F(3, 0, 13, 0, 4, tpidr_el1, EL1_ONLY),  F(3, 3, 13, 0, 2, tpidr_el0, ANY),
	F(3, 0, 4, 0, 0, spsr, EL1_ONLY),        F(3, 0, 4, 0, 1, elr, EL1_ONLY),
	F(3, 0, 5, 2, 0, esr, EL1_ONLY),         F(3, 0, 6, 0, 0, far, EL1_ONLY),
	F(3, 0, 12, 0, 0, vbar, EL1_ONLY),       F(3, 0, 2, 0, 0, ttbr0, EL1_ONLY),
	F(3, 0, 2, 0, 1, ttbr1, EL1_ONLY),       F(3, 0, 2, 0, 2, tcr, EL1_ONLY),
	F(3, 0, 10, 2, 0, mair, EL1_ONLY),       F(3, 0, 14, 1, 0, cntkctl, EL1_ONLY),
	F(3, 0, 13, 0, 1, contextidr, EL1_ONLY), F(3, 0, 7, 4, 0, par, EL1_ONLY),
	F(3, 3, 4, 4, 0, fpcr, WITH_FP),         F(3, 3, 4, 4, 1, fpsr, WITH_FP),
	F(2, 0, 0, 2, 2, mdscr, EL1_ONLY),
#undef F
};

static bool decode_system(struct op *op, uint32_t w)
{
	unsigned reg = w >> 5 & 0xffff;
	bool read = w >> 21 & 1;
	op->a   = read ? dst(w & 31) : src(w & 31);
	op->imm = (int32_t)w;
	if ((w & 0xfffff01f) == 0xd503201f) {		/* hints */
		op->fn = (w >> 5 & 127) == 3 ? op_wfi : op_nop;
		return true;
	}
	if ((w & 0xfffff01f) == 0xd503301f) {
		unsigned op2 = w >> 5 & 7;
		op->fn = op2 == 2 ? op_clrex : op2 == 6 ? op_nop : op_barrier;
		return op2 == 2 || (op2 >= 4 && op2 <= 6);
	}
	if ((w & 0xfff8f01f) == 0xd500401f) {
		unsigned what = (w >> 16 & 7) << 3 | (w >> 5 & 7);
		op->imm = w >> 8 & 15;
		op->fn  = what == 036 ? op_daifset : what == 037 ? op_daifclr
		        : what == 005 ? op_spsel : NULL;
		return op->fn != NULL;
	}
	if ((w & 0xfff80000) == 0xd5080000) { op->fn = op_sys; return true; }
	if (!(w >> 20 & 1)) return false;
	reg = (w >> 19 & 3) << 14 | (w >> 5 & 0x3fff);
	for (size_t i = 0; i < sizeof fields / sizeof fields[0]; i++)
		if (fields[i].reg == reg) {
			op->imm = (int32_t)fields[i].at;
			op->fn  = fields[i].who == WITH_FP ? read ? op_mrs_fp : op_msr_fp
			        : fields[i].who == ANY ? read ? op_mrs_field0 : op_msr_field0
			        : read ? op_mrs_field : op_msr_field;
			return true;
		}
	op->fn = read ? op_mrs : op_msr;
	if (reg == SYSREG(3, 3, 4, 2, 1)) op->fn = read ? op_mrs_daif : op_msr_daif;
	if (reg == SYSREG(3, 0, 4, 1, 0)) op->fn = read ? op_mrs_sp0 : op_msr_sp0;
	if (reg == SYSREG(3, 3, 14, 0, 2) && read) op->fn = op_cntvct;
	return true;
}

static bool decode_branch(struct op *op, uint32_t w, unsigned offset)
{
	int32_t to;
#define GO(name)	(near ? name##_near : name##_far)
#define TARGET(n)	bool near = (to = (n)) + (int32_t)(offset / 4) >= 0 \
				&& to + (int32_t)(offset / 4) < 1024; op->imm = to
	if ((w & 0x7c000000) == 0x14000000) {
		TARGET(sbits(w, 0, 26));
		op->fn = w >> 31 ? GO(op_bl) : GO(op_b);
		return true;
	}
	if ((w & 0xff000010) == 0x54000000) {
		static op_fn *const nears[16] = {
#define X(cc) op_b_##cc##_near,
			CONDS(X) op_b_al_near
#undef X
		}, *const fars[16] = {
#define X(cc) op_b_##cc##_far,
			CONDS(X) op_b_al_far
#undef X
		};
		TARGET(sbits(w, 5, 19));
		op->fn = near ? nears[w & 15] : fars[w & 15];
		return true;
	}
	if ((w & 0x7e000000) == 0x34000000) {
		TARGET(sbits(w, 5, 19));
		op->a  = src(w & 31);
		op->fn = w >> 24 & 1 ? w >> 31 ? GO(op_cbnz) : GO(op_cbnz32)
		                     : w >> 31 ? GO(op_cbz) : GO(op_cbz32);
		return true;
	}
	if ((w & 0x7e000000) == 0x36000000) {
		TARGET(sbits(w, 5, 14));
		op->a  = src(w & 31);
		op->b  = (uint8_t)((w >> 31) << 5 | (w >> 19 & 31));
		op->fn = w >> 24 & 1 ? GO(op_tbnz) : GO(op_tbz);
		return true;
	}
	op->b = src(w >> 5 & 31);
	switch (w & 0xfffffc1f) {
	case 0xd61f0000: op->fn = op_br;  return true;
	case 0xd63f0000: op->fn = op_blr; return true;
	case 0xd65f0000: op->fn = op_br;  return true;	/* ret */
	}
	if (w == 0xd69f03e0) { op->fn = op_eret; return true; }
	op->imm = w >> 5 & 0xffff;
	switch (w & 0xffe0001f) {
	case 0xd4000001: op->fn = op_svc; return true;
	case 0xd4000002: case 0xd4000003: op->fn = op_psci; return true;
	case 0xd4200000: op->fn = op_brk; return true;
	}
	if ((w & 0xffc00000) == 0xd5000000) return decode_system(op, w);
	return false;
}

static void decode(struct op *op, uint32_t w, unsigned offset)
{
	bool ok = false;
	*op = (struct op){ 0 };
	switch (w >> 25 & 15) {
	case 8: case 9:                    ok = decode_immediate(op, w, offset); break;
	case 10: case 11:                  ok = decode_branch(op, w, offset); break;
	case 4: case 6: case 12: case 14:  ok = decode_memory(op, w, offset); break;
	case 5: case 13:                   ok = decode_register(op, w); break;
	case 7: case 15:                   ok = decode_fp(op, w); break;
	}
	if (!ok) *op = (struct op){ .fn = op_undefined, .imm = (int32_t)w };
}

/* What a page of code is full of at first. */
OP(op_decode)
{
	struct op *op = (struct op *)o;
	unsigned at = (unsigned)(op - s->page->ops);
	const uint32_t *code = s->page->code + at;
	decode(op, code[0], at * 4);

	unsigned kind = op->fn == op_subs32 ? 1 : op->fn == op_subs ? 2
	              : op->fn == op_subsi32 ? 3 : op->fn == op_subsi ? 4 : 0;
	if (kind && op->a == REG_TRASH && at < 1023 && (code[1] & 0xff000010) == 0x54000000) {
		int32_t to = (int32_t)at + 1 + sbits(code[1], 5, 19);
		op_fn *both = fused[kind - 1][code[1] & 15];
		if (both && to >= 0 && to < 1024) {
			if (op[1].fn == op_decode) decode(op + 1, code[1], at * 4 + 4);
			op->fn = both;
		}
	}
	RUN(o);
}

/* For a check of whole files: which instructions are not known here? */
unsigned decode_unknown(const uint32_t *code, size_t n, void (*tell)(size_t, uint32_t))
{
	unsigned count = 0;
	make_tables();
	for (size_t i = 0; i < n; i++) {
		struct op op;
		decode(&op, code[i], 0);
		if (op.fn != op_undefined) continue;
		tell(i, code[i]);
		count++;
	}
	return count;
}

/* ---- the CPU as a whole -------------------------------------------- */

static void code_clear(struct cpu *s)
{
	for (unsigned i = 0; i < s->pool_used; i++)
		s->by_pfn[(s->pool[i]->pa - RAM_BASE) / PAGE] = NULL;
	s->pool_used = 0;
	for (int el = 0; el < 2; el++)
		for (int i = 0; i < ITLB_SIZE; i++)
			s->itlbs[el][i].tag = NO_PAGE;
}

static struct page *code_page(struct cpu *s, uint64_t pa, const uint32_t *code)
{
	struct page **slot = &s->by_pfn[(pa - RAM_BASE) / PAGE];
	if (*slot) return *slot;
	if (s->pool_used == s->pool_size) code_clear(s);
	struct page **place = &s->pool[s->pool_used];
	if (!*place && !(*place = malloc(sizeof **place))) abort();
	s->pool_used++;
	struct page *p = *slot = *place;
	p->code = code;
	p->pa   = pa;
	for (unsigned i = 0; i < PAGE / 4; i++) p->ops[i].fn = op_decode;
	p->ops[PAGE / 4].fn = op_page_end;
	return p;
}

/* The op at s->pc, or NULL after an exception. */
static const struct op *find(struct cpu *s)
{
	uint64_t va = s->pc, page_va = va & ~(PAGE - 1);
	if (va & 3) {
		raise_sync(s, ESR(0x22, 0), va, va);
		return NULL;
	}
	struct itlbe *e = &s->itlb[va / PAGE % ITLB_SIZE];
	if (e->tag != page_va) {
		uint8_t *host = mem_host(s, va, 4, EXEC);
		if (!host) return NULL;
		host -= va % PAGE;
		struct page *p = code_page(s, RAM_BASE + (uint64_t)(host - machine.ram),
		                           (const uint32_t *)host);
		*e = (struct itlbe){ page_va, p };
	}
	s->page    = e->page;
	s->page_va = page_va;
	return &s->page->ops[va / 4 % 1024];
}

void cpu_kick(struct cpu *s)
{
	__atomic_store_n(&s->attention, 1, __ATOMIC_SEQ_CST);
}

static void flush_now(struct cpu *s)
{
	int what = __atomic_exchange_n(&s->flush, 0, __ATOMIC_SEQ_CST);
	if (what & FLUSH_TLB)  tlb_clear(s);
	if (what & FLUSH_CODE) code_clear(s);
}

/* Returns when all CPUs have done it, or will before their next instruction. */
void cpu_flush(struct cpu *s, int what, bool everywhere)
{
	__atomic_or_fetch(&s->flush, what, __ATOMIC_SEQ_CST);
	flush_now(s);
	for (unsigned i = 0; everywhere && i < machine.ncpus; i++) {
		struct cpu *t = machine.cpus[i];
		if (t == s || !__atomic_load_n(&t->on, __ATOMIC_SEQ_CST)) continue;
		__atomic_or_fetch(&t->flush, what, __ATOMIC_SEQ_CST);
		cpu_kick(t);
		while (__atomic_load_n(&t->flush, __ATOMIC_SEQ_CST)
		    && !__atomic_load_n(&t->idle, __ATOMIC_SEQ_CST)
		    && !__atomic_load_n(&machine.stop, __ATOMIC_SEQ_CST)) {
			flush_now(s);		/* it may be waiting for us */
			sched_yield();
		}
	}
}

void cpu_run(struct cpu *s)
{
	for (;;) {
		if (__atomic_load_n(&s->attention, __ATOMIC_SEQ_CST)) {
			__atomic_store_n(&s->attention, 0, __ATOMIC_SEQ_CST);
			if (__atomic_load_n(&machine.stop, __ATOMIC_SEQ_CST)) return;
			if (__atomic_load_n(&s->flush, __ATOMIC_SEQ_CST)) flush_now(s);
			s->irq_later = 0;
			if (irq_waiting(s)) {
				if (s->daif & 0x80) s->irq_later = 1;
				else raise_irq(s);
			}
		}
		const struct op *o = find(s);
		if (o) o->fn(s, o);
	}
}

void cpu_free(struct cpu *s)
{
	for (unsigned i = 0; i < s->pool_size; i++) free(s->pool[i]);
	free(s->pool);
	free(s->by_pfn);
	pthread_cond_destroy(&s->wake);
	free(s);
}

struct cpu *cpu_new(unsigned id)
{
	struct cpu *s = calloc(1, sizeof *s);
	if (!s) abort();
	if (!masks[0]) make_tables();
	s->id    = id;
	s->el    = 1;
	s->spsel = 1;
	s->daif  = 0x3c0;
	s->sctlr = 0x00c50838;		/* as a Cortex-A72 starts */
	s->pool_size = 1024;
	s->pool   = calloc(s->pool_size, sizeof *s->pool);
	s->by_pfn = calloc(machine.ram_size / PAGE, sizeof *s->by_pfn);
	if (!s->pool || !s->by_pfn) abort();
	pthread_cond_init(&s->wake, NULL);
	tlb_clear(s);
	set_mode(s, 1, 1);
	return s;
}
