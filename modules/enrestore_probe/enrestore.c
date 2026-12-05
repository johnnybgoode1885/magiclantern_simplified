/* 5D4.133: in packed-14 1080p LV, restore the 12 enable/control words that the noise-filtered shadow
 * diff found switched off (their normal 16-bit-mode values, read live in call 1), then start ch8 and
 * sample its pointer for 200 ms. Engine-register writes; LV / camera restart reverts. Needs OK.
 * Call 1 (normal, --reload-probe): save the words from Omar's shadow, set packed selector (RAM).
 * MENU. Call 2 (--probe-words only): write saved values (register + shadow), start ch8, sample,
 * restore selector. Rows: 0 {phase, flags}, 1..4 saved/now values, 5 ch8 first/last/max, 6.. samples. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x45520000
#define ROWS 12
#define W(a) (*(volatile uint32_t *)(uintptr_t)(a))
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
        for (int i = 0; i < 12; i++) page[1 + i / 3][i % 3] = saved[i];
        *sel = 7; phase = 1; page[0][0] = 1;
        return;
    }
    if (phase != 1 || shamem_read(0xd003724c) != 0x20 || shamem_read(0xd0026410) != 0x03050c78)
        { page[0][0] = 0xe2; if (*sel == 7) *sel = 0xffffffff; return; }
    for (int i = 0; i < 12; i++) page[1 + i / 3][i % 3] = W(sb + regs[i]);   /* packed values */
    W(0xd0026400) = 0;
    for (int i = 0; i < 12; i++) { W(0xd0000000 + regs[i]) = saved[i]; W(sb + regs[i]) = saved[i]; }
    W(0xd0026400) = 1;
    uint32_t b8 = shamem_read(0xd0026408) & 0x3fffffff, max8 = 0;
    for (int i = 0; i < 100; i++)
    {
        uint32_t l8 = W(0xd0026408) & 0x3fffffff;
        if (i == 0) page[5][0] = l8;
        if (l8 - b8 < 0x01000000 && l8 - b8 > max8) max8 = l8 - b8;
        if (i < 18) page[6 + i / 3][i % 3] = l8;
        msleep(2);
    }
    page[5][1] = W(0xd0026408); page[5][2] = max8;
    if (*sel == 7) *sel = 0xffffffff;
    phase = 2; page[0][0] = 2;
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row) capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
