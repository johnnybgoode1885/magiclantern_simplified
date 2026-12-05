/* 5D4.133: RAM-only test of the 1080p LV sample layout selector.
 * FE20C330 builds the capture params P (0x56a30) for selector 0x33 from the
 * driver param D = [0x1362c + 0x50] (0x406a6fa0): if D+0x328 == -1 the 16-bit
 * flag is forced to 1; for 7 it keeps width = D+0x30 * 2 / rows D+0x34 and takes
 * the flag from [0x1370c] (0 in RAM4) -> packed 14-bit expected.
 * Each run (1080p25 LV, not recording): D+0x328 -1 -> 7, or 7 -> -1 (restore).
 * Rows: 0 tag/mode/new, 1 D, old, readback, 2 [0x1370c], P+8 copies A/B,
 *       3 EDMAC8 geometry, pack2 shadow, EDMAC8 addr
 */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"

const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x434d0000
#define ROWS 4
#define WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))
static uint32_t page[ROWS][3];
static unsigned int next_row;

static void capture(void)
{
    memset(page, 0, sizeof(page));
    page[0][0] = 0x434d4f44;
    page[0][1] = video_mode_resolution | video_mode_fps << 8 | lv << 16 | RECORDING_STATE << 24;
    page[2][0] = WORD(0x1370c);
    page[2][1] = WORD(0x56a30 + 8);
    page[2][2] = WORD(0x6ab6e4 + 8);
    page[3][0] = shamem_read(0xd0026400 + 0x10);
    page[3][1] = shamem_read(0xd003724c);
    page[3][2] = shamem_read(0xd0026400 + 8);
    uint32_t d = WORD(0x1362c + 0x50);
    page[1][0] = d;
    if (!(lv && video_mode_resolution == 0 && video_mode_fps == 25 && RECORDING_STATE == 0))
        return;
    if (d != 0x406a6fa0 || WORD(0x56a30 + 4) != 0x33)
        return;
    volatile uint32_t *sel = (volatile uint32_t *)(d + 0x328);
    uint32_t old = *sel, now = old == 0xffffffff ? 7 : old == 7 ? 0xffffffff : old;
    page[1][1] = old;
    page[0][2] = now;
    *sel = now;
    page[1][2] = *sel;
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
