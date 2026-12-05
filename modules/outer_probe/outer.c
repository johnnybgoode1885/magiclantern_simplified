/* 5D4.133: read-only dump of the LvCapDev capture parameter block (per-frame payload candidate 0x6AB620, +0x110 = ch8 address, +0x114 = selector;
 * 72 words) and its copy at 0x6AB6E0, for a QEMU replay of FE96FA62 with the live values.
 * Row 0: tag, mode|lv, selector D+0x328, pack2 shadow; rows 1..24: 0x56A2C words; 25..48: 0x6AB6E0. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x4f550000
#define ROWS 49
static uint32_t page[ROWS][3];
static unsigned int next_row;
static void capture(void)
{
    memset(page, 0, sizeof(page));
    page[0][0] = video_mode_resolution | video_mode_fps << 8 | lv << 16;
    page[0][1] = *(volatile uint32_t *)(0x406a6fa0 + 0x328);
    page[0][2] = shamem_read(0xd003724c);
    for (int i = 0; i < 72; i++) page[1 + i / 3][i % 3] = *(volatile uint32_t *)(0x406ab620 + 4 * i);
    for (int i = 0; i < 72; i++) page[25 + i / 3][i % 3] = *(volatile uint32_t *)(0x406ab740 + 4 * i);
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row) capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
