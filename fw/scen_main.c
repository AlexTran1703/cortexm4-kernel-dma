/* Included by main.c with -DSCEN: single I/O streams and their combination, with latency percentiles. cfg.period is a mask of concurrent activities.
 * Every stream is real DMA through a real peripheral or timer; no sensor, card, radio or display is attached.
 *   ACQ   12 channels x 24 bit at 1 kHz, SPI2 at 1.56 MHz, DMA1
 *   SDIO  4 KB record every 113.8 ms (the rate at which ACQ fills it), 4-bit bus at 24 MHz: one word per 33 cycles, 4-word FIFO bursts, DMA2 stream 5
 *   SDSPI the same record through SPI1 at 25 MHz, one byte per DMA transfer, DMA2 stream 3
 *   BLE   five 244-byte packets every 7.5 ms (1.3 Mbit/s) to an external radio, USART1 at 2 Mbaud, DMA2 stream 7
 *   LCD   continuous refresh, SPI1 at 50 MHz, one half-word per 32 cycles, DMA2 stream 3
 *   COPY  saturating SRAM-to-SRAM copy, DMA2 stream 0 (stress test, not an application) */
#define S7 (DMA2 + 0x10u + 0x18u * 7)
#define TIM4 0x40000800u
#define TIM5 0x40000C00u
#define USART1 0x40011000u
static volatile uint32_t n_sd, n_ble, n_miss; static uint32_t mask;
void TIM4_IRQHandler(void)                                   /* radio connection event */
{
    REG(TIM4 + 0x10) = 0;
    if (REG(S7) & 1) { n_miss++; return; }
    REG(DMA2 + 12) = 0x3Du << 22; REG(S7 + 4) = 5 * 244; REG(S7) |= 1; n_ble++;
}
void TIM5_IRQHandler(void)                                   /* one record is ready for the card */
{
    REG(TIM5 + 0x10) = 0;
    uint32_t s = mask & 4 ? S3 : S5;
    if (REG(s) & 1) { n_miss++; return; }
    if (mask & 4) { REG(DMA2 + 8) = 0x3Du << 22; REG(S3 + 4) = CAM; } else { REG(DMA2 + 12) = 0x3Du << 6; REG(S5 + 4) = CAM / 4; }
    REG(s) |= 1; n_sd++;
}
static void tick(uint32_t t, uint32_t us) { REG(t + 0x28) = 99; REG(t + 0x2C) = us - 1; REG(t + 0x24) = 0; REG(t + 0x14) = 1; REG(t + 0x10) = 0; REG(t + 12) = 1; REG(t) = 1; }
static void scen_start(uint32_t m)
{
    mask = m; n_sd = n_ble = 0; REG(0x40023840) |= 12; REG(0x40023844) |= (1u << 12) | (1u << 4); (void)REG(0x40023844);
    g_t = T_ACQ;
    if (m & 1) fe_start(T_ACQ, 1000 | 36 << 16 | 4 << 24);
    if (m & 2) {
        REG(S5 + 8) = 0x40023000; REG(S5 + 12) = (uint32_t)cam; REG(S5 + 20) = 4 | 3;
        REG(S5) = (6u << 25) | (1u << 23) | (3u << 16) | (2u << 13) | (2u << 11) | (1u << 10) | (1u << 6);
        REG(0x40010028) = 0; REG(0x4001002C) = 32; REG(0x40010024) = 0; REG(0x40010014) = 1; REG(0x40010010) = 0; REG(0x4001000C) = 1u << 8; REG(0x40010000) = 1;
    }
    if (m & 4) {
        REG(S3 + 8) = 0x4001300C; REG(S3 + 12) = (uint32_t)cam; REG(S3 + 20) = 0; REG(S3) = (3u << 25) | (2u << 16) | (1u << 10) | (1u << 6);
        REG(0x40013004) = 2; REG(0x40013000) = (1u << 9) | (1u << 8) | (1u << 3) | (1u << 2); REG(0x40013000) |= 1u << 6;
    }
    if (m & 6) { REG(0xE000E104) = 1u << 18; tick(TIM5, 113778); }
    if (m & 8) {
        REG(USART1 + 8) = 50; REG(USART1 + 20) = 1u << 7; REG(USART1 + 12) = (1u << 13) | (1u << 3);
        REG(S7 + 8) = USART1 + 4; REG(S7 + 12) = (uint32_t)cam; REG(S7 + 20) = 0; REG(S7) = (4u << 25) | (1u << 10) | (1u << 6);
        REG(0xE000E100) = 1u << 30; tick(TIM4, 7500);
    }
    if (m & 16) display_start();
    if (m & 32) { g_t = T_S2S; traffic_start(T_S2S, 0); }
}
static void scen_stop(void)
{
    REG(TIM4) = 0; REG(TIM5) = 0; REG(TIM4 + 12) = 0; REG(TIM5 + 12) = 0; REG(0xE000E180) = 1u << 30; REG(0xE000E184) = 1u << 18;
    __asm volatile("dsb\n isb");
    REG(S7) &= ~1u; while (REG(S7) & 1) {}
    REG(USART1 + 12) = 0; REG(DMA2 + 12) = 0x3Du << 22; REG(TIM4 + 0x10) = 0; REG(TIM5 + 0x10) = 0; REG(0xE000E280) = 1u << 30; REG(0xE000E284) = 1u << 18;
    if (mask & 1) fe_stop();
    g_t = mask & 32 ? T_S2S : T_IDLE; traffic_stop();
}
static uint32_t lat[REPS];
int main(void)
{
    init(); memset((void *)&R, 0, sizeof R);
    R.n_cfg = N_CFG; R.reps = REPS; R.magic = 0xCA1F0411;
    for (unsigned i = 0; i < N_CFG; i++) R.cfg[i] = CFG[i];
    for (int n = 0; n < N_NETS; n++) {
        const net_t *N = &g_nets[n];
        if (N->bytes <= (int)sizeof W) memcpy(W, N->p, N->bytes);
        for (unsigned c = 0; c < N_CFG; c++) {
            uint32_t lay[MAXL], h, h0 = 0, sum = 0; art(2); n_miss = late = 0;
            if (CFG[c].w_sram && N->bytes > (int)sizeof W) continue;
            scen_start(CFG[c].period);
            uint32_t s0 = samples;
            for (int k = 0; k < REPS; k++) {
                uint32_t t = CYC; if (run(N, &CFG[c], lay, &h)) R.fault = 1; t = CYC - t;
                if (k && h != h0) R.fault = 2;
                h0 = h; sum += t; int j = k; for (; j && lat[j - 1] > t; j--) lat[j] = lat[j - 1];
                lat[j] = t;                                   /* sorted; done outside the timed part */
            }
            uint32_t s1 = samples - s0; scen_stop();
            volatile uint32_t *l = R.r[c].lay;
            l[0] = lat[REPS / 2]; l[1] = lat[REPS * 95 / 100]; l[2] = lat[REPS * 99 / 100]; l[3] = n_sd; l[4] = n_ble; l[5] = s1; l[6] = n_miss + late;
            R.r[c].tot_min = lat[0]; R.r[c].tot_max = lat[REPS - 1]; R.r[c].tot_sum = sum; R.r[c].hash = h0;
        }
        R.ready = n + 1; while (R.ack != (uint32_t)n + 1) {}
    }
    for (;;) {}
}
