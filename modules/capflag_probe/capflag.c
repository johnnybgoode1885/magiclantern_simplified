/* 5D4.133: toggle the "16-bit output" flag (P+8) in Canon's 1080p capture-path
 * parameter block (FEA07A8E's P), RAM only. Found by capscan (2026-11-29) at
 * 0x56a30 and 0x6ab6e4: {8 (EDMAC ch), 0x33, flag 1, 1824, 774, 2}.
 * Each run, in 1080p25 LV not recording: for each copy whose signature matches,
 * flag 1 -> 0 (packed 14-bit request) or 0 -> 1 (restore). Also reports EDMAC 8
 * geometry and PepperPack instance 2 shadow so a Live View restart can be checked.
 * Rows: 0 tag/mode/action, 1-2 copy A/B {addr, flag before, flag after},
 *       3 EDMAC8 geometry, pack2 shadow, EDMAC8 addr
 */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"

const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x43460000
#define ROWS 4

static uint32_t page[ROWS][3];
static unsigned int next_row;
static const uint32_t copies[2] = { 0x56a30, 0x6ab6e4 };

static int matches(volatile uint32_t *p)
{
    return p[0] == 8 && p[1] == 0x33 && (p[2] == 0 || p[2] == 1) && p[3] == 1824 &&
           p[4] == 774 && p[5] == 2;
}

static void capture(void)
{
    memset(page, 0, sizeof(page));
    page[0][0] = 0x43464c47;
    page[0][1] = video_mode_resolution | video_mode_fps << 8 | lv << 16 | RECORDING_STATE << 24;
    page[3][0] = shamem_read(0xd0026400 + 0x10);
    page[3][1] = shamem_read(0xd003724c);
    page[3][2] = shamem_read(0xd0026400 + 8);
    if (!(lv && video_mode_resolution == 0 && video_mode_fps == 25 && RECORDING_STATE == 0))
        return;
    /* Decide from copy A (or B), apply the same new value to every matching copy. */
    int target = -1;
    for (int i = 0; i < 2 && target < 0; i++)
    {
        volatile uint32_t *p = (volatile uint32_t *)(copies[i] | 0x40000000);
        if (matches(p))
            target = p[2] ? 0 : 1;
    }
    page[0][2] = target;
    for (int i = 0; i < 2; i++)
    {
        volatile uint32_t *p = (volatile uint32_t *)(copies[i] | 0x40000000);
        page[1 + i][0] = copies[i];
        page[1 + i][1] = p[2];
        if (target >= 0 && matches(p))
            p[2] = target;
        page[1 + i][2] = p[2];
    }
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
