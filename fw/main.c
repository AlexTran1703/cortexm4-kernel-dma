/* Inference latency under DMA traffic on the STM32F411 (single SRAM bank, 100 MHz, 3 Flash wait states).
 * One image = one kernel (link time) x one experiment (compile time):
 *   default  stress copies    -DIOX=1..3  equal useful I/O, io_main.c    -DSCEN  streams one by one, scen_main.c    -DWELL  2-D image network
 * -DPROBE leaves main() out: probe_main.c, equal_main.c and stai_main.c include this file for the set-up and traffic code.
 * Each configuration of CFG runs with weights in Flash (w_sram 0) and in SRAM (1); tools/run.py reads the results R over SWD.
 * A few traffic modes and fields are not used by any experiment. They stay so that the images equal the measured ones byte for byte. */
#include <string.h>
#include "arm_nnfunctions.h"
#include "nets.h"
#ifdef PACK
#include "kernel_pack.h"
#endif
#define REG(a) (*(volatile uint32_t *)(a))
#define ACR   REG(0x40023C00)
#define DMA2  0x40026400u
#define S0    (DMA2 + 0x10u)
#define S5    (DMA2 + 0x10u + 0x18u * 5)
#define CYC   REG(0xE0001004)
enum { T_IDLE, T_PACED, T_S2S, T_S2P, T_F2P, T_F2S, T_DUTY, T_BURST, T_APP, T_ACQ, T_POLL, T_DISP, T_WEAR, T_SCEN };
typedef struct { uint8_t w_sram, alias, art, traffic; uint32_t period; } cfg_t;
/* alias: read SRAM through address 0. art: Flash accelerator, 0 off, 1 prefetch + instruction cache, 2 all on. period: parameter of the traffic */
static const cfg_t CFG[] = {
#ifdef IOX   /* same useful I/O, different DMA settings, see io_main.c */
#define P2(per) {0,0,2,T_SCEN,per},{1,0,2,T_SCEN,per}
#if IOX == 1
#define P8(cyc) P2((cyc)<<8|0), P2((cyc)<<8|1), P2((cyc)<<8|2), P2((cyc)<<8|3), P2((cyc)<<8|4), P2((cyc)<<8|5), P2((cyc)<<8|6), P2((cyc)<<8|7)
    P2(15), P8(81920), P8(40960), P8(20480),
#elif IOX == 2
    P2(15), P2(8<<8|1), P2(8<<8|1|16), P2(8<<8|1|32), P2(2), P2(2|16), P2(2|32), P2(8<<8|3), P2(8<<8|3|16), P2(8<<8|3|32),
    P2(9<<8|1), P2(9<<8|1|16), P2(9<<8|1|32), P2(11<<8|1), P2(11<<8|1|16), P2(11<<8|1|32), P2(16<<8|1), P2(16<<8|1|16), P2(16<<8|1|32),
#else   /* packing of peripheral streams (0, 1, 2) and shape of the refill copy */
    P2(15), P2(0<<4|2<<8), P2(1<<4|2<<8), P2(1<<4|3<<8), P2(1<<4|6<<8), P2(0<<4|0<<8),
#endif
#elif defined SCEN   /* standard workloads, see scen_main.c: ACQ 1, SDIO 2, SDSPI 4, BLE 8, LCD 16, COPY 32 */
#define P2(m) {0,0,2,T_SCEN,m},{1,0,2,T_SCEN,m}
    P2(0), P2(1), P2(1|2), P2(1|4), P2(1|8), P2(1|16), P2(1|2|8|16), P2(32),
#elif defined WELL   /* 2-D image network, weights in Flash only (too large for SRAM) */
    {0,0,2,T_IDLE,0},{0,0,2,T_S2S,0},{0,0,2,T_BURST,0},{0,0,2,T_APP,8},{0,0,2,T_DISP,0},
#else
#define P2(t, per) {0,0,2,t,per},{1,0,2,t,per}
    P2(T_IDLE,0), P2(T_DUTY,25), P2(T_DUTY,50), P2(T_DUTY,75), P2(T_S2S,0), P2(T_BURST,0),
#endif
};
#define N_CFG (sizeof CFG / sizeof CFG[0])
#define MAXL 16
#ifdef IOX
#ifndef REPS
#define REPS (IOX == 3 ? 200 : 3)
#endif
#elif defined SCEN
#define REPS 300
#else
#define REPS 3
#endif
typedef struct {
    uint32_t magic, ready, ack, n_cfg, reps, fault;
    cfg_t cfg[N_CFG];
    struct { uint32_t tot_min, tot_max, tot_sum, hash, items, dma_cyc, lay[MAXL]; } r[N_CFG];
    uint32_t probe[N_CFG][3];
    uint32_t unused[10], late;
} res_t;
__attribute__((section(".results"))) volatile res_t R;
#ifdef WELL
static uint32_t W[4];
static int8_t act[3][16384] __attribute__((aligned(8)));
static int8_t scratch[4608] __attribute__((aligned(8)));
#else
static uint32_t W[56 * 1024 / 4];
#ifndef ACT
#define ACT 8320
#endif
static int8_t act[3][ACT] __attribute__((aligned(8)));
static int8_t scratch[2304] __attribute__((aligned(8)));
#endif
static volatile uint32_t dma_src_b[4] __attribute__((aligned(16))), dma_dst_b[4] __attribute__((aligned(16))), wraps;
#define dma_src dma_src_b[0]
#define dma_dst dma_dst_b[0]
#define CHUNK 4096u          /* words per duty-cycled block copy (16 KB) */
#define CHUNK_CYC 18432u     /* its approximate duration at saturation */
static volatile uint32_t g_t, g_rand, g_nd = 65535;
void TIM1_UP_IRQHandler(void)     /* start one block copy per period */
{
    REG(0x40010010) = 0;
    if (g_rand) { g_rand = g_rand * 1664525u + 1013904223u; REG(0x4001002C) = 2400u + ((g_rand >> 16) * 10500u >> 16); } /* mean 3.3x block time */
    if (!(REG(S0) & 1)) { REG(DMA2 + 8) = 0x3D; REG(S0 + 4) = CHUNK; REG(S0) |= 1; }
}

