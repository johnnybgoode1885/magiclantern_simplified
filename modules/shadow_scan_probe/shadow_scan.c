/* 5D4.133 read-only: during stock recording, scan the whole 1 MiB engine
 * register shadow (D0000000..D00FFFFF images) 4 times for words that point
 * into packed buffers A/B (learned from writer D0058108, 16 MiB span each). */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"

const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define PHYS(v) ((v) & 0x3fffffff)
#define ROW_TAG 0x53530000
#define MAXHIT 60
#define ROWS (2 + MAXHIT)
#define SPAN 0x01200000

static uint32_t page[ROWS][3];
static unsigned next_row;

static void capture(void)
{
    memset(page, 0, sizeof(page));
    page[0][0] = 1;
    uint32_t shadow = WORD(0x9fe8) | 0x40000000;
    uint32_t w1 = shadow + 0x58108;
    uint32_t a = PHYS(WORD(w1)), b = 0, t = get_ms_clock();
    while (!b && (uint32_t)get_ms_clock() - t < 200) {
        uint32_t v = PHYS(WORD(w1));
        if (v != a) b = v;
        msleep(1);
    }
    page[0][1] = a; page[0][2] = b; page[1][0] = RECORDING_STATE;
    if (!b) return;
    unsigned n = 0;
    for (unsigned rep = 0; rep < 4; ++rep) {
        for (uint32_t off = 0; off < 0x100000; off += 4) {
            if ((off & 0xffff) == 0) msleep(1);
            uint32_t v = PHYS(WORD(shadow + off));
            int ia = v - a < SPAN, ib = v - b < SPAN;
            if (!ia && !ib) continue;
            unsigned k;
            for (k = 0; k < n; ++k) if (page[2 + k][0] == 0xd0000000 + off) break;
            if (k == n) {
                if (n == MAXHIT) continue;
                page[2 + n][0] = 0xd0000000 + off; ++n;
            }
            page[2 + k][ia ? 1 : 2] += 1;
        }
        msleep(3);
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
