/* 5D4.133: in PREWIN2 2304x1290 packed LV, try to get EDMAC 8 moving (RAM only).
 * Requires geom 0x05090FC0 + pack 0x20 (after fhdgeo / lossless arm + MENU).
 * Phase A: sample live ptr 100 ms (is Canon streaming?).
 * Phase B: restore 12 enables from current shadow (no-op if already set), kick
 *   ch8 into Canon buf 0x06201988 + PepperPack 2, poll for progress.
 * Phase C: same kick into ML heap buffer if allocated.
 * Rows: 0 tag/mode/geom, 1 pack/sel/addr0, 2 idle samples/moved/max_off,
 *       3 kick_off/us/stall, 4 enables_changed bitmask-ish */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"

const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x464b0000
#define ROWS 5
#define W(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define FRAME (4032u * 1290u)
#define PITCH 4032u

static const uint32_t regs[12] = { 0x1178, 0x1224, 0x124c, 0x1274, 0x12c4, 0x13c4, 0x1524,
                                   0x79f0, 0x79f8, 0x7a124, 0x7a24c, 0x7a324 };
static uint32_t page[ROWS][3];
static unsigned int next_row;

static uint32_t kick_once(uint32_t sb, uint32_t base, uint32_t *us)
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
        if (off >= FRAME - PITCH && off <= FRAME) break;
        if (now - lm > 80000 || now - t0 > 250000) break;
        if (off + 0x80000 < FRAME) msleep(1);
    }
    *us = get_us_clock() - t0;
    W(0xd0026400) = 0;
    return off;
}

static void capture(void)
{
    memset(page, 0, sizeof(page));
    page[0][0] = 0x464b4943; /* FKIC */
    page[0][1] = video_mode_resolution | video_mode_fps << 8 | lv << 16 | RECORDING_STATE << 24;
    page[0][2] = shamem_read(0xd0026410);
    page[1][0] = shamem_read(0xd003724c);
    page[1][1] = W(0x406a6fa0 + 0x328);
    page[1][2] = shamem_read(0xd0026408);

    if (!(lv && video_mode_resolution == 0 && video_mode_fps == 25 && RECORDING_STATE == 0))
        return;
    if (page[0][2] != 0x05090fc0 || page[1][0] != 0x20)
    {
        page[0][0] = 0xe1; /* wrong state */
        return;
    }

    uint32_t sb = W(0x41ac14b8) | 0x40000000;
    /* A: idle sample */
    uint32_t a0 = W(0xd0026408) & 0x3fffffff, moved = 0, max_delta = 0;
    uint32_t t0 = get_us_clock();
    while (get_us_clock() - t0 < 100000)
    {
        uint32_t a = W(0xd0026408) & 0x3fffffff;
        if (a != a0)
        {
            moved++;
            if (a > a0 && a - a0 > max_delta) max_delta = a - a0;
            a0 = a;
        }
    }
    page[2][0] = moved;
    page[2][1] = max_delta;
    page[2][2] = shamem_read(0xd0026400);

    /* B: ensure enables match shadow (write-through), kick Canon buffer */
    int chg = 0;
    for (int i = 0; i < 12; i++)
    {
        uint32_t v = W(sb + regs[i]);
        if (W(0xd0000000 + regs[i]) != v)
        {
            W(0xd0000000 + regs[i]) = v;
            chg++;
        }
    }
    page[4][0] = chg;
    uint32_t us = 0, off = kick_once(sb, 0x06201988, &us);
    page[3][0] = off;
    page[3][1] = us;
    page[3][2] = (off >= FRAME - PITCH) ? 1 : 0;
    page[4][1] = shamem_read(0xd0026408);
    page[4][2] = shamem_read(0xd0037240);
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
