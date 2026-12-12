/* 5D4.133 audfix: in a boot where the music ADC stream already ran once (second start gives no callbacks),
 * test whether restoring the words a first stream leaves changed brings callbacks back. RAM only, no card
 * writes; a restart reverts everything. audsnap diff (fresh boot vs after stop): mode word A5A8 0x11 -> 0xD,
 * rec object [A594] +0C 2 -> 1, +18 8 -> 1.
 * Cycle 0: plain start/stop (control, expect 0 callbacks).
 * Cycle 1: before music mode, A5A8 = 0x11 only.
 * Cycle 2: A5A8 = 0x11 and rec object +0C = 2, +18 = 8.
 * Row c: {callbacks, bytes, stop seen}; row 3+c: {A5A8 before, recobj+0C before, recobj+18 before}. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x46000000
#define ROWS 8
#define W(a) (*(volatile uint32_t *)(uintptr_t)(a))
static uint32_t page[ROWS][3];
static unsigned int next_row;
static int done;
static volatile uint32_t ncb, nbytes, stop_seen;
static uint32_t param[9];
static void rec_cb(uint32_t r0, uint32_t obj) { ncb++; uint32_t s = W(obj + 0xd8); if (s < 0x100000) nbytes += s; }
static void stop_cb(uint32_t r0, uint32_t r1) { stop_seen++; }
static void capture(void)
{
    memset(page, 0, sizeof(page));
    if (!(lv && is_movie_mode() && RECORDING_STATE == 0)) { page[7][0] = 0xe1; return; }
    uint32_t rec = W(0xa588 + 0xc);
    if (rec < 0x1000 || rec >= 0x40000000 || (rec & 3)) { page[7][0] = 0xe2; return; }
    int (*music_mode)(int) = (void *)0xfe27493d;
    int (*stream_start)(uint32_t *) = (void *)0xfe274233;
    int (*stream_stop)(void) = (void *)0xfe27412b;
    for (int c = 0; c < 3; c++)
    {
        if (c >= 1) W(0xa5a8) = 0x11;
        if (c >= 2) { W(rec + 0xc) = 2; W(rec + 0x18) = 8; }
        page[3 + c][0] = W(0xa5a8); page[3 + c][1] = W(rec + 0xc); page[3 + c][2] = W(rec + 0x18);
        ncb = nbytes = stop_seen = 0;
        if (music_mode(1) || W(0xa5a4 + 0x1c) != 1) { page[c][0] = 0xee; break; }
        memset(param, 0, sizeof(param));
        param[3] = 48000; param[4] = 16; param[5] = 1;
        param[6] = (uint32_t)rec_cb; param[7] = (uint32_t)stop_cb;
        stream_start(param);
        msleep(1200);
        stream_stop();
        for (int i = 0; i < 100 && !stop_seen; i++) msleep(10);
        msleep(300);
        page[c][0] = ncb; page[c][1] = nbytes; page[c][2] = stop_seen;
    }
    page[7][0] = 2;
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row && !done) { capture(); done = 1; }
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
