/* Our re-implementation of the 2x3 lowering microkernel of Macia-Lillo et al., IEEE IoT-J 2024, Sec. IV-A (no code of theirs was used); "Reuse-2x3" in the paper.
 * As described there: two pointers only, the row length k as a literal in the instructions (one function per k), three input columns.
 * Replaces arm_convolve_s8, so the library still decides which layers use it.
 * Ours, not theirs: hand-written assembly, 4x unrolling (as in kernel_pack.c) and, for channel counts that are multiples of 4, unpacking without a byte copy. */
#include <string.h>
#include "arm_nnfunctions.h"
#include "arm_nnsupportfunctions.h"
typedef struct { const int8_t *a; const int16_t *b, *endm, *end; int32_t s[6]; } m23_t;   /* f0 f1 f2 g0 g1 g2 */
#define HALF(f, g, b1, b2) "ldr.w lr, [r1, #" b1 "]\n smlad r5, " f ", lr, r5\n smlad r8, " g ", lr, r8\n " \
    "ldr.w lr, [r1, #" b2 "]\n smlad r6, " f ", lr, r6\n smlad r9, " g ", lr, r9\n ldr.w lr, [r1], #4\n smlad r4, " f ", lr, r4\n smlad r7, " g ", lr, r7\n "
#define IT(k, b1, b2) "ldr.w r10, [r0, #" k "]\n ldr.w r3, [r0], #4\n sxtb16 r11, r3, ror #8\n sxtb16 r3, r3\n sxtb16 r12, r10, ror #8\n sxtb16 r10, r10\n " \
    HALF("r3", "r10", b1, b2) HALF("r11", "r12", b1, b2)
#define IS(k) IT(#k, "(2*((" #k "+3)&~3))", "(4*((" #k "+3)&~3))")
#define KERN(k) __attribute__((naked, aligned(16), noinline, noipa)) static void m23_##k(m23_t *p) { __asm volatile( \
    "push {r0, r4-r11, lr}\n ldmia r0, {r0-r9}\n vmov s1, r3\n cmp r1, r2\n beq 2f\n .balign 16\n 1: " IS(k) IS(k) IS(k) IS(k) "cmp r1, r2\n bne 1b\n" \
    "2: vmov r2, s1\n cmp r1, r2\n beq 4f\n .balign 16\n 3: " IS(k) "cmp r1, r2\n bne 3b\n" \
    "4: ldr r3, [sp]\n adds r3, #16\n stmia r3, {r4-r9}\n pop {r0, r4-r11, pc}" ::: "memory", "cc"); }
#ifdef TEST23   /* random test: many lengths, aligned and not */
#define KS(X) X(4) X(5) X(6) X(7) X(8) X(9) X(10) X(12) X(14) X(15) X(16) X(18) X(20) X(21) X(24) X(27) X(28) X(30) X(32) X(33) X(35) X(36) X(40) X(42) X(45) X(48) \
    X(49) X(50) X(54) X(56) X(60) X(63) X(64) X(66) X(70) X(72) X(80) X(84) X(90) X(96) X(99) X(100) X(108) X(110) X(120) X(126) X(140) X(144) X(154) X(160) X(168) X(180) X(192)
