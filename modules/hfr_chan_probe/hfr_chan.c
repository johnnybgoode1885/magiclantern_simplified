/* 5D4.133 read-only: during stock HD120P recording, sample every EDMAC channel
 * shadow block (stride 0x100) in D0020000..D002FFFF and D0050000..D005FFFF for
 * start (+08) and cursor (+0x14?) words inside the packed buffers A/B (1.8 MB
 * each). Reports per channel: hits on A, hits on B, last start, last word+0x14. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"

const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define PHYS(v) ((v) & 0x3fffffff)
#define ROW_TAG 0x48430000
#define SPAN 0x1c2000
#define MAXCH 40
#define ROWS (2 + 2 * MAXCH)

static uint32_t page[ROWS][3];
static unsigned next_row;

static void capture(void)
{
    memset(page, 0, sizeof(page));
    page[0][0] = 1;
    if (WORD(0xfe1129f0) != 0x7bdc) return;
    uint32_t stage = WORD(0x7bdc);
    uint32_t shadow = WORD(0x9fe8) | 0x40000000;
    uint32_t a = PHYS(WORD(stage + 0x24)), b = 0, t = get_ms_clock();
    while (!b && (uint32_t)get_ms_clock() - t < 200) {
        uint32_t v = PHYS(WORD(stage + 0x24));
        if (v != a) b = v;
    }
    page[0][1] = a; page[0][2] = b;
    page[1][0] = shadow;
    if (!b) return;
    static uint16_t hitA[0x200], hitB[0x200];
    static uint32_t last[0x200], lastc[0x200];
    memset(hitA, 0, sizeof(hitA)); memset(hitB, 0, sizeof(hitB));
    for (unsigned rep = 0; rep < 40; ++rep) {
        for (unsigned i = 0; i < 0x200; ++i) {
            uint32_t blk = shadow + (i < 0x100 ? 0x20000 : 0x50000 - 0x100 * 0x100) + i * 0x100;
            for (unsigned off = 0; off < 0x20; off += 4) {
                uint32_t v = PHYS(WORD(blk + off));
                if (v - a < SPAN) { ++hitA[i]; last[i] = v; lastc[i] = off; }
                else if (v - b < SPAN) { ++hitB[i]; last[i] = v; lastc[i] = off; }
            }
        }
        msleep(2);
    }
    unsigned n = 0;
    for (unsigned i = 0; i < 0x200 && n < MAXCH; ++i) {
        if (!hitA[i] && !hitB[i]) continue;
        uint32_t (*r)[3] = &page[2 + 2 * n];
        r[0][0] = 0xd0000000 + (i < 0x100 ? 0x20000 : 0x50000 - 0x100 * 0x100) + i * 0x100;
        r[0][1] = hitA[i]; r[0][2] = hitB[i];
        r[1][0] = last[i]; r[1][1] = lastc[i];
        ++n;
    }
    page[1][1] = n;
}

void rawprobe_run(uint32_t result[4])
{
    if (!next_row) capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
