/* vsize v5: 1080p25 movie LV only, not recording.
 * Point Canon's per-frame table pointer [0xED24+0x3C] at an ML copy (4 KiB)
 * in which the 25p column has VSize 1378 (+0x000) and PSAVE end 1337
 * (+0x558, = VSize-41; Canon's 25p value 1611 = 1652-41). Readout end
 * (+0x390) unchanged. 2 s, then restore. Property memory is never written.
 * Watchdog: if the LV buffer pair 0x47704 or the per-frame lip-sync
 * remainder 0x13784 stops changing for 200 ms, restore at once.
 * Background: v4 changed only VSize and froze LV (report section 11). */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
extern int video_mode_fps, video_mode_resolution, video_mode_crop;

#define VSIZE   (*(volatile uint32_t *)0x47BF0)
#define TIMERA  (*(volatile uint32_t *)0x47BF4)
#define RDEND   (*(volatile uint32_t *)0x47BF8)
#define PSEND   (*(volatile uint32_t *)0x47BFC)
#define CURV    (*(volatile uint32_t *)(0x12F38 + 0x3C))
#define TBFLAG  (*(volatile uint32_t *)(0x12F88 + 0x3C))
#define TBLPTR  (*(volatile uint32_t *)(0xED24 + 0x3C))
#define LIPREM  (*(volatile uint32_t *)0x13784)
#define PAIR    ((volatile uint32_t *)0x47704)
#define V1      1378
#define PSOFF   (0x558 / 2)

static uint16_t copy[0x800];
static uint32_t rows[10][4];
static unsigned int nrow, cur;
static int done;
static uint32_t p0, redirected, wd_fired, wd_at;

static void restore(void)
{
    if (redirected && TBLPTR == (uint32_t)copy) TBLPTR = p0;
    redirected = 0;
}

/* Count frames for ms; watchdog: pair and lip-sync remainder must each change
 * within 200 ms. Returns 0 if the watchdog fired. */
static int measure(uint32_t ms, uint32_t *out)
{
    uint32_t a = PAIR[0], b = PAIR[1], lr = LIPREM, t0 = get_ms_clock();
    uint32_t tp = t0, tl = t0, first = 0, last = 0, n = 0, lch = 0, vmin = 0xFFFF, vmax = 0;
    int ok = 1;
    while ((uint32_t)get_ms_clock() - t0 < ms)
    {
        msleep(5);
        uint32_t t = get_ms_clock(), x = PAIR[0], y = PAIR[1], l = LIPREM, v = CURV;
        if (v < vmin) vmin = v;
        if (v > vmax) vmax = v;
        if (x != a || y != b) { if (!n) first = t; last = t; n++; a = x; b = y; tp = t; }
        if (l != lr) { lr = l; lch++; tl = t; }
        if (t - tp > 200 || t - tl > 200)
        {
            restore();
            wd_fired = 1; wd_at = t - t0; ok = 0;
            break;
        }
    }
    out[0] = n | (lch << 16); out[1] = last - first; out[2] = vmin | (vmax << 16);
    out[3] = (lv | (RECORDING << 1)) | (PSEND << 16);
    return ok;
}

static void run_test(void)
{
    uint32_t v0 = VSIZE;
    rows[0][0] = 0x56535A38;                  /* 'VSZ8' (v5) */
    rows[0][1] = v0 | (TIMERA << 16); rows[0][2] = RDEND | (PSEND << 16);
    rows[0][3] = (!!lv) | (!!is_movie_mode() << 1) | (!!RECORDING << 2) |
                 (video_mode_fps << 8) | (video_mode_resolution << 16) | (video_mode_crop << 24);
    nrow = 1;
    if (!lv || !is_movie_mode() || RECORDING || video_mode_fps != 25 ||
        video_mode_resolution != 0 || video_mode_crop || TBFLAG != 1 ||
        v0 < 1641 || v0 > 1665 || TIMERA != 1210 || PSEND != v0 - 41 || RDEND >= V1 - 100)
    {
        rows[0][0] = 0x56535A21;              /* 'VSZ!' refused: wrong state */
        return;
    }
    p0 = TBLPTR;
    uint32_t phys = p0 & 0x3FFFFFFF;
    if ((p0 & 1) || p0 >= 0x80000000 || phys < 0x100000 || phys + sizeof(copy) > 0x40000000)
    {
        rows[0][0] = 0x56535A50; rows[0][2] = p0; return;   /* 'VSZP' */
    }
    memcpy(copy, (const void *)p0, sizeof(copy));
    uint32_t n = 0, bad = 0;
    for (unsigned int i = 0; i + PSOFF < COUNT(copy) && i < 0x390 / 2; i++)
        if (copy[i] == v0 || copy[i] == v0 + 1)
        {
            if (copy[i + PSOFF] != copy[i] - 41) { bad++; continue; }
            copy[i] = V1; copy[i + PSOFF] = V1 - 41; n++;
        }
    rows[nrow][0] = 0x56535A35; rows[nrow][1] = n; rows[nrow][2] = bad; rows[nrow][3] = (uint32_t)copy;
    nrow++;
    if (n == 0 || n > 8 || bad) { rows[0][0] = 0x56535A4E; return; }   /* 'VSZN' */

    /* baseline also proves the watchdog signals are alive */
    if (!measure(2000, rows[nrow++])) { rows[0][0] = 0x56535A57; return; }   /* 'VSZW' no baseline signal */
    redirected = 1;
    TBLPTR = (uint32_t)copy;
    measure(2300, rows[nrow++]);              /* redirected (incl. settle) */
    uint32_t seen = TBLPTR;
    restore();
    msleep(300);
    measure(2000, rows[nrow++]);              /* restored */
    rows[nrow][0] = 0x56535A34; rows[nrow][1] = p0; rows[nrow][2] = seen; rows[nrow][3] = TBLPTR;
    nrow++;
    rows[nrow][0] = 0x56535A57; rows[nrow][1] = wd_fired; rows[nrow][2] = wd_at; rows[nrow][3] = VSIZE | (PSEND << 16);
    nrow++;
}

void rawprobe_run(uint32_t result[4])
{
    if (!done) { done = 1; run_test(); restore(); }
    for (int i = 0; i < 4; i++) result[i] = cur < nrow ? rows[cur][i] : 0;
    cur++;
}
