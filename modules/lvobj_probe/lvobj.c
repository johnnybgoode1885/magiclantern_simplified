/* 5D4.133: read-only dump of the main-CPU LV-path object around 0x475E4 (0x475C0..0x47738, 94 words),
 * which holds the per-frame raw buffer pair (0x7866F648 / 0x46201988 seen at +0xEC/+0xF4 in RAM4) that
 * reaches Omar's CAPT per-frame handler (FE95A898 -> FE96FBC2 -> FEA07CF0 reads payload+0x110).
 * Row 0: tag, mode|lv, selector D+0x328; rows 1..32: 96 words. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x4c4f0000
#define ROWS 33
static uint32_t page[ROWS][3];
static unsigned int next_row;
static void capture(void)
{
    memset(page, 0, sizeof(page));
    page[0][0] = 0x4c564f42;
    page[0][1] = video_mode_resolution | video_mode_fps << 8 | lv << 16;
    page[0][2] = *(volatile uint32_t *)(0x406a6fa0 + 0x328);
    for (int i = 0; i < 96; i++)
        page[1 + i / 3][i % 3] = *(volatile uint32_t *)(0x400475c0 + 4 * i);
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row) capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
