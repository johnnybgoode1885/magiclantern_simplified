/* 5D4.133: PREWIN2/LTKIDS geom — lv_save_raw + enable sync + PepperPack2 kick.
 * RAM only. 1080p25 idle LV. Rows: 0 tag/mode/geom, 1 pack/addr/sel,
 * 2 idle moves, 3 after save_raw, 4 kick_off/us/ok */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"

const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x53540000
#define ROWS 5
#define W(a) (*(volatile uint32_t *)(uintptr_t)(a))

static const uint32_t regs[12] = {
    0x1178, 0x1224, 0x124c, 0x1274, 0x12c4, 0x13c4, 0x1524,
    0x79f0, 0x79f8, 0x7a124, 0x7a24c, 0x7a324
};
static uint32_t page[ROWS][3];
static unsigned int next_row;

static void sample_move(uint32_t reg, uint32_t ms, uint32_t *moved, uint32_t *maxd)
{
    uint32_t a0 = W(reg) & 0x3fffffff, t0 = get_ms_clock(), m = 0, mx = 0;
    while ((int)(get_ms_clock() - t0) < (int)ms)
    {
        uint32_t a = W(reg) & 0x3fffffff;
        if (a != a0)
        {
            m++;
            if (a > a0 && a - a0 > mx) mx = a - a0;
            a0 = a;
        }
    }
    *moved = m;
    *maxd = mx;
}

static uint32_t kick_once(uint32_t sb, uint32_t base, uint32_t frame, uint32_t pitch, uint32_t *us)
{
    for (int i = 0; i < 12; i++)
        W(0xd0000000 + regs[i]) = W(sb + regs[i]);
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

static void capture(void)
{
    memset(page, 0, sizeof(page));
    page[0][0] = 0x5354524d;
    page[0][1] = video_mode_resolution | video_mode_fps << 8 | lv << 16 | RECORDING_STATE << 24;
    uint32_t geom = shamem_read(0xd0026410);
    page[0][2] = geom;
    page[1][0] = shamem_read(0xd003724c);
    page[1][1] = shamem_read(0xd0026408);
    page[1][2] = W(0x56a30 + 4);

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

    uint32_t m8 = 0, x8 = 0, m1 = 0, x1 = 0, m41 = 0, x41 = 0;
    sample_move(0xd0026408, 100, &m8, &x8);
    sample_move(0xd0004208, 100, &m1, &x1);
    sample_move(0xd0058c08, 100, &m41, &x41);
    page[2][0] = m8 | (m1 << 16);
    page[2][1] = x8;
    page[2][2] = m41;

    /* Single enable only — off/on toggle can wedge PepperPack2 (module bug). */
    call("lv_save_raw", 1);
    *(volatile uint32_t *)0xb7f8 = 1;
    sample_move(0xd0026408, 400, &m8, &x8);
    sample_move(0xd0004208, 100, &m1, &x1);
    page[3][0] = m8 | (m1 << 16);
    page[3][1] = x8;
    page[3][2] = *(volatile uint32_t *)0xb7f8; /* expect 1 */

    uint32_t base = shamem_read(0xd0026408) & 0x3fffffff;
    if (!base)
        base = 0x06201988;
    uint32_t us = 0, off = kick_once(sb, base, frame, pitch, &us);
    page[4][0] = off;
    page[4][1] = us;
    page[4][2] = (off >= frame - pitch) ? 1 : 0;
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
