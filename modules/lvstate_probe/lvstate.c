/* lvstate: READ-ONLY. Samples for 1 s (every 2 ms) which Canon per-frame words
 * change in steady Live View: head state counter [0xED24+8], CMOS-send gate
 * [0x12F38+0x10], VSize [0x12F38+0x3C], TG timer-B list value [0x12FF8]
 * (written by FE5A4CE4), PSAVE inputs [0x47BF8]/[0x47BFC], lip-sync rem
 * [0x13784], LV buffer pair [0x47704]. Per word: change count, min, max. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
static const uint32_t addr[8] = { 0xED2C, 0x12F48, 0x12F74, 0x12FF8, 0x47BF8, 0x47BFC, 0x13784, 0x47704 };
static uint32_t r[9][4]; static int done; static unsigned cur;
void rawprobe_run(uint32_t result[4])
{
    if (!done)
    {
        done = 1;
        uint32_t last[8], n[8] = {0}, mn[8], mx[8];
        for (int i = 0; i < 8; i++) { last[i] = mn[i] = mx[i] = *(volatile uint32_t *)addr[i]; }
        uint32_t t0 = get_ms_clock();
        while ((uint32_t)get_ms_clock() - t0 < 1000)
        {
            msleep(2);
            for (int i = 0; i < 8; i++)
            {
                uint32_t v = *(volatile uint32_t *)addr[i];
                if (v != last[i]) { n[i]++; last[i] = v; }
                if (v < mn[i]) mn[i] = v;
                if (v > mx[i]) mx[i] = v;
            }
        }
        r[0][0] = 0x4C565354; r[0][1] = get_ms_clock() - t0; r[0][2] = lv | (RECORDING << 1); r[0][3] = 0;
        for (int i = 0; i < 8; i++) { r[i+1][0] = addr[i]; r[i+1][1] = n[i]; r[i+1][2] = mn[i]; r[i+1][3] = mx[i]; }
    }
    for (int i = 0; i < 4; i++) result[i] = cur < 9 ? r[cur][i] : 0;
    cur++;
}
