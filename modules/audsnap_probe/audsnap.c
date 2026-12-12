/* 5D4.133 audsnap: snapshot Canon audio state (A) before, (B) during and (C) after one music ADC stream
 * start/stop (same calls as the recorder: FE27493C(1), FE274232, FE27412A). RAM only, no card writes.
 * Regions per snapshot (words): A5A4+0..2C (12), [A5A4+20]+0..A4 (42), A588+0..3C (16), [A588+8]+0..2C (12),
 * [A588+C]+0..2C (12), [A5D0]+0..3C (16), ASIF [11124]+0..5C (24), ASIF+B30..B7C (20) = 154 words.
 * Row 0 {status, callbacks, bytes}. Rows 1..: snapshot words in order A, B, C, 3 per row (154 words = 51.33 rows,
 * each snapshot padded to 52 rows): A rows 1..52, B 53..104, C 105..156. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x53000000
#define ROWS 160
#define SROWS 52
#define W(a) (*(volatile uint32_t *)(uintptr_t)(a))
static uint32_t page[ROWS][3];
static unsigned int next_row;
static int done;
static volatile uint32_t ncb, nbytes, stop_seen;
static uint32_t param[9];
static void rec_cb(uint32_t r0, uint32_t obj) { ncb++; uint32_t s = W(obj + 0xd8); if (s < 0x100000) nbytes += s; }
static void stop_cb(uint32_t r0, uint32_t r1) { stop_seen++; }
static int ram(uint32_t p) { return p >= 0x1000 && p < 0x3ff00000 && !(p & 3); }
static uint32_t *put_region(uint32_t *o, uint32_t base, int n)
{
    for (int i = 0; i < n; i++) *o++ = ram(base) ? W(base + 4 * i) : 0xdead0000;
    return o;
}
static void snap(int k)
{
    uint32_t *o = &page[1 + k * SROWS][0];
    o = put_region(o, 0xa5a4, 12);
    o = put_region(o, W(0xa5a4 + 0x20), 42);
    o = put_region(o, 0xa588, 16);
    o = put_region(o, W(0xa588 + 8), 12);
    o = put_region(o, W(0xa588 + 0xc), 12);
    o = put_region(o, W(0xa5d0), 16);
    o = put_region(o, W(0x11124), 24);
    o = put_region(o, W(0x11124) + 0xb30, 20);
}
static void capture(void)
{
    memset(page, 0, sizeof(page));
    if (!(lv && is_movie_mode() && RECORDING_STATE == 0)) { page[0][0] = 0xe1; return; }
    int (*music_mode)(int) = (void *)0xfe27493d;
    int (*stream_start)(uint32_t *) = (void *)0xfe274233;
    int (*stream_stop)(void) = (void *)0xfe27412b;
    snap(0);
    if (music_mode(1) || W(0xa5a4 + 0x1c) != 1) { page[0][0] = 0xe3; return; }
    memset(param, 0, sizeof(param));
    param[3] = 48000; param[4] = 16; param[5] = 1;
    param[6] = (uint32_t)rec_cb; param[7] = (uint32_t)stop_cb;
    stream_start(param);
    msleep(1200);
    snap(1);
    stream_stop();
    for (int i = 0; i < 100 && !stop_seen; i++) msleep(10);
    msleep(300);
    snap(2);
    page[0][0] = 2; page[0][1] = ncb; page[0][2] = nbytes;
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row && !done) { capture(); done = 1; }
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
