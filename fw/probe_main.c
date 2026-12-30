#define PROBE
#include "main.c"
#include "probes.h"
#define ITER 300
static const uint8_t TR[] = {T_IDLE, T_S2S, T_BURST, T_S2P, T_F2P, T_F2S, T_PACED};
typedef struct { uint32_t magic, done; struct { uint32_t cyc, items; } r[N_PROBES][2][sizeof TR]; } pres_t;
__attribute__((section(".results"))) volatile pres_t Q;
int main(void)
{
    init(); memset((void *)&Q, 0, sizeof Q); Q.magic = 0xCA1F0412; art(2);
    for (unsigned t = 0; t < sizeof TR; t++) {
        traffic_start(TR[t], TR[t] == T_PACED ? 12 : 0);   /* 12 cycles between transfers, or 32-bit items */
        for (int i = 0; i < N_PROBES; i++) for (int w = 0; w < 2; w++) {
            const void *W0 = w ? (const void *)W : (const void *)0x08008000;
            g_probes[i].f(act, W0, w ? 0 : g_probes[i].step, 4);
            uint32_t i0 = items(), t0 = CYC;
            g_probes[i].f(act, W0, w ? 0 : g_probes[i].step, ITER);
            Q.r[i][w][t].cyc = CYC - t0; Q.r[i][w][t].items = items() - i0;
        }
        traffic_stop();
    }
    Q.done = 1; for (;;) {}
}
