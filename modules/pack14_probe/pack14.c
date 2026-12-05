/* 5D4.133: toggle PepperPack instance 2 (0xd003724c) between 0x120 and 0x020.
 * VOLATILE engine register only (restart restores Canon's value). Requires operator approval.
 *
 * Hypothesis (FINDINGS "PACK32 / Bayer setup read ..."): 0x120 = 14-bit values in
 * 16-bit words (1080p EDMAC 8 today), 0x020 = packed 14-bit.
 * Each run: only in 1080p25 movie LV, not recording. If the register (shadow) is 0x120,
 * write 0x020; if 0x020, write 0x120 back; anything else: no write. Written exactly as
 * Canon's FEA6FE6C does: physical register and engine shadow ([0x1ac14b8] + 0x3724c).
 * Then samples EDMAC 8 (0xd0026400) live pointer every 5 ms for 300 ms.
 * Rows: 0 tag/mode/state, 1 before/after/action, 2 shadow base/geometry/addr,
 *       3 samples count/min offset/max offset, 4 completions seen (pointer wraps), 5..7 first 9 offsets
 */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"

const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x50310000
#define ROWS 8
#define WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define PACK2_REG 0xd003724c
#define EDMAC8 0xd0026400

static uint32_t page[ROWS][3];
static unsigned int next_row;

static void capture(void)
{
    memset(page, 0, sizeof(page));
    page[0][0] = 0x52455354;
    page[0][1] = video_mode_resolution | video_mode_fps << 8;
    page[0][2] = lv | RECORDING_STATE << 8 | is_movie_mode() << 16;
    if (!(lv && is_movie_mode() && video_mode_resolution == 0 && video_mode_fps == 25 &&
          RECORDING_STATE == 0))
        return;
    uint32_t shadow_base = WORD(0x01ac14b8);
    page[2][0] = shadow_base;
    if (shadow_base < 0x4000 || shadow_base > 0x1fff0000)
        return;     /* unexpected: no write */
    volatile uint32_t *shadow = (volatile uint32_t *)(shadow_base + 0x37000 + 0x24c);
    uint32_t before = shamem_read(PACK2_REG);
    page[1][0] = before;
    page[1][2] = *shadow;
    /* RESTORE build: always write Canon's 0x120 back if the shadow holds 0x020 or 0x120. */
    uint32_t value = 0x120;
    if (*shadow != 0x020 && *shadow != 0x120)
        return;
    int old = cli();
    WORD(PACK2_REG) = value;
    *shadow = value;
    sei(old);
    page[1][1] = shamem_read(PACK2_REG);
    page[0][0] |= value == 0x020 ? 0x10000000 : 0x20000000;   /* 1=set packed, 2=restored */

    msleep(120);
    uint32_t base = shamem_read(EDMAC8 + 8) & 0x3fffffff;
    page[2][1] = shamem_read(EDMAC8 + 0x10);
    page[2][2] = base;
    uint32_t n = 0, mn = 0xffffffff, mx = 0, wraps = 0, prev = 0;
    for (int i = 0; i < 60; i++)
    {
        uint32_t live = WORD(EDMAC8 + 8) & 0x3fffffff;
        uint32_t off = live - (shamem_read(EDMAC8 + 8) & 0x3fffffff);
        if (n < 9)
            page[5 + n / 3][n % 3] = off;
        if (off < mn) mn = off;
        if (off > mx && off < 0x01000000) mx = off;
        if (i && live < prev) wraps++;
        prev = live;
        n++;
        msleep(5);
    }
    page[3][0] = n; page[3][1] = mn; page[3][2] = mx;
    page[4][0] = wraps;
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
