/* Included by main.c with -DIOX=1..3: the same useful I/O delivered with different DMA settings.
 * Every setting moves the same bytes in the same period and takes the same interrupts; only the shape or spacing of the transfers changes.
 * IOX=1  one 4 KB SRAM-to-SRAM block per period (deadline = next block); period code = shape | block period in cycles << 8
 * IOX=2  peripheral streams at a fixed hardware rate: 8-bit capture at 12.5 MB/s, 16-bit display output at 6.25 MB/s
 * IOX=3  small wearable workload: sensors, card, radio, display and the copy that refills the display buffer */
#define main scen_main_unused
#include "scen_main.c"
#undef main
#define BLK 4096u
#ifndef WFTH
#define WFTH 1
#endif
static uint8_t dst[BLK] __attribute__((aligned(16)));
static volatile uint32_t io_t0, io_n, io_sum, io_max, io_miss, io_err, io_err3, io_rows; static uint32_t io_items, io_pace;   /* io_pace: 0 true memory-to-memory, else the stream that a timer paces */
#define S2 (DMA2 + 0x10u + 0x18u * 2)
#define FL(x, v) REG(DMA2 + 8 + 4 * ((x) > 3)) = (v)
static void block_start(void)
{
    uint32_t s = io_pace ? io_pace : S0;
    if (REG(s) & 1) { io_miss++; return; }
    if (s == S5) FL(5, 0x3Du << 6); else if (s == S2) FL(2, 0x3Du << 16); else FL(0, 0x3D);
    io_t0 = CYC; REG(s + 4) = io_items; REG(s) |= 1;
}
static void block_done(void) { uint32_t d = CYC - io_t0; io_n++; io_sum += d; if (d > io_max) io_max = d; }
static int g_mode;
void TIM2_IRQHandler(void) { REG(0x40000010) = 0; block_start(); }
void DMA2_Stream0_IRQHandler(void) { if (REG(DMA2) & 0x8) io_err++; FL(0, 0x3D); block_done(); }
void DMA2_Stream2_IRQHandler(void) { if (REG(DMA2) & (0xDu << 16)) io_err++; FL(2, 0x3Du << 16); block_done(); }
void DMA2_Stream5_IRQHandler(void) { if (REG(DMA2 + 4) & (0xDu << 6)) io_err++; FL(5, 0x3Du << 6); if (g_mode == 1) block_done(); else io_rows++; }
void DMA2_Stream3_IRQHandler(void)                           /* display took half a buffer: refill it before the other half is sent */
{
    uint32_t f = REG(DMA2) >> 22; if (f & 0xD) io_err3++;
    FL(3, 0x3Du << 22); io_rows++;
    if (g_mode != 3) return;
    uint32_t h = f & 0x20 ? BLK / 2 : 0, s = io_pace ? io_pace : S0;
    if (REG(s) & 1) { io_miss++; return; }
    REG(s + 8) = (uint32_t)dst + h; REG(s + 12) = (uint32_t)cam + h; block_start();
}
/* shape: 0 byte, 1 half, 2 word, 3 burst of 4 words, 4 burst of 8 halves, 5 burst of 16 bytes, 6 word spread by a timer, 7 4-word burst spread by a timer, 15 none */
static uint32_t m2m_cr(int sh)
{
    static const uint8_t sz[6] = {0, 1, 2, 2, 1, 0}, bu[6] = {0, 0, 0, 1, 2, 3};
    return (uint32_t)bu[sh] << 23 | (uint32_t)bu[sh] << 21 | (uint32_t)sz[sh] << 13 | (uint32_t)sz[sh] << 11 | 3u << 9 | 2u << 6 | 1u << 4 | 1u << 2;
}
static void m2m_setup(int sh, uint32_t bytes)
{
    static const uint8_t sz[6] = {0, 1, 2, 2, 1, 0};
    REG(S0 + 20) = 4 | 3; REG(S0) = m2m_cr(sh); io_items = bytes >> sz[sh]; io_pace = 0;
}
static void tim1(uint32_t per) { REG(0x40010028) = 0; REG(0x4001002C) = per - 1; REG(0x40010024) = 0; REG(0x40010014) = 1; REG(0x40010010) = 0; REG(0x4001000C) = 1u << 8; REG(0x40010000) = 1; }
static void fill(void) { uint32_t s = 99; for (unsigned i = 0; i < BLK; i++) { s = s * 1664525u + 1013904223u; cam[i] = s >> 24; dst[i] = 0; } }
static void io_clear(void) { io_n = io_sum = io_max = io_miss = io_err = io_err3 = io_rows = 0; }
static void io_start(uint32_t p)
{
    REG(0x40023840) |= 15; REG(0x40023844) |= 1u << 12 | 1u << 4; (void)REG(0x40023844);
    REG(0xE000E104) = 1u << 24 | 1u << 27; REG(0xE000E108) = 1u << 4;
    g_mode = IOX; io_clear(); io_pace = 0;
#if IOX == 1
    int sh = p & 15; uint32_t per = p >> 8; fill();
    if (sh == 15) return;
    if (sh < 6) m2m_setup(sh, BLK);
    else {                                                   /* timer-paced: DMA2's peripheral port reads SRAM; finishes at 97.5% of the period */
        uint32_t b = sh == 7; io_pace = S5; io_items = BLK / 4;
        REG(S5 + 8) = (uint32_t)cam; REG(S5 + 12) = (uint32_t)dst; REG(S5 + 20) = 4 | 3;
        REG(S5) = 6u << 25 | b << 23 | b << 21 | 2u << 13 | 2u << 11 | 3u << 9 | 1u << 4 | 1u << 2; tim1(per * 39 / 40 / (b ? 256 : 1024));
    }
    REG(S0 + 8) = (uint32_t)cam; REG(S0 + 12) = (uint32_t)dst;
    REG(0x40000028) = 0; REG(0x4000002C) = per - 1; REG(0x40000024) = 0; REG(0x40000014) = 1; REG(0x40000010) = 0; REG(0x4000000C) = 1; REG(0xE000E100) = 1u << 28; REG(0x40000000) = 1;
#endif
#if IOX >= 2                                                 /* pack: 0 direct, one item per transfer; 1 words through the FIFO; 2 4-word bursts through the FIFO */
    uint32_t pk = p >> 4 & 3, sz = pk ? 2u : 0, bu = pk == 2 ? 1u << 23 : 0, fc = pk == 2 ? 4 | 3 : pk ? 4 | WFTH : 0;   /* words leave at half full, which keeps 8 bytes of slack; 4-word bursts must wait for a full FIFO */
#endif
#if IOX == 2
    if (p & 1) {
        REG(S5 + 4) = BLK; REG(S5 + 8) = 0x40020010; REG(S5 + 12) = (uint32_t)cam; REG(S5 + 20) = fc;
        REG(S5) = 6u << 25 | bu | 3u << 16 | sz << 13 | 1u << 10 | 1u << 8 | 1u << 4 | 1u << 2; REG(S5) |= 1; tim1(p >> 8 & 255);
    }
    if (p & 2)
#endif
#if IOX >= 2
    {
        REG(S3 + 4) = BLK / 2; REG(S3 + 8) = 0x4001300C; REG(S3 + 12) = (uint32_t)cam; REG(S3 + 20) = fc;
        REG(S3) = 3u << 25 | bu | 2u << 16 | (pk ? 2u : 1u) << 13 | 1u << 11 | 1u << 10 | 1u << 8 | 1u << 6 | 1u << 4 | 1u << 3 | 1u << 2;
#if IOX == 3
        fill(); memcpy(dst, cam, BLK); memset(cam, 0, BLK); if ((p >> 8 & 15) == 6) {                             /* refill spread over about half the time available: one word per 33 cycles, half a period after the card */
            io_pace = S2; io_items = BLK / 8; REG(S2 + 20) = 4 | 3; REG(S2) = 6u << 25 | 2u << 13 | 2u << 11 | 3u << 9 | 1u << 4 | 1u << 2; REG(0xE000E104) = 1u << 26;
        } else m2m_setup(p >> 8 & 15, BLK / 2);
        mask = 0; g_t = T_ACQ; fe_start(T_ACQ, 1000 | 36 << 16 | 4 << 24);
        if (pk) { REG(RX1 + 20) = 4 | 3; REG(TX1 + 20) = 4 | 3; REG(RX1) |= 2u << 13; REG(TX1) |= 2u << 13; }   /* 36 bytes = 9 words */
        mask = 2 | 8; n_sd = n_ble = 0;
        REG(S5 + 8) = 0x40023000; REG(S5 + 12) = (uint32_t)cam; REG(S5 + 20) = 4 | 3;         /* the card interface needs FIFO bursts in every setting */
        REG(S5) = 6u << 25 | 1u << 23 | 3u << 16 | 2u << 13 | 2u << 11 | 1u << 10 | 1u << 6; tim1(33); if (io_pace) { REG(0x40010038) = 16; REG(0x4001000C) |= 1u << 10; }
        REG(0xE000E104) = 1u << 18; tick(TIM5, 113778);
        REG(USART1 + 8) = 50; REG(USART1 + 20) = 1u << 7; REG(USART1 + 12) = (1u << 13) | (1u << 3);
        REG(S7 + 8) = USART1 + 4; REG(S7 + 12) = (uint32_t)cam; REG(S7 + 20) = fc; REG(S7) = 4u << 25 | sz << 13 | 1u << 10 | 1u << 6;
        REG(0xE000E100) = 1u << 30; tick(TIM4, 7500);
#endif
        REG(S3) |= 1;
        REG(0x40013004) = 2; REG(0x40013000) = (1u << 11) | (1u << 9) | (1u << 8) | (1u << 2); REG(0x40013000) |= 1u << 6;
    }
#endif
}
static void io_stop(void)
{
#if IOX == 3
    if (REG(DMA2 + 4) & (0xCu << 22)) io_err++;
    scen_stop(); 
#endif
    REG(0x40000000) = 0; REG(0x4000000C) = 0; REG(0xE000E180) = 1u << 28; REG(0xE000E184) = 1u << 27 | 1u << 26 | 1u << 24; REG(0xE000E188) = 1u << 4; __asm volatile("dsb\n isb");
    REG(0x40010000) = 0; REG(0x4001000C) = 0; g_t = T_IDLE;
    REG(S3) &= ~1u; REG(S0) &= ~1u; REG(S2) &= ~1u; REG(S5) &= ~1u; while ((REG(S0) | REG(S2) | REG(S5) | REG(S3)) & 1) {}
    REG(0x40013000) = 0; REG(0x40013004) = 0; REG(0x40000010) = 0;
    REG(DMA2 + 8) = 0x3D | 0x3Du << 16 | 0x3Du << 22; REG(DMA2 + 12) = 0x3Du << 6; REG(0xE000E280) = 1u << 28; REG(0xE000E284) = 1u << 27 | 1u << 26 | 1u << 24; REG(0xE000E288) = 1u << 4;
}
static uint32_t pack_check(void)                             /* do packed words and bursts keep the byte order, in both directions? */
{
    uint32_t bad = 0;
    for (uint32_t c = 0; c < 8; c++) {                       /* bit 0 half-words, bit 1 4-word burst, bit 2 memory-to-peripheral; the peripheral side is SRAM too */
        uint32_t ps = c & 1, out = c >> 2; fill(); FL(5, 0x3Du << 6);
        REG(S5 + 20) = 7; REG(S5 + 8) = (uint32_t)(out ? dst : cam); REG(S5 + 12) = (uint32_t)(out ? cam : dst); REG(S5 + 4) = BLK >> ps;
        REG(S5) = 6u << 25 | (c >> 1 & 1) << 23 | 2u << 13 | ps << 11 | 3u << 9 | out << 6; REG(S5) |= 1; tim1(40);
        uint32_t t = CYC; while ((REG(S5) & 1) && CYC - t < 1000000) {}
        bad |= ((REG(S5) & 1) || memcmp(cam, dst, BLK)) << c; REG(S5) &= ~1u; while (REG(S5) & 1) {}
        REG(0x40010000) = 0; REG(0x4001000C) = 0;
    }
    FL(5, 0x3Du << 6); return bad;
}
int main(void)
{
    init(); memset((void *)&R, 0, sizeof R); REG(0x40023844) |= 1; uint32_t pc = pack_check(); R.fault = pc ? 0x100 | pc : 0;
    R.n_cfg = N_CFG; R.reps = REPS; R.magic = 0xCA1F0411;
    for (unsigned i = 0; i < N_CFG; i++) R.cfg[i] = CFG[i];
    for (int n = 0; n < N_NETS; n++) {
        const net_t *N = &g_nets[n];
        if (N->bytes <= (int)sizeof W) memcpy(W, N->p, N->bytes);
        for (unsigned c = 0; c < N_CFG; c++) {
            uint32_t lay[MAXL], h, h0 = 0, sum = 0; art(2); n_miss = late = 0;
            if (CFG[c].w_sram && N->bytes > (int)sizeof W) continue;
            uint32_t on = CFG[c].period != 15; if (on) io_start(CFG[c].period); else io_clear();
            run(N, &CFG[c], lay, &h); io_clear(); uint32_t s0 = samples, T0 = CYC;                  /* one warm-up run */
            for (int k = 0; k < REPS; k++) {
                uint32_t t = CYC; if (run(N, &CFG[c], lay, &h)) R.fault = 1; t = CYC - t;
                if (k && h != h0) R.fault = 2;
                h0 = h; sum += t; int j = k; for (; j && lat[j - 1] > t; j--) lat[j] = lat[j - 1];
                lat[j] = t;
            }
            uint32_t T1 = CYC - T0, bn = io_n, bs = io_sum, bm = io_max, rows = io_rows, s1 = samples - s0, ms = io_miss; if (on) io_stop();
            volatile uint32_t *l = R.r[c].lay;
            l[0] = lat[REPS / 2]; l[1] = lat[REPS * 95 / 100]; l[2] = lat[REPS * 99 / 100]; l[3] = bn; l[4] = bn ? bs / bn : 0; l[5] = bm;
            l[6] = ms + n_miss + late; l[7] = io_err; l[8] = rows; l[9] = s1; l[10] = on && IOX != 2 ? memcmp(cam, dst, BLK) != 0 : 0; l[11] = n_sd; l[12] = n_ble; l[13] = io_err3;
            R.r[c].tot_min = lat[0]; R.r[c].tot_max = lat[REPS - 1]; R.r[c].tot_sum = sum; R.r[c].hash = h0; R.r[c].dma_cyc = T1;
        }
        R.ready = n + 1; while (R.ack != (uint32_t)n + 1) {}
    }
    for (;;) {}
}
