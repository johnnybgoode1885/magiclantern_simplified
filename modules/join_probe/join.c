/* 5D4.133: read-only sampler of the LV capture frame-done join (engine-core state 0x01AC0D88:
 * +0 mask A, +4 mask B; units OR bits, the next stage runs at 0x3F) plus CAPT state 0x01AC1DA0
 * (+0x20 next ch8 buffer) and EDMAC 8 shadow address, 40 samples 25 ms apart.
 * Rows: 0 tag/mode/selector D+0x328, then 40 x {maskA, maskB, ch8 shadow addr ^ next-buffer flag}. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x4a4e0000
#define ROWS 41
#define W(a) (*(volatile uint32_t *)(uintptr_t)((a) | 0x40000000))
static uint32_t page[ROWS][3];
static unsigned int next_row;
static void capture(void)
{
    memset(page, 0, sizeof(page));
    page[0][0] = 0x4a4f494e;
    page[0][1] = video_mode_resolution | video_mode_fps << 8 | lv << 16;
    page[0][2] = W(0x406a6fa0 + 0x328);
    for (int i = 0; i < 40; i++)
    {
        page[1 + i][0] = W(0x01ac0d88);
        page[1 + i][1] = W(0x01ac0d88 + 4);
        page[1 + i][2] = (shamem_read(0xd0026408) & 0x3fffffff) | (W(0x01ac1da0 + 0x20) ? 0x80000000 : 0);
        msleep(25);
    }
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row) capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
