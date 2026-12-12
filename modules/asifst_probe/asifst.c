/* 5D4.133 asifst: read-only snapshot of Canon's ASIF (AudioCtrl/AudioStream.c) object and its state objects.
 * ASIF object = [0x11124] (literal FE27AE00); +0xB74 = last start/stop result (FE27ACFE).
 * Rows 0..21: obj words +0x00..+0x104 (3 per row). Row 22: {obj+B70, obj+B74, obj+B78}.
 * Rows 23..31: up to 3 state objects found among obj words whose [0] points to "StateObject":
 *   {ptr, [ptr+0x04] name ptr, [ptr+0x1C] current state} then {[+0x14], [+0x18], [+0x20]} then name chars.
 * Also row 0 col 0 replaced by obj pointer. Music: rows read A5A4 too? no: row 31 {A5A4+1C, A5A4+04, [A5A4+20]}. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x41530000
#define ROWS 32
#define W(a) (*(volatile uint32_t *)(uintptr_t)(a))
static uint32_t page[ROWS][3];
static unsigned int next_row;
static int done;
static int ram(uint32_t p, uint32_t n) { return p >= 0x1000 && p + n < 0x40000000 && !(p & 3); }
static int is_stobj(uint32_t p)
{
    if (!ram(p, 0x24)) return 0;
    uint32_t s = W(p);
    if (!((s >= 0xfe000000 && s < 0xfffffff0) || ram(s, 12))) return 0;
    const char *c = (const char *)s;
    return c[0] == 'S' && c[1] == 't' && c[2] == 'a' && c[3] == 't' && c[4] == 'e' && c[5] == 'O';
}
static void capture(void)
{
    memset(page, 0, sizeof(page));
    uint32_t obj = W(0x11124);
    if (!ram(obj, 0xc00)) { page[0][0] = 0xe1; page[0][1] = obj; return; }
    for (int i = 0; i < 66; i++) page[i / 3][i % 3] = W(obj + 4 * i);
    page[0][0] = obj;
    page[22][0] = W(obj + 0xb70); page[22][1] = W(obj + 0xb74); page[22][2] = W(obj + 0xb78);
    int r = 23;
    for (int i = 0; i < 0x2e0 && r + 3 <= 31; i++)
    {
        uint32_t p = W(obj + 4 * i);
        if (!is_stobj(p)) continue;
        page[r][0] = p | (i << 24 & 0) ; page[r][1] = W(p + 4); page[r][2] = W(p + 0x1c);
        page[r + 1][0] = W(p + 0x14); page[r + 1][1] = W(p + 0x18); page[r + 1][2] = 4 * i;
        uint32_t n = W(p + 4);
        if ((n >= 0xfe000000 && n < 0xfffffff0) || ram(n, 12)) { page[r + 2][0] = W(n); page[r + 2][1] = W(n + 4); page[r + 2][2] = W(n + 8); }
        r += 3;
    }
    page[31][0] = W(0xa5a4 + 0x1c); page[31][1] = W(0xa5a4 + 0x04); page[31][2] = W(0xa5a4 + 0x20);
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row && !done) { capture(); done = 1; }
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
