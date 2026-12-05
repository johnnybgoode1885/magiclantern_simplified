/* 5D4.133 read-only: during stock HD120P recording, sample candidate words that
 * hold the packed source address every ~0.25 ms for up to 120 ms and log each
 * change with a microsecond timestamp, to order them per frame. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"

const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define ROW_TAG 0x484f0000
#define NMON 8
#define MAX_EVENTS 240
#define ROWS (3 + MAX_EVENTS)

static uint32_t page[ROWS][3];
static unsigned next_row;

static int valid(uint32_t a) { uint32_t p = a & 0x3fffffff; return !(a & 0x80000003) && p >= 0x4000 && p < 0x20000000; }

static void capture(void)
{
    memset(page, 0, sizeof(page));
    page[0][0] = 1;
    if (WORD(0xfe1129f0) != 0x7bdc || WORD(0xfe0f6864) != 0x7bd4) return;
    uint32_t stage = WORD(0x7bdc), ctx = WORD(0x7bd4);
    uint32_t shadow = WORD(0x9fe8) | 0x40000000;
    page[0][1] = RECORDING_STATE;
    page[0][2] = stage;
    page[1][0] = ctx;
    if (!valid(stage) || !valid(ctx) || !valid(shadow)) return;
    uint32_t mon[NMON] = {
        stage + 0x24, ctx + 0x7c, ctx + 0x80, 0x365f0, 0x366cc, 0x47704,
        shadow + 0x26908, shadow + 0x58a08,
    };
    uint32_t last[NMON];
    for (unsigned m = 0; m < NMON; ++m) last[m] = WORD(mon[m]);
    page[1][1] = last[1]; page[1][2] = last[2];
    page[2][0] = last[0]; page[2][1] = last[6]; page[2][2] = last[7];
    unsigned events = 0;
    for (unsigned m = 0; m < NMON; ++m) mon[m] |= 0x40000000; /* uncached reads */
    for (unsigned m = 0; m < NMON; ++m) last[m] = WORD(mon[m]);
    uint32_t t0 = get_us_clock();
    for (unsigned it = 0; it < 400000 && events < MAX_EVENTS; ++it) {
        uint32_t now = get_us_clock() - t0;
        if (now > 120000) break;
        for (unsigned m = 0; m < NMON && events < MAX_EVENTS; ++m) {
            uint32_t v = WORD(mon[m]);
            if (v != last[m]) {
                page[3 + events][0] = now;
                page[3 + events][1] = m;
                page[3 + events][2] = v;
                last[m] = v;
                ++events;
            }
        }
        if ((it & 1023) == 1023) msleep(1);
    }
    page[0][0] = 1 | events << 8;
}

void rawprobe_run(uint32_t result[4])
{
    if (!next_row) capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
