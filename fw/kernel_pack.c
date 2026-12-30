/* "Packed-load 2x3" in the paper: weights and inputs are interleaved so that one multi-register load fetches three input words.
 *   weights  f0 g0 f2 g2 | f1 g1 f3 g3 as int8 for each pair of filters f, g, written offline by tools/gen_nets.py; one LDR per half-step
 *   inputs   a02 b02 c02 | a13 b13 c13 as int16 for three positions a, b, c, written at run time by expand3(); one three-word LDM per half-step
 * inner3() is that loop. inner() and expand() are the same layout with two positions, used for the one, two or four positions left at the end.
 * -DSPLIT replaces every multi-word load by single LDRs: same words, registers and arithmetic (Table 3). */
#include <string.h>
#include "arm_nnfunctions.h"
#include "arm_nnsupportfunctions.h"
#include "kernel_pack.h"
typedef struct { const int8_t *w; const uint32_t *x, *endm, *end; int32_t fa, fb, ga, gb; } in_t;
#define S(w, a, b, f, g) "smlad " f ", " w ", " a ", " f "\n smlad " g ", " w ", " b ", " g "\n "
#ifdef SPLIT   /* ablation: the same words, registers and arithmetic, one load per word */
#define LW2 "ldr.w r8, [r0], #4\n ldr.w r9, [r0], #4\n "
#define LX4(a, b, c, d) "ldr.w " a ", [r1], #4\n ldr.w " b ", [r1], #4\n ldr.w " c ", [r1], #4\n ldr.w " d ", [r1], #4\n "
#else
#define LW2 "ldrd r8, r9, [r0], #8\n "
#define LX4(a, b, c, d) "ldmia r1!, {" a ", " b ", " c ", " d "}\n "
#endif
#define IT LW2 LX4("r3", "r11", "r12", "lr") "sxtb16 r10, r8, ror #8\n sxtb16 r8, r8\n " \
    S("r8", "r3", "r11", "r4", "r5") S("r10", "r3", "r11", "r6", "r7") \
    "sxtb16 r10, r9, ror #8\n sxtb16 r8, r9\n " S("r8", "r12", "lr", "r4", "r5") S("r10", "r12", "lr", "r6", "r7")
#define WB 8
__attribute__((naked, aligned(16), noinline, noipa)) static void inner(in_t *p)
{
    __asm volatile("push {r0, r4-r11, lr}\n ldmia r0, {r0-r7}\n vmov s0, r2\n vmov s1, r3\n cmp r1, r2\n beq 2f\n .balign 16\n"
        "1: " IT IT IT IT "vmov r2, s0\n cmp r1, r2\n bne 1b\n"
        "2: vmov r2, s1\n cmp r1, r2\n beq 4f\n .balign 16\n"
        "3: " IT "vmov r2, s1\n cmp r1, r2\n bne 3b\n"
        "4: ldr r0, [sp]\n adds r0, #16\n stmia r0, {r4-r7}\n pop {r0, r4-r11, pc}" ::: "memory", "cc");
}
typedef struct { const int8_t *w; const uint32_t *x, *endm, *end; int32_t s[6]; } in3_t;
#ifdef SPLIT
#define LX3 "ldr.w r11, [r1], #4\n ldr.w r12, [r1], #4\n ldr.w lr, [r1], #4\n "
#else
#define LX3 "ldmia r1!, {r11, r12, lr}\n "
#endif
#define H3 "ldr.w r3, [r0], #4\n " LX3 "sxtb16 r10, r3, ror #8\n sxtb16 r3, r3\n smlad r4, r3, r11, r4\n smlad r5, r3, r12, r5\n smlad r6, r3, lr, r6\n " \
    "smlad r7, r10, r11, r7\n smlad r8, r10, r12, r8\n smlad r9, r10, lr, r9\n "
