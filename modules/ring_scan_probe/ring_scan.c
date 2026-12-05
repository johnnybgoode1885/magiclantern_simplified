/* 5D4.133 read-only, any movie mode while recording: learn the two packed
 * buffers from reader 48 (D0058A08) or writer D0058108, locate the VramCtrl
 * {addr,state}x2 heap ring, scan all EDMAC shadows for channels inside the two
 * buffers, and record encoder W/H/fps/codec. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"

const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define PHYS(v) ((v) & 0x3fffffff)
#define ROW_TAG 0x52530000
#define MAXCH 24
#define ROWS (5 + 2 * MAXCH)

static uint32_t page[ROWS][3];
static unsigned next_row;

static uint32_t find_ring(uint32_t a, uint32_t b)
{
    for (uint32_t p = 0x00400000; p < 0x02000000; p += 4) {
        uint32_t v = PHYS(WORD(p));
        if (v != a && v != b) continue;
        uint32_t w = PHYS(WORD(p + 8));
        if (!((v == a && w == b) || (v == b && w == a))) continue;
        if (WORD(p + 4) > 3 || WORD(p + 12) > 3) continue;
        return p;
    }
    return 0;
}

static void learn(uint32_t reg, uint32_t *a, uint32_t *b)
{
    *a = PHYS(WORD(reg)); *b = 0;
    uint32_t t = get_ms_clock();
    while (!*b && (uint32_t)get_ms_clock() - t < 150) {
        uint32_t v = PHYS(WORD(reg));
        if (v != *a) *b = v;
        msleep(1);
    }
}

static void capture(void)
{
    memset(page, 0, sizeof(page));
    page[0][0] = 1;
    uint32_t shadow = WORD(0x9fe8) | 0x40000000;
    page[0][1] = RECORDING_STATE;
    uint32_t enc = WORD(0xef28);
    if ((enc & 0x80000003) == 0 && PHYS(enc) > 0x10000) {
        page[0][2] = WORD(enc + 0xf1c) << 16 | (WORD(enc + 0xf20) & 0xffff);
        page[1][0] = WORD(enc + 0xf0c);
        page[1][1] = WORD(enc + 0xf10);
        page[1][2] = WORD(enc + 0xf08);
    }
    uint32_t a, b;
    learn(shadow + 0x58a08, &a, &b);      /* reader 48 */
    page[2][0] = a; page[2][1] = b; page[2][2] = 48;
    if (!b) {
        learn(shadow + 0x58108, &a, &b);  /* writer */
        page[2][0] = a; page[2][1] = b; page[2][2] = 0x81;
    }
    if (!b) return;
    page[3][0] = find_ring(a, b);
    if (page[3][0]) {
        page[3][1] = WORD(page[3][0] - 8);
        page[3][2] = WORD(page[3][0] + 4) | WORD(page[3][0] + 12) << 8;
    }
    static uint16_t hitA[0x200], hitB[0x200];
    static uint32_t last[0x200], geo[0x200];
    memset(hitA, 0, sizeof(hitA)); memset(hitB, 0, sizeof(hitB));
    uint32_t span = 0x01000000; /* any start/cursor inside 16 MB of a buffer */
    for (unsigned rep = 0; rep < 40; ++rep) {
        for (unsigned i = 0; i < 0x200; ++i) {
            uint32_t blk = shadow + (i < 0x100 ? 0x20000 : 0x50000 - 0x10000) + i * 0x100;
            for (unsigned off = 0; off < 0x20; off += 4) {
                uint32_t v = PHYS(WORD(blk + off));
                if (v - a < span && v - a < (b > a ? b - a : span)) { ++hitA[i]; last[i] = v; geo[i] = WORD(blk + 0x10); }
                else if (v - b < span && v - b < (a > b ? a - b : span)) { ++hitB[i]; last[i] = v; geo[i] = WORD(blk + 0x10); }
            }
        }
        msleep(2);
    }
    unsigned n = 0;
    for (unsigned i = 0; i < 0x200 && n < MAXCH; ++i) {
        if (!hitA[i] && !hitB[i]) continue;
        uint32_t (*r)[3] = &page[5 + 2 * n];
        r[0][0] = 0xd0000000 + (i < 0x100 ? 0x20000 : 0x50000 - 0x10000) + i * 0x100;
        r[0][1] = hitA[i]; r[0][2] = hitB[i];
        r[1][0] = last[i]; r[1][1] = geo[i];
        ++n;
    }
    page[4][0] = n;
}

void rawprobe_run(uint32_t result[4])
{
    if (!next_row) capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
