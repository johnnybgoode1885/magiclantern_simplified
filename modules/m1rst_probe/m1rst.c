/* 5D4.133: read-only dump of Omar's Mem1ToRaw (lossless CR2 encoder) state after a still photo.
 * 0x01AC2DD0: SetMem1ToRaw/FEA1397E state (+0x3C PackMemNum, +0x40 pMemList, +0x44/+0x48 sizes,
 *   +0x10 ColorID, +0x20 PreWinOn, +0x24 PreModuleSel, +0x28 Mem1ToRawMode)
 * 0x01AC0F1C: core state (+8 -> 12-byte completion record {r1, r2, r0} of Mem1ToRawCompleteCBR)
 * Rows: 0..10 state words 0x1AC2DD0+0..0x80, 11..15 pMemList[0..14], 16..17 0x1AC0F1C[0..5],
 *       18 completion record, 19 tag/mode. No writes. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x4d520000
#define ROWS 20
#define W(a) (*(volatile uint32_t *)(uintptr_t)((a) | 0x40000000))
static uint32_t page[ROWS][3];
static unsigned int next_row;
static int ok(uint32_t a) { uint32_t c = a & 0x3fffffff; return c >= 0x4000 && c < 0x3fff0000 && !(c & 3); }
static void capture(void)
{
    memset(page, 0, sizeof(page));
    for (int i = 0; i < 33; i++)
        page[i / 3][i % 3] = W(0x01ac2dd0 + 4 * i);
    uint32_t list = W(0x01ac2dd0 + 0x40);
    if (ok(list))
        for (int i = 0; i < 15; i++)
            page[11 + i / 3][i % 3] = W(list + 4 * i);
    for (int i = 0; i < 6; i++)
        page[16 + i / 3][i % 3] = W(0x01ac0f1c + 4 * i);
    uint32_t rec = W(0x01ac0f1c + 8);
    if (ok(rec))
        for (int i = 0; i < 3; i++)
            page[18][i] = W(rec + 4 * i);
    page[19][0] = 0x4d31524d;
    page[19][1] = shooting_type | lv << 8 | is_movie_mode() << 16;
    page[19][2] = list;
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
