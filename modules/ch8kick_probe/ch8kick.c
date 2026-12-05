/* 5D4.133: in packed-14 1080p LV (D+0x328 = 7 + LV restart), EDMAC 8 is configured by Canon
 * (address 0x06201988, 774 x 3192 B, pack 0x20) but never re-armed. This probe starts it ONCE from the
 * main CPU by writing its control register (+0 = 1, as Omar's start does for ch42) and samples the
 * live write pointer for 200 ms. Writes only into Canon's own ch8 buffer. Engine register write;
 * restart reverts. Requires operator approval.
 * Rows: 0 tag/mode/guard, 1 shadow addr/geom/pack, 2 control before/after/first live,
 *       3 samples: max offset, number of distinct pointers, last offset, 4.. first 15 offsets */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x4b380000
#define ROWS 9
#ifndef XMODE
#define XMODE 0x102120
#endif
#define WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define ED8 0xd0026400
static uint32_t page[ROWS][3];
static unsigned int next_row;
static void capture(void)
{
    memset(page, 0, sizeof(page));
    page[0][0] = 0x4b49434b;
    page[0][1] = video_mode_resolution | video_mode_fps << 8 | lv << 16 | RECORDING_STATE << 24;
    uint32_t addr = shamem_read(ED8 + 8), geom = shamem_read(ED8 + 0x10), pack = shamem_read(0xd003724c);
    page[1][0] = addr; page[1][1] = geom; page[1][2] = pack;
    uint32_t ctrl = WORD(ED8);
    page[2][0] = ctrl;
    /* only in the exact packed-14 state, with the channel idle */
    if (!(lv && video_mode_resolution == 0 && video_mode_fps == 25 && RECORDING_STATE == 0 &&
          geom == 0x03050c78 && pack == 0x20 && (ctrl == 0 || ctrl == 1) &&
          ((addr & 0x3fffffff) == 0x06201988 || (addr & 0x3fffffff) == 0x3866f648)))
        { page[0][2] = 1; return; }
    /* EDMAC +0xD8 pack/unpack control (engine-core 0x8000A338: b0<<8|b1<<4|b2|byte8<<16|mode<<12).
     * 4K Pepper writer ch22 uses 0x102110 with PepperPack 0x10 (12-bit packed); try the 14-bit analogue. */
    /* v3: in packed mode Canon leaves two EDMAC connection selectors unconnected (shadow diff:
     * D000500C 0x4F -> 0x80000000, D0005498 0x3 -> 0x80000000). Restore the 16-bit-mode routes
     * (register + Omar shadow), then start ch8. XMODE != 0 also sets ch8 +0xD8. */
    uint32_t sb = *(volatile uint32_t *)0x41ac14b8 | 0x40000000;
    page[2][0] = *(volatile uint32_t *)(sb + 0x500c);
    page[8][0] = *(volatile uint32_t *)(sb + 0x5498);
    WORD(ED8) = 0;
    WORD(0xd000500c) = 0x4f; *(volatile uint32_t *)(sb + 0x500c) = 0x4f;
    WORD(0xd0005498) = 0x3;  *(volatile uint32_t *)(sb + 0x5498) = 0x3;
    if (XMODE) WORD(ED8 + 0xd8) = XMODE;
    WORD(ED8) = 1;
    page[2][1] = WORD(ED8);
    uint32_t base = addr & 0x3fffffff, maxo = 0, distinct = 0, prev = 0;
    for (int i = 0; i < 100; i++)
    {
        uint32_t live = WORD(ED8 + 8) & 0x3fffffff;
        uint32_t off = live - base;
        if (i == 0) page[2][2] = live;
        if (live != prev) { distinct++; prev = live; }
        if (off < 0x01000000 && off > maxo) maxo = off;
        if (i < 12) page[4 + i / 3][i % 3] = live;
        page[3][2] = live;
        msleep(2);
    }
    page[3][0] = maxo; page[3][1] = distinct;
    page[0][2] = 0x600d;
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row) capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
