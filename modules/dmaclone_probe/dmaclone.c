/* 5D4.133: test whether the EDMAC pair ch3 (D0004300, write) / ch29 (D0004B00, read -> endpoint 94)
 * that Canon stops in packed-14 LV is what feeds PepperPack 2 -> ch8.
 * Call 1 (normal 16-bit LV, after --reload-probe): save Omar's shadows of ch3/ch29 (0x100 B each),
 *   route selectors D000500C / D0005498 and endpoint ctrl D0005518; then set the packed selector
 *   D+0x328 = 7 (RAM). Restart LV (MENU).
 * Call 2 (same probe, packed LV): write the saved ch3/ch29 config words (+0x04..+0x3C, +0xD0, +0xD8)
 *   to hardware + shadow, restore the routes, start ch29 and ch3 (+0 = 1), then start ch8; sample
 *   ch8/ch29/ch3 live pointers for 200 ms; restore the selector to -1.
 * Engine-register writes only; LV restart / camera restart reverts. Requires operator approval.
 * Rows: 0 {phase, base, flags}, 1 saved routes, 2 ch8 first/last/max, 3 ch29 first/last/moves,
 *       4 ch3 first/last/moves, 5.. ch8 samples. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x44430000
#define ROWS 12
#define W(a) (*(volatile uint32_t *)(uintptr_t)(a))
static uint32_t page[ROWS][3];
static unsigned int next_row;
static uint32_t saved3[64], saved29[64], route500c, route5498, ctrl5518;
static int phase;
static const unsigned cfg_words[] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15, 0xd0/4, 0xd8/4};
static void capture(void)
{
    memset(page, 0, sizeof(page));
    uint32_t sb = W(0x41ac14b8) | 0x40000000;
    page[0][1] = sb;
    volatile uint32_t *sel = (volatile uint32_t *)(0x406a6fa0 + 0x328);
    if (phase == 0)
    {
        if (!(lv && video_mode_resolution == 0 && video_mode_fps == 25 && RECORDING_STATE == 0 &&
              *sel == 0xffffffff && W(0x40056a34) == 0x33 && shamem_read(0xd003724c) == 0x120))
            { page[0][0] = 0xe1; return; }
        for (int i = 0; i < 64; i++) { saved3[i] = W(sb + 0x4300 + 4 * i); saved29[i] = W(sb + 0x4b00 + 4 * i); }
        route500c = W(sb + 0x500c); route5498 = W(sb + 0x5498); ctrl5518 = W(sb + 0x5518);
        page[1][0] = route500c; page[1][1] = route5498; page[1][2] = ctrl5518;
        page[2][0] = saved3[2]; page[2][1] = saved29[2]; page[2][2] = saved29[4];
        *sel = 7;
        phase = 1;
        page[0][0] = 1;
        return;
    }
    if (!(lv && video_mode_resolution == 0 && RECORDING_STATE == 0 && shamem_read(0xd003724c) == 0x20 &&
          shamem_read(0xd0026410) == 0x03050c78))
        { page[0][0] = 0xe2; if (*sel == 7) *sel = 0xffffffff; return; }
    /* configure ch29 / ch3 like in 16-bit mode */
    W(0xd0004b00) = 0; W(0xd0004300) = 0; W(0xd0026400) = 0;
    for (unsigned k = 0; k < sizeof(cfg_words) / 4; k++)
    {
        unsigned i = cfg_words[k];
        W(0xd0004b00 + 4 * i) = saved29[i]; W(sb + 0x4b00 + 4 * i) = saved29[i];
        W(0xd0004300 + 4 * i) = saved3[i];  W(sb + 0x4300 + 4 * i) = saved3[i];
    }
    W(0xd000500c) = route500c; W(sb + 0x500c) = route500c;
    W(0xd0005498) = route5498; W(sb + 0x5498) = route5498;
    W(0xd0005518) = ctrl5518;  W(sb + 0x5518) = ctrl5518;
    W(0xd0004b00) = 1; W(0xd0004300) = 1; W(0xd0026400) = 1;
    uint32_t b8 = shamem_read(0xd0026408) & 0x3fffffff, max8 = 0, m29 = 0, m3 = 0, p29 = 0, p3 = 0;
    for (int i = 0; i < 100; i++)
    {
        uint32_t l8 = W(0xd0026408) & 0x3fffffff, l29 = W(0xd0004b08), l3 = W(0xd0004308);
        if (i == 0) { page[2][0] = l8; page[3][0] = l29; page[4][0] = l3; }
        if (l8 - b8 < 0x01000000 && l8 - b8 > max8) max8 = l8 - b8;
        if (i && l29 != p29) m29++;
        if (i && l3 != p3) m3++;
        p29 = l29; p3 = l3;
        if (i < 18) page[5 + i / 3][i % 3] = l8;
        msleep(2);
    }
    page[2][1] = W(0xd0026408); page[2][2] = max8;
    page[3][1] = p29; page[3][2] = m29;
    page[4][1] = p3; page[4][2] = m3;
    page[1][0] = route500c; page[1][1] = route5498; page[1][2] = ctrl5518;
    if (*sel == 7) *sel = 0xffffffff;
    page[0][0] = 2;
    phase = 2;
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row) capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
