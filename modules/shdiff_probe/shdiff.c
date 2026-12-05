/* 5D4.133: read-only diff of Omar's engine-register shadow (D0000000..D0080000 mirrored at
 * [0x01AC14B8] + offset, e.g. D003724C <-> base + 0x3724C) between two moments.
 * Call 1 (after --reload-probe): snapshot 512 KiB into a heap buffer.
 * Later calls (same loaded probe, --probe-words only): compare and list up to 100 changed words
 * {offset, old, new}; the snapshot is then replaced by the current state.
 * Sequence: call 1 normal (snapshot); call 2 normal (noise diff) and then sets the packed selector
 * D+0x328 = 7 (RAM, as capmode); Restart LV (MENU); call 3 = diff normal->packed and restores
 * the selector to -1 (LV restart needed again to return to 16-bit).
 * Rows: 0 {phase|count<<8, base, changed words total}, then up to 100 diff rows. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x53440000
#define ROWS 101
#define SPAN 0x80000
static uint32_t page[ROWS][3];
static unsigned int next_row;
static uint32_t *snap;
static int calls;
static void capture(void)
{
    memset(page, 0, sizeof(page));
    uint32_t base = *(volatile uint32_t *)0x41ac14b8;
    page[0][1] = base;
    if (base < 0x4000 || base > 0x1ff00000) { page[0][0] = 0xe1; return; }
    const volatile uint32_t *sh = (const volatile uint32_t *)(base | 0x40000000);
    calls++;
    if (!snap)
    {
        snap = malloc(SPAN);
        if (!snap) { page[0][0] = 0xe2; return; }
        for (unsigned i = 0; i < SPAN / 4; i++) snap[i] = sh[i];
        page[0][0] = 1 | calls << 8;
        return;
    }
    unsigned n = 0, total = 0;
    for (unsigned i = 0; i < SPAN / 4; i++)
    {
        uint32_t v = sh[i];
        if (v != snap[i])
        {
            if (n < 100) { page[1 + n][0] = i * 4; page[1 + n][1] = snap[i]; page[1 + n][2] = v; n++; }
            total++;
            snap[i] = v;
        }
    }
    page[0][0] = 2 | calls << 8;
    page[0][2] = total;
    volatile uint32_t *sel = (volatile uint32_t *)(0x406a6fa0 + 0x328);
    if (calls == 2 && *sel == 0xffffffff && *(volatile uint32_t *)0x40056a34 == 0x33)
        *sel = 7, page[0][0] |= 0x10000;           /* packed selector set */
    else if (calls >= 3 && *sel == 7)
        *sel = 0xffffffff, page[0][0] |= 0x20000;  /* restored */
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row) capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
