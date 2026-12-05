/* 5D4.133 read-only: during a stock HD120P recording, find RAM words that hold
 * the packed preview/encoder source addresses (stage +24, alternating), to
 * locate the table that feeds job +7C. Scans cached RAM 0x10000..0x04000000. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"

const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define ROW_TAG 0x48470000
#define HD120_STAGE_PTR 0x00007bdc
#define MAX_HITS 24
#define MAX_ADDRS 150
#define ROWS (3 + 2 * MAX_HITS + MAX_ADDRS / 3)
#define SCAN_START 0x00010000
#define SCAN_END 0x04000000

static uint32_t page[ROWS][3];
static unsigned next_row;

static int valid(uint32_t a) { uint32_t p = a & 0x3fffffff; return !(a & 0x80000003) && p >= 0x10000 && p < 0x40000000; }

static void capture(void)
{
    memset(page, 0, sizeof(page));
    page[0][0] = 1;
    if (WORD(0xfe1129f0) != HD120_STAGE_PTR)
        return;
    uint32_t stage = WORD(HD120_STAGE_PTR);
    page[0][1] = RECORDING_STATE;
    page[0][2] = stage;
    if (!valid(stage))
        return;
    /* Learn both alternating sources (up to 200 ms). */
    uint32_t a = WORD(stage + 0x24) & 0x3fffffff, b = 0;
    uint32_t t = get_ms_clock();
    while ((uint32_t)get_ms_clock() - t < 200) {
        uint32_t v = WORD(stage + 0x24) & 0x3fffffff;
        if (v != a) { b = v; break; }
        msleep(2);
    }
    page[1][0] = a; page[1][1] = b; page[1][2] = (uint32_t)get_ms_clock() - t;
    if (!a || a < 0x10000)
        return;
    unsigned hits = 0, total = 0;
    t = get_ms_clock();
    for (uint32_t p = SCAN_START; p < SCAN_END; p += 4) {
        uint32_t v = WORD(p) & 0x3fffffff;
        if (p == (uint32_t)&page[0][0])
            p = (uint32_t)page + sizeof(page) - 4; /* skip this probe's own buffer */
        else if ((v == a || (b && v == b)) && p != stage + 0x24) {
            if (total < MAX_ADDRS)
                page[3 + 2 * MAX_HITS + total / 3][total % 3] = p;
            ++total;
            if (hits < MAX_HITS) {
                uint32_t (*r)[3] = &page[3 + 2 * hits];
                r[0][0] = p; r[0][1] = WORD(p); r[0][2] = WORD(p - 4);
                r[1][0] = WORD(p + 4); r[1][1] = WORD(p - 8); r[1][2] = WORD(p + 8);
                ++hits;
            }
        }
        if ((p & 0xfffff) == 0xffffc)
            msleep(1);
    }
    page[2][0] = hits; page[2][1] = total; page[2][2] = (uint32_t)get_ms_clock() - t;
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
