/* 5D4.133: noise-filtered diff of Omar's engine-register shadow (D0000000..D0080000) between normal
 * 16-bit and packed-14 1080p LV. In each state, 10 snapshots 40 ms apart; a word counts only if it is
 * constant across all 10. Reports words constant in both states but different.
 * Call 1 (normal, --reload-probe): sample, then set packed selector D+0x328 = 7 (RAM). MENU.
 * Call 2 (packed, --probe-words only): sample, diff, restore selector to -1.
 * Rows: 0 {phase|flags, unstable count, diffs}, then up to 100 {offset, normal, packed}. Read-only on
 * engine registers. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x53530000
#define ROWS 101
#define N (0x80000 / 4)
static uint32_t page[ROWS][3];
static unsigned int next_row;
static uint32_t *val0, *val1;
static uint8_t *bad0, *bad1;
static int phase;
static unsigned sample(const volatile uint32_t *sh, uint32_t *val, uint8_t *bad)
{
    for (unsigned i = 0; i < N; i++) { val[i] = sh[i]; bad[i] = 0; }
    for (int k = 1; k < 10; k++)
    {
        msleep(40);
        for (unsigned i = 0; i < N; i++) if (sh[i] != val[i]) bad[i] = 1;
    }
    unsigned n = 0;
    for (unsigned i = 0; i < N; i++) n += bad[i];
    return n;
}
static void capture(void)
{
    memset(page, 0, sizeof(page));
    uint32_t base = *(volatile uint32_t *)0x41ac14b8;
    const volatile uint32_t *sh = (const volatile uint32_t *)(base | 0x40000000);
    volatile uint32_t *sel = (volatile uint32_t *)(0x406a6fa0 + 0x328);
    if (phase == 0)
    {
        if (!(lv && video_mode_resolution == 0 && RECORDING_STATE == 0 && *sel == 0xffffffff &&
              shamem_read(0xd003724c) == 0x120))
            { page[0][0] = 0xe1; return; }
        val0 = malloc(N * 4); bad0 = malloc(N); val1 = malloc(N * 4); bad1 = malloc(N);
        if (!val0 || !bad0 || !val1 || !bad1) { page[0][0] = 0xe2; return; }
        page[0][1] = sample(sh, val0, bad0);
        *sel = 7;
        phase = 1; page[0][0] = 1;
        return;
    }
    if (phase != 1 || shamem_read(0xd003724c) != 0x20) { page[0][0] = 0xe3; if (*sel == 7) *sel = 0xffffffff; return; }
    page[0][1] = sample(sh, val1, bad1);
    unsigned n = 0, total = 0;
    for (unsigned i = 0; i < N; i++)
        if (!bad0[i] && !bad1[i] && val0[i] != val1[i])
        {
            if (n < 100) { page[1 + n][0] = i * 4; page[1 + n][1] = val0[i]; page[1 + n][2] = val1[i]; n++; }
            total++;
        }
    page[0][2] = total;
    if (*sel == 7) *sel = 0xffffffff;
    phase = 2; page[0][0] = 2;
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row) capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
