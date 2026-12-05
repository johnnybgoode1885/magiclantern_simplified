/* 5D4.133: read-only snapshot of the CAPT capture driver state (0x01AC1DA0, 24 words,
 * FEA07A8E/FEA07C0E/FEA07D58) and EDMAC 8 MMIO + shadow words, sampled twice 50 ms apart. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x43540000
#define ROWS 30
static uint32_t page[ROWS][3];
static unsigned int next_row;
static void snap(int base)
{
    const volatile uint32_t *st = (const volatile uint32_t *)0x41ac1da0;
    for (int i = 0; i < 24; i++)
        page[base + i / 3][i % 3] = st[i];
    const volatile uint32_t *ed = (const volatile uint32_t *)0xd0026400;
    page[base + 8][0] = ed[0];          /* control/state */
    page[base + 8][1] = ed[2];          /* live address */
    page[base + 8][2] = ed[4];          /* geometry */
    page[base + 9][0] = shamem_read(0xd0026400);
    page[base + 9][1] = shamem_read(0xd0026408);
    page[base + 9][2] = shamem_read(0xd003724c);
}
static void capture(void)
{
    memset(page, 0, sizeof(page));
    page[0][0] = 0x43415054;
    page[0][1] = video_mode_resolution | video_mode_fps << 8 | lv << 16;
    page[0][2] = *(volatile uint32_t *)(0x406a6fa0 + 0x328);
    snap(1);
    msleep(50);
    snap(11);
    page[21][0] = *(volatile uint32_t *)0x1370c;
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row)
        capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS)
        next_row = 0;
}