#ifndef IOX
void DMA2_Stream0_IRQHandler(void)
{
    REG(DMA2 + 8) = 0x3D; wraps++;
    if (g_t == T_DUTY || g_t == T_APP) return;
    REG(S0 + 4) = g_nd; REG(S0) |= 1;
}
#endif
/* T_APP: 8-bit parallel camera (timer-paced GPIO->SRAM), 16-bit SPI display refresh at 50 MHz (SRAM->SPI1),
 * and one DMA copy of every captured half-buffer into a frame buffer. Pins are not driven. */
#define CAM 4096u
#define S3 (DMA2 + 0x10u + 0x18u * 3)
static uint8_t cam[CAM] __attribute__((aligned(16))), frame[CAM / 2] __attribute__((aligned(16)));
static volatile uint32_t late;
#ifndef IOX
void DMA2_Stream5_IRQHandler(void)
{
    uint32_t f = REG(DMA2 + 4) >> 6; REG(DMA2 + 12) = 0x3Du << 6; wraps++;
    if (g_t != T_APP) return;
    if (REG(S0) & 1) { late++; return; }
    REG(DMA2 + 8) = 0x3D; REG(S0 + 4) = CAM / 8; REG(S0 + 8) = (uint32_t)cam + ((f & 0x20) ? CAM / 2 : 0); REG(S0) |= 1;
}
#endif

