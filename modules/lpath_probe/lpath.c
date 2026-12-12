/* lpath L0b: Marker = PSAVE value bits (low 22) of every
 * 0x41..0x46 group at blob+0x35CC+52k flipped in bit 0. FE5A2686 rewrites the
 * selected group's full words before sending (S), so the sensor gets Canon's
 * own values; a group back to the original value proves Canon used the copy.
 * Original L0 header follows.
 * lpath (L0): RAM only, no value changes.
 * 1080p25 movie LV, not recording. Point Canon's CMOS image blob pointer
 * [0x12F38+0x2C] (0x12F64) and frame table pointer [0xED24+0x3C] at
 * byte-identical ML copies, restart LV (PauseLiveView/ResumeLiveView =
 * PROP_LV_ACTION 1/0), measure, restore both pointers (only if still ours),
 * restart LV again, measure. No TG/timer A writes. Watchdog: if no LV frames
 * after the first restart, restore and restart at once. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
extern int video_mode_fps, video_mode_resolution, video_mode_crop;
extern void PauseLiveView(void);
extern int ResumeLiveView(void);

#define CMOSPTR (*(volatile uint32_t *)0x12F64)
#define TBLPTR  (*(volatile uint32_t *)(0xED24 + 0x3C))
#define VSIZE   (*(volatile uint32_t *)0x47BF0)
#define PSEND   (*(volatile uint32_t *)0x47BFC)
#define CURV    (*(volatile uint32_t *)(0x12F38 + 0x3C))
#define LIPREM  (*(volatile uint32_t *)0x13784)
#define PAIR    ((volatile uint32_t *)0x47704)
#define CMOSLEN 0x37DC

static uint8_t ccopy[CMOSLEN] __attribute__((aligned(32)));
static uint16_t tcopy[0x800] __attribute__((aligned(32)));
static uint32_t rows[12][4];
static unsigned nrow, cur; static int done;
static uint32_t c0, t0p;

static void measure(uint32_t ms, uint32_t tag)
{
    uint32_t a = PAIR[0], lr = LIPREM, t0 = get_ms_clock(), n = 0, l = 0, vmin = 0xFFFF, vmax = 0;
    while ((uint32_t)get_ms_clock() - t0 < ms)
    {
        msleep(5);
        if (PAIR[0] != a) { a = PAIR[0]; n++; }
        if (LIPREM != lr) { lr = LIPREM; l++; }
        uint32_t v = CURV; if (v < vmin) vmin = v; if (v > vmax) vmax = v;
    }
    rows[nrow][0] = tag; rows[nrow][1] = n | (l << 16); rows[nrow][2] = vmin | (vmax << 16);
    rows[nrow][3] = (lv & 1) | ((CMOSPTR == (uint32_t)ccopy) << 1) | ((TBLPTR == (uint32_t)tcopy) << 2) | (PSEND << 16);
    nrow++;
}

static void restore(void)
{
    if (CMOSPTR == (uint32_t)ccopy) CMOSPTR = c0;
    if (TBLPTR == (uint32_t)tcopy) TBLPTR = t0p;
}

static void run(void)
{
    c0 = CMOSPTR; t0p = TBLPTR;
    rows[0][0] = 0x4C504830; rows[0][1] = c0; rows[0][2] = t0p;
    rows[0][3] = (!!lv) | (!!is_movie_mode() << 1) | (!!RECORDING << 2) | (video_mode_fps << 8) | (video_mode_resolution << 16) | (video_mode_crop << 24);
    nrow = 1;
    if (!lv || !is_movie_mode() || RECORDING || video_mode_fps != 25 || video_mode_resolution != 0 || video_mode_crop ||
        c0 != 0x7E12307C || t0p != 0x7E21414C || VSIZE < 1641 || VSIZE > 1665)
    { rows[0][0] = 0x4C504821; return; }                     /* 'LPH!' refused */
    memcpy(ccopy, (const void *)c0, CMOSLEN);
    memcpy(tcopy, (const void *)t0p, sizeof(tcopy));
    uint32_t *w = (uint32_t *)(ccopy + 0x35CC), *o = (uint32_t *)(c0 + 0x35CC), mask = 0;
    for (int k = 0; k < 8 && 0x35CC + 52 * k + 24 <= CMOSLEN; k++)
    {
        uint32_t *g = w + 13 * k; int ok = 1;
        for (int j = 0; j < 6; j++) if ((g[j] >> 22) != 0x41u + j) ok = 0;
        if (ok) { for (int j = 0; j < 6; j++) g[j] ^= 1; mask |= 1 << k; }
    }
    if (!mask) { rows[0][0] = 0x4C50484D; return; }          /* 'LPHM' no group */
    measure(1000, 0x4C503142);                                /* 'LP1B' baseline */
    CMOSPTR = (uint32_t)ccopy; TBLPTR = (uint32_t)tcopy;
    PauseLiveView(); msleep(500);
    ResumeLiveView(); msleep(1500);
    measure(2000, 0x4C503252);                                /* 'LP2R' redirected after restart */
    int bad = (rows[nrow-1][1] & 0xFFFF) < 40;
    uint32_t back = 0, still = 0;
    for (int k = 0; k < 8; k++) if (mask & (1 << k))
    {
        int b = 1, m = 1;
        for (int j = 0; j < 6; j++) { if (w[13*k+j] != o[13*k+j]) b = 0; if (w[13*k+j] != (o[13*k+j] ^ 1)) m = 0; }
        back |= b << k; still |= m << k;
    }
    rows[nrow][0] = 0x4C50324D; rows[nrow][1] = mask; rows[nrow][2] = back; rows[nrow][3] = still; nrow++;
    restore();
    PauseLiveView(); msleep(500);
    ResumeLiveView(); msleep(1500);
    measure(2000, 0x4C503353);                                /* 'LP3S' stock after restart */
    rows[nrow][0] = 0x4C503445; rows[nrow][1] = CMOSPTR; rows[nrow][2] = TBLPTR; rows[nrow][3] = bad; nrow++;
}

void rawprobe_run(uint32_t result[4])
{
    if (!done) { done = 1; run(); restore(); }
    for (int i = 0; i < 4; i++) result[i] = cur < nrow ? rows[cur][i] : 0;
    cur++;
}
