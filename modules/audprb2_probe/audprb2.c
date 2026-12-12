/* 5D4.133 audprb2: repeat Canon's music ADC stream start/stop 5 times in one call, RAM only, no card writes.
 * Recorder v25: first take per boot had audio; following takes started (ret 0, A5A4+1C == 1) but got no
 * record callbacks. Same calls as the recorder: FE27493C(1) music mode, FE274232(param) start (StreamAdr 0),
 * FE27412A stop (= FE2740EC ASIF stop + FE274096 music end). Gaps after stop: 0.3, 1, 3, 5 s.
 * Row 0: {status, cycles done, 0}. Cycle c rows 1+6c..6+6c:
 *  +0 {music ret, start ret, callbacks}  +1 {bytes, stop cb seen, first cb ms after start}
 *  +2 before start {A5A4+1C, A5A4+04, obj=[A5A4+20]}  +3 before start {obj+04, obj+0C, obj+14}
 *  +4 after stop   {A5A4+1C, A5A4+04, obj}            +5 after stop   {obj+04, obj+0C, obj+14} */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x41320000
#define ROWS 32
#define NCYC 5
#define W(a) (*(volatile uint32_t *)(uintptr_t)(a))

static uint32_t page[ROWS][3];
static unsigned int next_row;
static int done;
static volatile uint32_t ncb, nbytes, stop_seen, first_ms;
static uint32_t param[9];

static void rec_cb(uint32_t r0, uint32_t obj)
{
    uint32_t sz1 = W(obj + 0xd8), sz2 = W(obj + 0xe0);
    if (!ncb) first_ms = get_ms_clock();
    ncb++;
    if (sz1 < 0x100000) nbytes += sz1;
    if (sz2 < 0x100000) nbytes += sz2;
}
static void stop_cb(uint32_t r0, uint32_t r1) { stop_seen++; }

static void snap(uint32_t *a, uint32_t *b)
{
    uint32_t obj = W(0xa5a4 + 0x20);
    a[0] = W(0xa5a4 + 0x1c); a[1] = W(0xa5a4 + 0x04); a[2] = obj;
    if (obj >= 0x1000 && obj < 0x40000000 && !(obj & 3)) { b[0] = W(obj + 4); b[1] = W(obj + 0xc); b[2] = W(obj + 0x14); }
}

static void capture(void)
{
    memset(page, 0, sizeof(page));
    if (!(lv && is_movie_mode() && RECORDING_STATE == 0)) { page[0][0] = 0xe1; return; }
    int (*music_mode)(int) = (void *)0xfe27493d;
    int (*stream_start)(uint32_t *) = (void *)0xfe274233;
    int (*stream_stop)(void) = (void *)0xfe27412b;
    static const int gap_ms[NCYC] = {300, 1000, 3000, 5000, 0};
    for (int c = 0; c < NCYC; c++)
    {
        uint32_t (*r)[3] = &page[1 + 6 * c];
        ncb = nbytes = stop_seen = first_ms = 0;
        snap(r[2], r[3]);
        int mr = music_mode(1);
        r[0][0] = mr;
        if (mr || W(0xa5a4 + 0x1c) != 1) { r[0][1] = 0xee; page[0][1] = c + 1; break; }
        memset(param, 0, sizeof(param));
        param[3] = 48000; param[4] = 16; param[5] = 1;
        param[6] = (uint32_t)rec_cb; param[7] = (uint32_t)stop_cb;
        uint32_t t0 = get_ms_clock();
        r[0][1] = stream_start(param);
        while ((uint32_t)get_ms_clock() - t0 < 1200) msleep(10);
        stream_stop();
        uint32_t t1 = get_ms_clock();
        while (!stop_seen && (uint32_t)get_ms_clock() - t1 < 1000) msleep(10);
        msleep(50);
        r[0][2] = ncb; r[1][0] = nbytes; r[1][1] = stop_seen; r[1][2] = ncb ? first_ms - t0 : 0;
        snap(r[4], r[5]);
        page[0][1] = c + 1;
        msleep(gap_ms[c]);
    }
    page[0][0] = 2;
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row && !done) { capture(); done = 1; }
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
