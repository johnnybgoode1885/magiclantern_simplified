/* 5D4.133: read-only PepperPack instance 2 state: Omar shadow words +0x37240 (start/run: 0x80000000
 * start, 1 per-frame restart, 0 stop), +0x37244, +0x3724C (config), +0x37250..+0x3725C, and the same
 * MMIO addresses; 20 samples 10 ms apart. Rows: 0 tag/mode/selector, then 20 x {sh240, sh244, mmio240}
 * and row 21 {sh24c, sh250, sh254}. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x504b0000
#define ROWS 22
#define W(a) (*(volatile uint32_t *)(uintptr_t)(a))
static uint32_t page[ROWS][3];
static unsigned int next_row;
static void capture(void)
{
    memset(page, 0, sizeof(page));
    uint32_t sb = W(0x41ac14b8) + 0x37000;
    page[0][0] = 0x504b3221;
    page[0][1] = video_mode_resolution | video_mode_fps << 8 | lv << 16;
    page[0][2] = W(0x406a6fa0 + 0x328);
    for (int i = 0; i < 20; i++)
    {
        page[1 + i][0] = W((sb + 0x240) | 0x40000000);
        page[1 + i][1] = W((sb + 0x244) | 0x40000000);
        page[1 + i][2] = W(0xd0037240);
        msleep(10);
    }
    page[21][0] = W((sb + 0x24c) | 0x40000000);
    page[21][1] = W((sb + 0x250) | 0x40000000);
    page[21][2] = W((sb + 0x254) | 0x40000000);
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row) capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