#else           /* the lengths that occur in the measured networks; other lengths use the library: add those of any new network here */
#define KS(X) X(7) X(9) X(12) X(16) X(21) X(27) X(32) X(42) X(45) X(63) X(72) X(80) X(84) X(96) X(144) X(160) X(168) X(192) X(288) X(320) X(384) X(576) X(640)
#endif
KS(KERN)
typedef void (*m23_f)(m23_t *);
#define CASE(k) case k: return m23_##k;
static m23_f pick(int k) { switch (k) { KS(CASE) default: return 0; } }
volatile uint32_t n23;                       /* layers that used the 2x3 kernel */
static inline int8_t rq(int32_t v, int32_t m, int32_t s, int32_t o, int32_t lo, int32_t hi) { v = arm_nn_requantize(v, m, s) + o; v = MAX(v, lo); return (int8_t)MIN(v, hi); }
arm_cmsis_nn_status arm_convolve_s8(const cmsis_nn_context *ctx, const cmsis_nn_conv_params *P, const cmsis_nn_per_channel_quant_params *q,
    const cmsis_nn_dims *id, const int8_t *in, const cmsis_nn_dims *fd, const int8_t *w, const cmsis_nn_dims *bd, const int32_t *bias,
    const cmsis_nn_dims *ud, const cmsis_nn_dims *od, int8_t *out)
{
    (void)bd;
    const int C = id->c, Co = od->c, k = fd->h * fd->w * C, ak = (k + 3) & ~3, N = od->h * od->w, iw = id->w, ih = id->h;
    const int32_t lo = P->activation.min, hi = P->activation.max, oo = P->output_offset; const int16_t off = P->input_offset;
    if (ud || fd->c != C) return ARM_CMSIS_NN_NO_IMPL_ERROR;
    int16_t *B = ctx->buf; int8_t *pat = (int8_t *)(B + 3 * ak); const m23_f f = pick(k); if (f) n23++;
    const int direct = !(C & 3);
    for (int n = 0; n < N;) {
        const int left = N - n, g = f && left >= 3 && left != 4 ? 3 : left >= 2 ? 2 : 1;
        for (int j = 0; j < g; j++) {
            const int y0 = (n + j) / od->w * P->stride.h - P->padding.h, x0 = (n + j) % od->w * P->stride.w - P->padding.w;
            int8_t *p = pat; int16_t *b = B + j * ak;
            for (int y = 0; y < fd->h; y++) {
                const int yy = y0 + y * P->dilation.h, ry = (unsigned)yy < (unsigned)ih; const int8_t *row = in + yy * iw * C;
                if (direct && ry && P->dilation.w == 1 && x0 >= 0 && x0 + fd->w <= iw) { arm_s8_to_s16_unordered_with_offset(row + x0 * C, b, fd->w * C, off); b += fd->w * C; continue; }
                for (int x = 0; x < fd->w; x++) {
                    const int xx = x0 + x * P->dilation.w, ok = ry && (unsigned)xx < (unsigned)iw;
                    if (direct) { if (ok) arm_s8_to_s16_unordered_with_offset(row + xx * C, b, C, off); else memset(b, 0, 2 * C); b += C; }
                    else { if (ok) arm_memcpy_s8(p, row + xx * C, C); else arm_memset_s8(p, -off, C); p += C; }
                }
            }
            if (!direct) arm_s8_to_s16_unordered_with_offset(pat, B + j * ak, k, off);
        }
        int8_t *o = out + n * Co;
        if (g == 1) memcpy(B + ak, B, 2 * ak);
        if (g < 3) {                         /* one or two columns left: the library's 2x2 kernel */
            int8_t *d = o; if (g == 1) d = pat;
            if (g == 1) for (int c = 0; c < Co; c++) {
                int32_t s = bias ? bias[c] : 0; const int8_t *a = w + c * k; const int16_t *b = B; int i = 0;
                for (; i + 4 <= k; i += 4) { int32_t u, v; a = read_and_pad_reordered(a, &u, &v); s = SMLAD(u, arm_nn_read_q15x2_ia(&b), s); s = SMLAD(v, arm_nn_read_q15x2_ia(&b), s); }
                for (; i < k; i++) s += *a++ * *b++;
                o[c] = rq(s, q->multiplier[c], q->shift[c], oo, lo, hi);
            } else arm_nn_mat_mult_kernel_s8_s16(w, B, Co, q->shift, q->multiplier, oo, lo, hi, k, ak, bias, d);
            n += g; continue;
        }
        const int k4 = k & ~3, k16 = k & ~15;
        for (int c = 0; c < Co; c += 2) {
            const int last = c + 1 == Co; const int8_t *a = w + c * k, *a1 = last ? a : a + k; const int32_t bf = bias ? bias[c] : 0, bg = bias && !last ? bias[c + 1] : 0;
            m23_t s = {a, B, B + k16, B + k4, {bf, bf, bf, bg, bg, bg}};
            if (!last) f(&s);
            else for (int j = 0; j < 3; j++) for (int i = 0; i < k4; i += 4) {
                int32_t u, v; const int16_t *b = B + j * ak + i; read_and_pad_reordered(a + i, &u, &v); s.s[j] = SMLAD(u, arm_nn_read_q15x2_ia(&b), s.s[j]); s.s[j] = SMLAD(v, arm_nn_read_q15x2_ia(&b), s.s[j]);
            }
            for (int i = k4; i < k; i++) for (int j = 0; j < 3; j++) { const int32_t b = B[j * ak + i]; s.s[j] += a[i] * b; s.s[3 + j] += a1[i] * b; }
            for (int j = 0; j < 3; j++) {
                o[j * Co + c] = rq(s.s[j], q->multiplier[c], q->shift[c], oo, lo, hi);
                if (!last) o[j * Co + c + 1] = rq(s.s[3 + j], q->multiplier[c + 1], q->shift[c + 1], oo, lo, hi);
            }
        }
        n += 3;
    }
    return ARM_CMSIS_NN_SUCCESS;
}