__attribute__((naked, aligned(16), noinline, noipa)) static void inner3(in3_t *p)
{
    __asm volatile("push {r0, r4-r11, lr}\n ldmia r0, {r0-r9}\n vmov s1, r3\n cmp r1, r2\n beq 2f\n .balign 16\n"
        "1: " H3 H3 H3 H3 H3 H3 H3 H3 "cmp r1, r2\n bne 1b\n 2: vmov r2, s1\n cmp r1, r2\n beq 4f\n .balign 16\n"
        "3: " H3 H3 "cmp r1, r2\n bne 3b\n 4: ldr r3, [sp]\n adds r3, #16\n stmia r3, {r4-r9}\n pop {r0, r4-r11, pc}" ::: "memory", "cc");
}
static int8_t padv[512] __attribute__((aligned(8)));   /* padding samples, equal to minus the input offset */
static inline uint32_t *expand3(uint32_t *x, const int8_t *a, const int8_t *b, const int8_t *c, uint32_t o, int n)
{
    for (; n > 0; n -= 4) {
        uint32_t u, v, w; memcpy(&u, a, 4); memcpy(&v, b, 4); memcpy(&w, c, 4); a += 4; b += 4; c += 4;
        register uint32_t p __asm("r4") = SXTAB16(o, u); register uint32_t q __asm("r5") = SXTAB16(o, v); register uint32_t r __asm("r8") = SXTAB16(o, w);
        __asm volatile("stmia %0!, {%1, %2, %3}" : "+r"(x) : "r"(p), "r"(q), "r"(r) : "memory");
        p = SXTAB16(o, ROR(u, 8)); q = SXTAB16(o, ROR(v, 8)); r = SXTAB16(o, ROR(w, 8));
        __asm volatile("stmia %0!, {%1, %2, %3}" : "+r"(x) : "r"(p), "r"(q), "r"(r) : "memory");
    }
    return x;
}
static const int8_t zeros[512] __attribute__((aligned(8)));
/* expand n bytes of two columns into interleaved int16 pairs; an absent (padding) source reads zeros with offset 0 */
static inline uint32_t *expand(uint32_t *x, const int8_t *a, const int8_t *b, uint32_t oa, uint32_t ob, int n)
{
    for (; n > 0; n -= 4) {
        uint32_t u, v; memcpy(&u, a, 4); memcpy(&v, b, 4); a += 4; b += 4;
        /* STM stores in register-number order, so the registers must be fixed */
        register uint32_t p __asm("r4") = SXTAB16(oa, u); register uint32_t q __asm("r5") = SXTAB16(ob, v);
        register uint32_t r __asm("r8") = SXTAB16(oa, ROR(u, 8)); register uint32_t s __asm("r9") = SXTAB16(ob, ROR(v, 8));
        __asm volatile("stmia %0!, {%1, %2, %3, %4}" : "+r"(x) : "r"(p), "r"(q), "r"(r), "r"(s) : "memory");
    }
    return x;
}
int pack_conv(const pconv_t *c, const int8_t *in, const int8_t *w, const int32_t *bias, const int32_t *mul, const int32_t *sh,
              int8_t *out, void *scratch)
{
    const int C = c->C, Co = c->Co, cols = c->kh * c->kw * C, pc = (cols + 3) & ~3, N = c->oh * c->ow;
    uint32_t *buf = scratch; int8_t *pat = (int8_t *)(buf + pc);
    const uint32_t off = (uint32_t)(c->in_off & 0xFFFF) * 0x10001u;
    const int direct = !(C & 3);
    int n = 0;
    memset(padv, -c->in_off, C);
    for (; N - n >= 3 && N - n != 4; n += 3) {
        int X[3], Y[3]; uint32_t *x = buf; int8_t *q = (int8_t *)(buf + pc / 2 * 3);
        for (int j = 0; j < 3; j++) { Y[j] = (n + j) / c->ow * c->sh - c->ph; X[j] = (n + j) % c->ow * c->sw - c->pw; }
        for (int i = 0; i < c->kh; i++) {
            const int8_t *S[3]; int R[3], in_all = direct && c->dw == 1;
            for (int j = 0; j < 3; j++) { R[j] = (unsigned)(Y[j] + i) < (unsigned)c->ih; S[j] = in + ((Y[j] + i) * c->iw + X[j]) * C; in_all &= R[j] && X[j] >= 0 && X[j] + c->kw <= c->iw; }
            if (in_all) { x = expand3(x, S[0], S[1], S[2], off, c->kw * C); continue; }
            for (int t = 0; t < c->kw; t++) {
                const int8_t *T[3];
                for (int j = 0; j < 3; j++) { const int xx = X[j] + t * c->dw; T[j] = R[j] && (unsigned)xx < (unsigned)c->iw ? S[j] + t * c->dw * C : padv; }
                if (direct) x = expand3(x, T[0], T[1], T[2], off, C);
                else { for (int j = 0; j < 3; j++) memcpy(q + j * pc, T[j], C); q += C; }
            }
        }
        if (!direct) { q = (int8_t *)(buf + pc / 2 * 3); expand3(buf, q, q + pc, q + 2 * pc, off, pc); }
        int8_t *o0 = out + n * Co; const int8_t *W = w;
        for (int o = 0; o < Co; o += 2, W += pc / 4 * WB) {
            const int last = o + 1 == Co, g = last ? 0 : bias[o + 1];
            in3_t s = {W, buf, buf + (pc & ~15) / 2 * 3, buf + pc / 2 * 3, {bias[o], bias[o], bias[o], g, g, g}};
            inner3(&s);
            for (int j = 0; j < 3; j++) for (int e = 0; e < 2 - last; e++) {
                int32_t t = arm_nn_requantize(s.s[3 * e + j], mul[o + e], sh[o + e]) + c->out_off; t = MAX(t, c->lo); o0[j * Co + o + e] = (int8_t)MIN(t, c->hi);
            }
        }
    }
    for (; n < N; n += 2) {
        const int m = n + 1 < N ? n + 1 : n;
        const int ya = n / c->ow * c->sh - c->ph, xa = n % c->ow * c->sw - c->pw, yb = m / c->ow * c->sh - c->ph, xb = m % c->ow * c->sw - c->pw;
        uint32_t *x = buf; int8_t *q = pat;
        for (int i = 0; i < c->kh; i++) {
            const int ra = (unsigned)(ya + i) < (unsigned)c->ih, rb = (unsigned)(yb + i) < (unsigned)c->ih;
            const int8_t *A = in + ((ya + i) * c->iw + xa) * C, *B = in + ((yb + i) * c->iw + xb) * C;
            if (direct && c->dw == 1 && ra && rb && xa >= 0 && xb >= 0 && xa + c->kw <= c->iw && xb + c->kw <= c->iw) {
                x = expand(x, A, B, off, off, c->kw * C); continue;
            }
            for (int j = 0; j < c->kw; j++) {
                const int va = ra && (unsigned)(xa + j * c->dw) < (unsigned)c->iw, vb = rb && (unsigned)(xb + j * c->dw) < (unsigned)c->iw;
                const int8_t *a = A + j * c->dw * C, *b = B + j * c->dw * C;
                if (direct) x = expand(x, va ? a : zeros, vb ? b : zeros, va ? off : 0, vb ? off : 0, C);
                else {
                    if (va) memcpy(q, a, C); else memset(q, -c->in_off, C);
                    if (vb) memcpy(q + pc, b, C); else memset(q + pc, -c->in_off, C);
                    q += C;
                }
            }
        }
        if (!direct) expand(buf, pat, pat + pc, off, off, pc);
        int8_t *oa = out + n * Co, *ob = out + m * Co; const int8_t *W = w;
        for (int o = 0; o < Co; o += 2, W += pc / 4 * WB) {
            const int last = o + 1 == Co;
            in_t s = {W, buf, buf + (pc & ~15), buf + pc, bias[o], bias[o], last ? 0 : bias[o + 1], last ? 0 : bias[o + 1]};
            inner(&s);
#define Q(v, i) ({ int32_t t = arm_nn_requantize(v, mul[i], sh[i]) + c->out_off; t = MAX(t, c->lo); (int8_t)MIN(t, c->hi); })
            ob[o] = Q(s.fb, o); oa[o] = Q(s.fa, o);
            if (!last) { ob[o + 1] = Q(s.gb, o + 1); oa[o + 1] = Q(s.ga, o + 1); }
        }
    }
    return 0;
}