/* Emulated sensor front end: a timer tick (data ready) starts one SPI2 frame, read by DMA1 or by the CPU. No sensor is attached. */
#define TIM3 0x40000400u
#define SPI2 0x40003800u
#define DMA1 0x40026000u
#define RX1  (DMA1 + 0x10u + 0x18u * 3)
#define TX1  (DMA1 + 0x10u + 0x18u * 4)
static uint8_t ring[2048] __attribute__((aligned(16))), cmd[40] __attribute__((aligned(16)));
static volatile uint32_t samples, ring_pos, fe_n;
static void next_sample(void) { uint32_t q = ring_pos + fe_n; ring_pos = q + fe_n > sizeof ring ? 0 : q; samples++; }
void TIM3_IRQHandler(void)
{
    REG(TIM3 + 0x10) = 0;
    if (g_t == T_POLL) {
        uint8_t *q = ring + ring_pos;
        for (uint32_t i = 0; i < fe_n; i++) {
            while (!(REG(SPI2 + 8) & 2)) {}
            *(volatile uint8_t *)(SPI2 + 12) = cmd[i];
            while (!(REG(SPI2 + 8) & 1)) {}
            q[i] = *(volatile uint8_t *)(SPI2 + 12);
        }
        next_sample(); return;
    }
    if (REG(RX1) & 1) { late++; return; }
    REG(DMA1 + 8) = 0x3Du << 22; REG(DMA1 + 12) = 0x3D;
    REG(RX1 + 4) = fe_n; REG(RX1 + 12) = (uint32_t)ring + ring_pos; REG(RX1) |= 1;
    REG(TX1 + 4) = fe_n; REG(TX1) |= 1;
}
void DMA1_Stream3_IRQHandler(void) { REG(DMA1 + 8) = 0x3Du << 22; next_sample(); }
static void fe_stop(void)
{
    REG(TIM3) = 0; REG(TIM3 + 12) = 0;
    for (volatile int i = 0; i < 20000; i++) {}               /* let the last frame finish */
    REG(0xE000E180) = (1u << 29) | (1u << 14); __asm volatile("dsb\n isb");
    REG(RX1) &= ~1u; REG(TX1) &= ~1u; while ((REG(RX1) & 1) || (REG(TX1) & 1)) {}
    REG(SPI2) = 0; REG(SPI2 + 4) = 0; REG(TIM3 + 0x10) = 0;
    REG(0xE000E280) = (1u << 29) | (1u << 14);
}
static void fe_start(int t, uint32_t p)
{
    REG(0x40023830) |= 1u << 21; REG(0x40023840) |= (1u << 14) | (1u << 1); (void)REG(0x40023840);
    fe_n = p >> 16 & 255; ring_pos = 0; samples = 0;
    REG(SPI2 + 4) = t == T_POLL ? 0 : 3;
    REG(SPI2) = (1u << 9) | (1u << 8) | (1u << 2) | (p >> 24) << 3; REG(SPI2) |= 1u << 6;
    REG(RX1 + 8) = SPI2 + 12; REG(RX1 + 20) = 0; REG(RX1) = (1u << 10) | (1u << 4);
    REG(TX1 + 8) = SPI2 + 12; REG(TX1 + 12) = (uint32_t)cmd; REG(TX1 + 20) = 0; REG(TX1) = (1u << 10) | (1u << 6);
    REG(0xE000E100) = (1u << 29) | (1u << 14);
    REG(TIM3 + 0x28) = 99; REG(TIM3 + 0x2C) = 1000000u / (p & 0xFFFF) - 1; REG(TIM3 + 0x24) = 0;
    REG(TIM3 + 0x14) = 1; REG(TIM3 + 0x10) = 0; REG(TIM3 + 12) = 1; REG(TIM3) = 1;
}
static void display_start(void)                              /* 16-bit SPI display refresh at 50 MHz (SRAM->SPI1) */
{
    REG(0x40023844) |= 1u << 12; (void)REG(0x40023844);
    REG(S3 + 4) = CAM / 2; REG(S3 + 8) = 0x4001300C; REG(S3 + 12) = (uint32_t)cam; REG(S3 + 20) = 0;
    REG(S3) = (3u << 25) | (2u << 16) | (1u << 13) | (1u << 11) | (1u << 10) | (1u << 8) | (1u << 6); REG(S3) |= 1;
    REG(0x40013004) = 2; REG(0x40013000) = (1u << 11) | (1u << 9) | (1u << 8) | (1u << 2); REG(0x40013000) |= 1u << 6;
}
static void traffic_stop(void)
{
    if (g_t == T_ACQ || g_t == T_POLL || g_t == T_WEAR) fe_stop();
    REG(0x40010000) = 0; REG(0x4001000C) = 0;
    REG(0xE000E180) = 1u << 25;
    REG(0xE000E184) = (1u << 24); REG(0xE000E188) = (1u << 4);   /* disable IRQ 56, 68 */
    __asm volatile("dsb\n isb");
    REG(S0) &= ~1u; REG(S5) &= ~1u; REG(S3) &= ~1u; REG(0x40013000) = 0; REG(0x40013004) = 0;
    while ((REG(S0) & 1) || (REG(S5) & 1) || (REG(S3) & 1)) {}
    REG(DMA2 + 8) = 0x3D | (0x3Du << 22); REG(DMA2 + 12) = 0x3Du << 6;
    REG(0xE000E284) = (1u << 24); REG(0xE000E288) = (1u << 4);
}
static void traffic_start(int t, uint32_t period)
{
    wraps = 0; g_t = t;
    if (t == T_IDLE) return;
    if (t == T_DISP || t == T_WEAR) display_start();
    if (t == T_ACQ || t == T_POLL || t == T_WEAR) fe_start(t, period);
    if (t >= T_ACQ) return;
    if (t == T_APP) {
        REG(0x40023844) |= 1u << 12; (void)REG(0x40023844);
        REG(S0 + 12) = (uint32_t)frame; REG(S0 + 20) = 4 | 3;
        REG(S0) = (2u << 13) | (2u << 11) | (1u << 10) | (1u << 9) | (2u << 6) | (1u << 4); REG(0xE000E104) = 1u << 24;
        REG(S3 + 4) = CAM / 2; REG(S3 + 8) = 0x4001300C; REG(S3 + 12) = (uint32_t)cam; REG(S3 + 20) = 0;
        REG(S3) = (3u << 25) | (2u << 16) | (1u << 13) | (1u << 11) | (1u << 10) | (1u << 8) | (1u << 6); REG(S3) |= 1;
        REG(0x40013004) = 2; REG(0x40013000) = (1u << 11) | (1u << 9) | (1u << 8) | (1u << 2); REG(0x40013000) |= 1u << 6;
        REG(S5 + 4) = CAM; REG(S5 + 8) = 0x40020010; REG(S5 + 12) = (uint32_t)cam; REG(S5 + 20) = 0;
        REG(S5) = (6u << 25) | (3u << 16) | (1u << 10) | (1u << 8) | (1u << 4) | (1u << 3); REG(S5) |= 1; REG(0xE000E108) = 1u << 4;
        REG(0x40010028) = 0; REG(0x4001002C) = period - 1; REG(0x40010024) = 0;
        REG(0x40010014) = 1; REG(0x40010010) = 0; REG(0x4001000C) = 1u << 8; REG(0x40010000) = 1;
        return;
    }
    if (t == T_PACED) {               /* GPIOA->IDR to SRAM, one word per timer update */
        REG(S5 + 4) = 65535; REG(S5 + 8) = 0x40020010; REG(S5 + 12) = (uint32_t)&dma_dst; REG(S5 + 20) = 0;
        REG(S5) = (6u << 25) | (3u << 16) | (2u << 13) | (2u << 11) | (1u << 8) | (1u << 4);
        REG(S5) |= 1; REG(0xE000E108) = (1u << 4);
        REG(0x40010028) = 0; REG(0x4001002C) = period - 1; REG(0x40010024) = 0;
        REG(0x40010014) = 1; REG(0x40010010) = 0; REG(0x4001000C) = 1u << 8; REG(0x40010000) = 1;
        return;
    }
    int from_flash = (t == T_F2P || t == T_F2S), to_periph = (t == T_S2P || t == T_F2P);
    const uint32_t sz = t == T_S2S || t == T_BURST ? 2 - period : 2;          /* period: 0 word, 1 half-word, 2 byte */
    g_nd = t == T_BURST ? 65536u - (16u >> sz) : 65535;
    REG(S0 + 4) = g_nd;
    REG(S0 + 8) = from_flash ? 0x08000000u : (uint32_t)&dma_src;
    REG(S0 + 12) = to_periph ? 0x40023000u : (uint32_t)&dma_dst;   /* CRC->DR */
    REG(S0 + 20) = 4 | 3;
    uint32_t burst = t == T_BURST ? (3u - sz) << 23 | (3u - sz) << 21 : 0;   /* 4, 8 or 16 beats: always the 16-byte FIFO */
    REG(S0) = burst | (3u << 16) | (sz << 13) | (sz << 11) | (from_flash ? 1u << 9 : 0) | (2u << 6) | (1u << 4);
    REG(0xE000E104) = (1u << 24);
    if (t == T_DUTY) {
        REG(S0 + 4) = CHUNK;
        REG(0x40010028) = 7; REG(0x4001002C) = CHUNK_CYC * 100u / period / 8u - 1; REG(0x40010024) = 0;
        REG(0x40010014) = 1; REG(0x40010010) = 0; REG(0x4001000C) = 1; REG(0xE000E100) = 1u << 25; REG(0x40010000) = 1;
        return;
    }
    REG(S0) |= 1;
}
static uint32_t items(void)
{
    if (g_t == T_IDLE) return 0;
    if (g_t >= T_ACQ) return samples;
    uint32_t a, n;
    do { a = wraps; n = REG((g_t == T_PACED ? S5 : S0) + 4); } while (a != wraps);
    if (g_t == T_DUTY) return a * CHUNK;
    if (g_t == T_APP) return a * (CAM / 2);
    if (g_t == T_PACED) return a * 65535u + 65535u - n;
    return a * g_nd + g_nd - n;
}
static uint32_t g_ws = 3;
static void art(int m)
{
    ACR = g_ws; ACR = g_ws | (3u << 11); ACR = g_ws;
    ACR = g_ws | (m >= 1 ? (3u << 8) : 0) | (m >= 2 ? (1u << 10) : 0);
    (void)ACR;
}
static uint32_t probe(const void *p)   /* 4096 back-to-back word loads */
{
    uint32_t n = 256, t0 = CYC;
    __asm volatile(".balign 16\n1:\n .rept 2\n ldmia %0!, {r2-r5}\n ldmia %0!, {r2-r5}\n .endr\n subs %1,#1\n bne 1b\n"
                   : "+r"(p), "+r"(n) :: "r2", "r3", "r4", "r5", "cc", "memory");
    return CYC - t0;
}
static void set_clk(uint32_t mhz, uint32_t ws)
{
    ACR = 7; (void)ACR;                                       /* safe wait states while switching */
    REG(0x40023808) = 4u << 10; while ((REG(0x40023808) >> 2) & 3) {}
    REG(0x40023800) &= ~(1u << 24); while (REG(0x40023800) & (1u << 25)) {}
    REG(0x40023804) = 8u | ((mhz == 80 ? 80u : 100u) << 6) | (4u << 24);
    REG(0x40023800) |= 1u << 24; while (!(REG(0x40023800) & (1u << 25))) {}
    REG(0x40023808) = (4u << 10) | (mhz == 25 ? 9u << 4 : mhz == 50 ? 8u << 4 : 0) | 2u;
    while (((REG(0x40023808) >> 2) & 3) != 2) {}
    g_ws = ws;
}
static uint32_t knee(const uint32_t *p, uint32_t bytes)       /* re-read a Flash working set, 100*cycles/load */
{
    uint32_t rep = 64, n, t0; const uint32_t *q;
    for (int warm = 0; warm < 2; warm++) {
        t0 = CYC;
        for (uint32_t r = 0; r < rep; r++) {
            q = p; n = bytes / 32;
            __asm volatile("1: ldmia %0!, {r2-r5}\n ldmia %0!, {r2-r5}\n subs %1,#1\n bne 1b" : "+r"(q), "+r"(n) :: "r2","r3","r4","r5","cc","memory");
        }
        t0 = CYC - t0;
    }
    return t0 * 100u / (rep * bytes / 4);
}
#define AL(p) ((void *)((uint32_t)(p) - (al ? 0x20000000u : 0u)))
__attribute__((noinline)) int run(const net_t *N, const cfg_t *c, uint32_t *lay, uint32_t *hash)
{
    int al = c->alias, cur = 0, err = 0;
    const uint8_t *P = c->w_sram ? AL(W) : (const uint8_t *)N->p;
    int8_t *A[3] = {AL(act[0]), AL(act[1]), AL(act[2])};
    cmsis_nn_context ctx = {AL(scratch), sizeof scratch};
    uint32_t s = 7;
    for (int i = 0; i < N->in_bytes; i++) { s = s * 1664525u + 1013904223u; act[0][i] = (int8_t)(s >> 25) - 64; }
    for (int i = 0; i < N->n; i++) {
        const layer_t *l = &N->l[i];
        int8_t *in = A[cur], *out = A[cur ^ 1];
        cmsis_nn_dims id = {1, 1, l->L, l->C}, od = {1, 1, l->Lo, l->Co}, bd = {1, 1, 1, l->Co};
        cmsis_nn_per_channel_quant_params q = {(int32_t *)(P + l->m), (int32_t *)(P + l->sh)};
        const int32_t *b = (const int32_t *)(P + l->b); const int8_t *w = (const int8_t *)(P + l->w);
        uint32_t t0 = CYC;
        switch (l->op) {
        case CONV: {
            cmsis_nn_conv_params p = {0, 0, {l->s, 1}, {l->pad, 0}, {l->d, 1}, {-128, 127}};
            cmsis_nn_dims fd = {l->Co, 1, l->k, l->C};
#ifdef PACK
            { pconv_t c1 = {1, l->L, l->C, 1, l->Lo, l->Co, 1, l->k, 1, l->s, 0, l->pad, l->d, 0, 0, -128, 127};
              err |= pack_conv(&c1, in, w, b, q.multiplier, q.shift, out, AL(scratch)); break; }
#endif
            err |= arm_convolve_wrapper_s8(&ctx, &p, &q, &id, in, &fd, w, &bd, b, &od, out); break; }
        case CONV2: case SHORT: {
            int sd = l->d, so = (sd + l->s - 1) / l->s;
            cmsis_nn_conv_params p = {0, 0, {l->s, l->s}, {l->pad, l->pad}, {1, 1}, {-128, 127}};
            cmsis_nn_dims i2 = {1, sd, sd, l->C}, o2 = {1, so, so, l->Co}, fd = {l->Co, l->k, l->k, l->C};
#ifdef PACK
            pconv_t c2 = {sd, sd, l->C, so, so, l->Co, l->k, l->k, l->s, l->s, l->pad, l->pad, 1, 0, 0, -128, 127};
            err |= pack_conv(&c2, l->op == SHORT ? A[2] : in, w, b, q.multiplier, q.shift, out, AL(scratch));
#else
            err |= arm_convolve_wrapper_s8(&ctx, &p, &q, &i2, l->op == SHORT ? A[2] : in, &fd, w, &bd, b, &o2, out);
#endif
            if (l->op == SHORT) err |= arm_elementwise_add_s8(in, out, 0, 1 << 30, 0, 0, 1 << 30, 0, 20, out, 0, 1 << 30, -18, -128, 127, so * so * l->Co);
            break; }
        case DW: {
            cmsis_nn_dw_conv_params p = {0, 0, 1, {l->s, 1}, {l->pad, 0}, {1, 1}, {-128, 127}};
            cmsis_nn_dims fd = {1, 1, l->k, l->C};
            err |= arm_depthwise_conv_wrapper_s8(&ctx, &p, &q, &id, in, &fd, w, &bd, b, &od, out); break; }
        case FC: {
            cmsis_nn_fc_params p = {0, 0, 0, {-128, 127}};
            cmsis_nn_per_tensor_quant_params qt = {q.multiplier[0], q.shift[0]};
            cmsis_nn_dims fd = {l->L * l->C, 1, 1, l->Co};
            err |= arm_fully_connected_s8(&ctx, &p, &qt, &id, in, &fd, w, &bd, b, &od, out); break; }
        case ADD:
            err |= arm_elementwise_add_s8(in, A[2], 0, 1 << 30, 0, 0, 1 << 30, 0, 20, out, 0, 1 << 30, -18, -128, 127, l->L * l->C); break;
        case MAXP: case AVGP: {
            cmsis_nn_pool_params p = {{l->s, 1}, {0, 0}, {-128, 127}};
            cmsis_nn_dims fd = {1, 1, l->k, 1};
            err |= (l->op == MAXP ? arm_max_pool_s8 : arm_avgpool_s8)(&ctx, &p, &id, in, &fd, &od, out); break; }
        case SAVE: memcpy(A[2], in, l->L * l->C); cur ^= 1; break;
        }
        lay[i] = CYC - t0; cur ^= 1;
    }
    const layer_t *e = &N->l[N->n - 1]; uint32_t h = 2166136261u;
    for (int i = 0; i < e->Lo * e->Co; i++) h = (h ^ (uint8_t)A[cur][i]) * 16777619u;
    *hash = h; return err;
}
static void init(void)
{
    REG(0xE000ED08) = 0x08000000;                           /* VTOR: vectors stay in Flash after remap */
    REG(0x40023840) |= 1u << 28; REG(0x40007000) |= 3u << 14;
    ACR = 3;
    REG(0x40023804) = 8u | (100u << 6) | (4u << 24);         /* HSI/8*100/2 = 100 MHz */
    REG(0x40023800) |= 1u << 24; while (!(REG(0x40023800) & (1u << 25))) {}
    REG(0x40023808) = (4u << 10) | 2u; while (((REG(0x40023808) >> 2) & 3) != 2) {}
    REG(0x40023830) |= 1u | (1u << 12) | (1u << 22);         /* GPIOA CRC DMA2 */
    REG(0x40023844) |= 1u | (1u << 14); (void)REG(0x40023844); /* TIM1 SYSCFG */
    REG(0x40013800) = (REG(0x40013800) & ~3u) | 3u;          /* SRAM also visible at 0x0 */
    REG(0xE000EDFC) |= 1u << 24; REG(0xE0001000) |= 1;
}
#ifdef IOX
#include "io_main.c"
#elif defined SCEN
#include "scen_main.c"
#elif !defined PROBE
int main(void)
{
    init();
    memset((void *)&R, 0, sizeof R);
    R.n_cfg = N_CFG; R.reps = REPS; R.magic = 0xCA1F0411;
    for (unsigned i = 0; i < N_CFG; i++) R.cfg[i] = CFG[i];
    for (int n = 0; n < N_NETS; n++) {
        const net_t *N = &g_nets[n];
#ifndef WELL
        if (N->bytes > (int)sizeof W) { R.fault = 3; for (;;) {} }
        memcpy(W, N->p, N->bytes);
#endif
        for (unsigned c = 0; c < N_CFG; c++) {
            uint32_t mn = ~0u, mx = 0, sum = 0, h = 0, lay[MAXL], it = 0, dc = 0, acc[MAXL] = {0};
            art(CFG[c].art);
            traffic_start(CFG[c].traffic, CFG[c].period);
            if (n == 0) {
                R.probe[c][0] = probe(W); R.probe[c][1] = probe((void *)((uint32_t)W - 0x20000000u));
                R.probe[c][2] = probe(g_nets[N_NETS > 1].p);
            }
            for (int k = 0; k < REPS; k++) {
                uint32_t i0 = items(), t0 = CYC, hh, t = 0;
                if (run(N, &CFG[c], lay, &hh)) R.fault = 1;
                it += items() - i0; dc += CYC - t0;
                if (k && hh != h) R.fault = 2;
                h = hh;
                for (int i = 0; i < N->n; i++) { t += lay[i]; acc[i] += lay[i]; }
                sum += t; if (t < mn) mn = t; if (t > mx) mx = t;
            }
            traffic_stop(); if (late) R.late = late;
            R.r[c].tot_min = mn; R.r[c].tot_max = mx; R.r[c].tot_sum = sum; R.r[c].hash = h;
            R.r[c].items = it; R.r[c].dma_cyc = dc;
            for (int i = 0; i < MAXL; i++) R.r[c].lay[i] = acc[i] / REPS;
        }
        R.ready = n + 1;
        while (R.ack != (uint32_t)n + 1) { for (volatile int i = 0; i < 10000; i++) {} }
    }
    for (;;) {}
}
#endif
