/* 5D4: which CAPT selector lets PepperPack2 kick fill? RAM only.
 * 1080p25 idle. Tries: current sel, force 0x8, force 0x2c; each with save_raw(1).
 * Rows: 0 tag/mode/geom, 1 pack/addr/sel0,
 * 2 kick_cur off/us/ok, 3 kick_sel8 off/us/ok, 4 kick_sel2c off/us/ok */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"

const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x4b530000
#define ROWS 5
#define W(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define P0 ((volatile uint32_t *)0x56a30)

static uint32_t page[ROWS][3];
static unsigned int next_row;

static uint32_t kick(uint32_t sb, uint32_t base, uint32_t frame, uint32_t pitch, uint32_t *us)
{
    W(0xd0026400) = 0;
    W(0xd0026408) = base;
    W(0xd0026400) = 1;
    W(0xd0037240) = 1;
    W(sb + 0x37240) = 1;
    uint32_t t0 = get_us_clock(), last = base, lm = t0, off = 0;
    for (;;)
    {
        uint32_t live = W(0xd0026408) & 0x3fffffff, now = get_us_clock();
        if (live != last) { last = live; lm = now; }
        off = live - base;
        if (off >= frame - pitch && off <= frame) break;
        if (now - lm > 100000 || now - t0 > 300000) break;
        if (off + 0x80000 < frame) msleep(1);
    }
    *us = get_us_clock() - t0;
    W(0xd0026400) = 0;
    return off;
}

static void try_kick(int row, uint32_t sb, uint32_t base, uint32_t frame, uint32_t pitch)
{
    uint32_t us = 0, off = kick(sb, base, frame, pitch, &us);
    page[row][0] = off;
    page[row][1] = us;
    page[row][2] = (off >= frame - pitch) ? 1 : 0;
}

static void set_sel(uint32_t sel)
{
    if (P0[0] == 8)
    {
        P0[1] = sel;
        P0[2] = 0;
    }
}

static void capture(void)
{
    memset(page, 0, sizeof(page));
    page[0][0] = 0x4b53454c; /* KSEL */
    page[0][1] = video_mode_resolution | video_mode_fps << 8 | lv << 16 | RECORDING_STATE << 24;
    uint32_t geom = shamem_read(0xd0026410);
    page[0][2] = geom;
    page[1][0] = shamem_read(0xd003724c);
    page[1][1] = shamem_read(0xd0026408);
    page[1][2] = P0[1];

    if (!(lv && video_mode_resolution == 0 && video_mode_fps == 25 && RECORDING_STATE == 0))
        return;
    if (geom != 0x05090fc0 && geom != 0x04f00f5e)
    {
        page[0][0] = 0xe1;
        return;
    }

    uint32_t pitch = geom & 0xffff;
    uint32_t rows = (geom >> 16) + 1;
    uint32_t frame = pitch * rows;
    uint32_t sb = W(0x41ac14b8) | 0x40000000;
    uint32_t base = shamem_read(0xd0026408) & 0x3fffffff;
    if (!base)
        base = 0x06201988;
    uint32_t sel0 = P0[1];

    call("lv_save_raw", 1);
    msleep(200);
    try_kick(2, sb, base, frame, pitch);

    set_sel(0x8);
    msleep(100);
    call("lv_save_raw", 1);
    msleep(200);
    try_kick(3, sb, base, frame, pitch);
    page[3][2] |= (P0[1] & 0xff) << 8; /* sel after */

    set_sel(0x2c);
    msleep(100);
    call("lv_save_raw", 1);
    msleep(200);
    try_kick(4, sb, base, frame, pitch);
    page[4][2] |= (P0[1] & 0xff) << 8;

    set_sel(sel0); /* restore */
    call("lv_save_raw", 0);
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
