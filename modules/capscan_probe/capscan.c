/* 5D4.133: read-only RAM scan for the 1080p capture-path parameter block
 * (FEA07A8E's P: +0 EDMAC channel 8 ... +8 16-bit flag, +0xC width 1824, +0x10 rows 774).
 * Scans 0x4000..0x10000000 (cacheable alias, reads only) for words 1824 followed by 774/775,
 * plus any 1824 with 8 at -0xC. Rows: 0 tag/count/mode, then up to 7 hits:
 * {address, word[-0xC] (ch?) | word[-8] << 16 ... } as {addr, w[-3], w[-2]} and {w[-1], w[+1], w[+2]}.
 */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"

const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x43530000
#define ROWS 16

static uint32_t page[ROWS][3];
static unsigned int next_row;

static void capture(void)
{
    memset(page, 0, sizeof(page));
    page[0][0] = 0x43415053;
    page[0][2] = video_mode_resolution | video_mode_fps << 8 | lv << 16;
    unsigned hits = 0;
    const uint32_t *p = (const uint32_t *)0x4000;
    const uint32_t *end = (const uint32_t *)0x10000000;
    for (; p < end; p++)
    {
        if (p[0] != 1824)
            continue;
        if (!(p[1] == 774 || p[1] == 775 || p[-3] == 8))
            continue;
        if (hits < 7)
        {
            page[1 + 2 * hits][0] = (uint32_t)p;
            page[1 + 2 * hits][1] = p[-3];
            page[1 + 2 * hits][2] = p[-2];
            page[2 + 2 * hits][0] = p[-1];
            page[2 + 2 * hits][1] = p[1];
            page[2 + 2 * hits][2] = p[2];
        }
        hits++;
    }
    page[0][1] = hits;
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
