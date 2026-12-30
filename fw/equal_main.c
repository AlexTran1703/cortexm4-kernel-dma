/* Random shapes, offsets, strides, dilations and odd channel counts; fw/kernel_pack.c must equal CMSIS-NN byte for byte. */
#define PROBE
#include "main.c"
#include "arm_nnsupportfunctions.h"
__attribute__((section(".results"))) volatile struct { uint32_t magic, done, fail, skipped, seen[20]; } T;
static uint32_t sd = 12345; static int rnd(int a, int b) { sd = sd * 1664525u + 1013904223u; return a + (int)((sd >> 12) % (uint32_t)(b - a + 1)); }
static int8_t *I8 = (int8_t *)W, *W8 = (int8_t *)W + 8192, *PK = (int8_t *)W + 24576;
static int32_t bi[40], mu[40], sf[40];
int main(void)
{
    init(); art(2); memset((void *)&T, 0, sizeof T); T.magic = 0xCA1F5E1F;
    for (int t = 0; t < 4000; t++) {
        int two = rnd(0, 2) == 0, kw = rnd(1, two ? 3 : 7), kh = two ? kw : 1, C = rnd(1, 24), Co = rnd(1, 33), s = rnd(1, 3), d = two ? 1 : rnd(1, 4);
        int iw = rnd(1, 14), ih = two ? iw : 1, cols = kh * kw * C, pc = (cols + 3) & ~3;
        int ow = (iw + s - 1) / s, oh = two ? ow : 1, pw = MAX(0, ((ow - 1) * s + (kw - 1) * d + 1 - iw) / 2), ph = two ? pw : 0;
        if (cols * Co > 16000 || 9 * pc + 16 > (int)sizeof scratch || (Co + 1) * pc * PACK / 8 > 32000 || C * iw * ih > 8192 || Co * ow * oh > 8000) { T.skipped++; continue; }
        pconv_t c = {ih, iw, C, oh, ow, Co, kh, kw, s, s, ph, pw, d, rnd(-127, 128), rnd(-128, 127), rnd(-128, 0), rnd(1, 127)};
        for (int i = 0; i < C * iw * ih; i++) I8[i] = rnd(-128, 127);
        for (int i = 0; i < cols * Co; i++) W8[i] = rnd(-127, 127);
        for (int i = 0; i < Co; i++) { bi[i] = rnd(-5000, 5000); mu[i] = (1 << 30) + rnd(0, 1 << 20) * 1000; sf[i] = -rnd(6, 11); }
        int8_t *p = PK; static const int tap[4] = {0, 2, 1, 3};
        for (int o = 0; o < Co; o += 2) for (int g = 0; g < pc; g += 4) for (int h = 0; h < 2; h++)
            for (int a = 0; a < 2; a++) for (int b = 0; b < 2; b++) {
                int f = o + (PACK == 8 ? b : a), k = g + tap[2 * h + (PACK == 8 ? a : b)], v = f < Co && k < cols ? W8[f * cols + k] : 0;
                if (PACK == 8) *p++ = v; else { *(int16_t *)p = v; p += 2; }
            }
        cmsis_nn_context ctx = {scratch, sizeof scratch};
        cmsis_nn_conv_params P = {c.in_off, c.out_off, {s, s}, {pw, ph}, {d, 1}, {c.lo, c.hi}};
        cmsis_nn_per_channel_quant_params q = {mu, sf};
        cmsis_nn_dims id = {1, ih, iw, C}, fd = {Co, kh, kw, C}, bd = {1, 1, 1, Co}, od = {1, oh, ow, Co};
        memset(act[0], 85, 8200); memset(act[1], 85, 8200);
        int e = arm_convolve_wrapper_s8(&ctx, &P, &q, &id, I8, &fd, W8, &bd, bi, &od, act[0]);
        pack_conv(&c, I8, PK, bi, mu, sf, act[1], scratch);
        if (e || memcmp(act[0], act[1], 8200)) { if (!T.fail) { int v[] = {t, e, ih, iw, C, oh, ow, Co, kh, kw, s, d, pw, c.in_off}; for (int i = 0; i < 14; i++) T.seen[i] = v[i]; } T.fail++; }
        T.done++;
    }
    T.magic = 0xCA1F0411; for (;;) {}
}
