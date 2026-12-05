/* 5D4.133: continuous packed-14 1080p raw capture driven by ML (RAM / engine registers only).
 * Call 1 (normal 16-bit LV, --reload-probe): save the 12 enable words Canon clears in packed mode,
 *   set the packed selector D+0x328 = 7. Restart LV (MENU).
 * Call 2 (packed LV, --probe-words only): restore the 12 words, then for up to 30 frames:
 *   point ch8 at Canon's buffer A or B (alternating, both 3648 x 775 B, fit 3192 x 774), start ch8
 *   (+0 = 1) and restart PepperPack 2 (D0037240 = 1, as Canon's per-frame CAPT re-arm FEA6FCAC),
 *   poll until the live pointer reaches the frame end (2,470,608 B) or stalls; record per-frame
 *   end offset and timing. Then stop ch8, restore the selector (LV restart returns to 16-bit).
 * Rows: 0 {phase, frames, full frames}, 1 {first start ms, total ms, stalls}, 2.. per frame
 *   {end offset, us since start of that frame, us since previous frame end}. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x50520000
#define ROWS 32
#define W(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define FRAME (3192u * 774u)
static const uint32_t regs[12] = { 0x1178, 0x1224, 0x124c, 0x1274, 0x12c4, 0x13c4, 0x1524,
                                   0x79f0, 0x79f8, 0x7a124, 0x7a24c, 0x7a324 };
static uint32_t saved[12];
static uint32_t page[ROWS][3];
static unsigned int next_row;
static int phase;
static void capture(void)
{
    memset(page, 0, sizeof(page));
    uint32_t sb = W(0x41ac14b8) | 0x40000000;
    volatile uint32_t *sel = (volatile uint32_t *)(0x406a6fa0 + 0x328);
    if (phase == 0)
    {
        if (!(lv && video_mode_resolution == 0 && RECORDING_STATE == 0 && *sel == 0xffffffff &&
              shamem_read(0xd003724c) == 0x120))
            { page[0][0] = 0xe1; return; }
        for (int i = 0; i < 12; i++) saved[i] = W(sb + regs[i]);
        *sel = 7; phase = 1; page[0][0] = 1;
        return;
    }
    if (phase != 1 || shamem_read(0xd003724c) != 0x20 || shamem_read(0xd0026410) != 0x03050c78)
        { page[0][0] = 0xe2; if (*sel == 7) *sel = 0xffffffff; return; }
    W(0xd0026400) = 0;
    for (int i = 0; i < 12; i++) { W(0xd0000000 + regs[i]) = saved[i]; W(sb + regs[i]) = saved[i]; }
    const uint32_t bufs[2] = { 0x06201988, 0x3866f648 };
    uint32_t t0 = (uint32_t)get_us_clock(), prev_end = t0;
    unsigned full = 0, stalls = 0, f;
    for (f = 0; f < 30; f++)
    {
        uint32_t base = bufs[f & 1];
        W(0xd0026400) = 0;
        W(0xd0026408) = base;
        W(0xd0026400) = 1;
        W(0xd0037240) = 1; W(sb + 0x37240) = 1;      /* PepperPack 2 per-frame restart */
        uint32_t ts = (uint32_t)get_us_clock(), last = base, last_move = ts, off = 0;
        for (;;)
        {
            uint32_t live = W(0xd0026408) & 0x3fffffff;
            uint32_t now = (uint32_t)get_us_clock();
            if (live != last) { last = live; last_move = now; }
            off = live - base;
            if (off >= FRAME - 3192) break;                 /* reached the last row: frame done */
            if (now - last_move > 60000) { stalls++; break; } /* no progress for 60 ms */
            if (now - ts > 200000) { stalls++; break; }
            if (off < FRAME - 0x40000) msleep(1);           /* busy-wait only near the frame end */
        }
        uint32_t te = (uint32_t)get_us_clock();
        if (off >= FRAME - 3192) full++;
        if (f < 30 && 2 + f < ROWS) { page[2 + f][0] = off; page[2 + f][1] = te - ts; page[2 + f][2] = te - prev_end; }
        prev_end = te;
        if (stalls >= 3) { f++; break; }
    }
    W(0xd0026400) = 0;
    page[0][0] = 2; page[0][1] = f; page[0][2] = full;
    page[1][0] = 0; page[1][1] = (uint32_t)get_us_clock() - t0; page[1][2] = stalls;
    if (*sel == 7) *sel = 0xffffffff;
    phase = 2;
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row) capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
