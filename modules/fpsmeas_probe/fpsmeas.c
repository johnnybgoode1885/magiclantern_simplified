/* fpsmeas: READ-ONLY. Counts per-frame changes of the LV buffer pair 0x47704
 * for 2 s (RAM reads) and reports [0x47BF0], [0x12F38+0x3C], [0xED24+0x3C]. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
static uint32_t r[2][4]; static int done; static unsigned cur;
void rawprobe_run(uint32_t result[4])
{
    if (!done)
    {
        done = 1;
        volatile uint32_t *P = (volatile uint32_t *)0x47704;
        uint32_t a = P[0], b = P[1], t0 = get_ms_clock(), f = 0, l = 0, n = 0;
        while ((uint32_t)get_ms_clock() - t0 < 2000)
        {
            msleep(5);
            uint32_t x = P[0], y = P[1];
            if (x != a || y != b) { uint32_t t = get_ms_clock(); if (!n) f = t; l = t; n++; a = x; b = y; }
        }
        r[0][0] = 0x46505331; r[0][1] = n; r[0][2] = l - f; r[0][3] = lv | (RECORDING << 1);
        r[1][0] = *(volatile uint32_t *)0x47BF0; r[1][1] = *(volatile uint32_t *)(0x12F38 + 0x3C);
        r[1][2] = *(volatile uint32_t *)(0xED24 + 0x3C); r[1][3] = get_ms_clock();
    }
    for (int i = 0; i < 4; i++) result[i] = cur < 2 ? r[cur][i] : 0;
    cur++;
}
