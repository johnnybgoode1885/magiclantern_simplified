/* llinea v4 (L0 10 s control): identity copy (51 written
 * with its own value), same pause/resume + 10 s hold. Four grids: baseline,
 * baseline+200 ms, held, held+200 ms (fresh vs stale check).
 * llinea v3 (L1a-line): only CMOS 0x51/0x53 (line
 * length) changed in image 3; everything else as v2 (10 s hold, grids, step log).
 * llinea v2: same as v1, patched state held 10 s, plus a
 * read-only 96x96 sample grid (every 8th row of pitch 3192, 2 bytes every 32)
 * of the LV buffer at baseline and in the patched state.
 * llinea (L1a): NOT YET APPROVED - build only. RAM only + one ML log file on the card.
 * 1080p25 movie LV, not recording. Sensor line registers only: the sm1->HFR
 * line recipe written into CMOS image type 3 (the "1080" image; readout type 5
 * selects it, FE5A2F68 S + L0b group 5 HW) of an ML blob copy. Frame table,
 * TG timer A and everything else stay Canon's (sensor line 900 clocks inside
 * a 1210-clock TG line, 25 fps). Step markers are appended to B:/LLINEA4.LOG
 * before each step so a crash still shows the last step reached.
 * In : copy -> pointer -> LV pause/resume. Out: pointer back -> LV pause/resume.
 * Abort: no frames 3 s after resume -> restore + restart. */
#define CONFIG_5D4
#include "dryos.h"
#include "fio-ml.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
extern int video_mode_fps, video_mode_resolution, video_mode_crop;
extern void PauseLiveView(void);
extern int ResumeLiveView(void);

#define CMOSPTR (*(volatile uint32_t *)0x12F64)
#define TBLPTR  (*(volatile uint32_t *)(0xED24 + 0x3C))
#define TBLALT  (*(volatile uint32_t *)(0xED24 + 0x30))
#define VSIZE   (*(volatile uint32_t *)0x47BF0)
#define TMRA1   (*(volatile uint32_t *)0x47BF4)
#define PSEND   (*(volatile uint32_t *)0x47BFC)
#define CURV    (*(volatile uint32_t *)(0x12F38 + 0x3C))
#define LIPREM  (*(volatile uint32_t *)0x13784)
#define PAIR    ((volatile uint32_t *)0x47704)
#define CMOSLEN 0x37DC
#define NEWV    2222
#define NEWA1   900

/* sm1 (1080p25 active, HW blobdump) -> HFR line recipe. 2C/97 (rows), 41-46
 * (PSAVE, from table), 50/7F/80 (per frame), 68/69 (open) stay. 53 keeps bit 16. */
static const uint32_t recipe[][3] = {
    {0x051,0x00225C,0x00225C},
};
#define NREC (sizeof(recipe) / sizeof(recipe[0]))
#define NRANGE 1
static const uint32_t ranges[NRANGE][2] = { {0xD04, 0xD04 + 113 * 4} };


static uint8_t ccopy[CMOSLEN] __attribute__((aligned(32)));
static uint16_t tcopy[0x800] __attribute__((aligned(32)));
static uint32_t rows[16][4];
static unsigned nrow, cur; static int done;
static uint32_t c0, t0p, prof[3][32];
static uint16_t grid[4][96][96];
static void sample(int k)
{
    const uint8_t *buf = (const uint8_t *)(PAIR[0] | 0x40000000);
    for (int r = 0; r < 96; r++) for (int c = 0; c < 96; c++)
        grid[k][r][c] = *(const uint16_t *)(buf + r * 8 * 3192 + c * 32);
}

static void steplog(const char *msg)
{
    FILE *f = FIO_CreateFileOrAppend("B:/LLINEA4.LOG");
    if (!f) return;
    char line[96];
    int n = snprintf(line, sizeof(line), "%d %s ptr=%x lv=%d\n", (int)get_ms_clock(), msg, (int)CMOSPTR, (int)lv);
    FIO_WriteFile(f, line, n);
    FIO_CloseFile(f);
}
static void restore_ptrs(void)
{
    if (CMOSPTR == (uint32_t)ccopy) CMOSPTR = c0;
    if (TBLPTR == (uint32_t)tcopy) TBLPTR = t0p;
}

/* row profile of the current LV buffer: 32 rows, byte sum of 512 bytes each */
static void profile(uint32_t *p)
{
    const uint8_t *buf = (const uint8_t *)(PAIR[0] | 0x40000000);
    for (int r = 0; r < 32; r++)
    {
        uint32_t s = 0; const uint8_t *q = buf + (r * 40) * 4032;
        for (int i = 0; i < 512; i++) s += q[i];
        p[r] = s;
    }
}

/* returns 0 on stall (watchdog), after undoing the TG write */
static int measure(uint32_t ms, uint32_t tag)
{
    uint32_t a = PAIR[0], lr = LIPREM, t0 = get_ms_clock(), tp = t0, tl = t0, n = 0, l = 0, vmin = 0xFFFF, vmax = 0;
    int ok = 1;
    while ((uint32_t)get_ms_clock() - t0 < ms)
    {
        msleep(5);
        uint32_t t = get_ms_clock();
        if (PAIR[0] != a) { a = PAIR[0]; n++; tp = t; }
        if (LIPREM != lr) { lr = LIPREM; l++; tl = t; }
        uint32_t v = CURV; if (v < vmin) vmin = v; if (v > vmax) vmax = v;
        if (t - tp > 200 || t - tl > 200) ok = 0;   /* stall seen (logged; restore follows) */
    }
    rows[nrow][0] = tag; rows[nrow][1] = n | (l << 16); rows[nrow][2] = vmin | (vmax << 16);
    rows[nrow][3] = (lv & 1) | ((CMOSPTR == (uint32_t)ccopy) << 1) | ((TBLPTR == (uint32_t)tcopy) << 2) |
                    (!ok << 4) | (TMRA1 << 16);
    nrow++;
    return ok;
}

static int wait_frames(uint32_t ms)
{
    uint32_t a = PAIR[0], t0 = get_ms_clock();
    while ((uint32_t)get_ms_clock() - t0 < ms) { msleep(1); if (PAIR[0] != a) return 1; }
    return 0;
}

static void run(void)
{
    c0 = CMOSPTR; t0p = TBLPTR;
    rows[0][0] = 0x4C4C4E30; rows[0][1] = c0; rows[0][2] = t0p;
    rows[0][3] = (!!lv) | (!!is_movie_mode() << 1) | (!!RECORDING << 2) | (video_mode_fps << 8) | (video_mode_resolution << 16) | (video_mode_crop << 24);
    nrow = 1;
    if (!lv || !is_movie_mode() || RECORDING || video_mode_fps != 25 || video_mode_resolution != 0 || video_mode_crop ||
        c0 != 0x7E12307C || t0p != 0x7E21414C || TBLALT != 0 || VSIZE < 1641 || VSIZE > 1665 || TMRA1 != 1210 || PSEND != VSIZE - 41)
    { rows[0][0] = 0x4C4C4E21; steplog("refused-state"); return; }                                  /* 'LLN!' refused */

    steplog("0 start");
    memcpy(ccopy, (const void *)c0, CMOSLEN);
    memcpy(tcopy, (const void *)t0p, sizeof(tcopy));
    /* CMOS copy: every recipe register must be found with its sm1 value in both ranges */
    uint32_t *w = (uint32_t *)ccopy, hits = 0, miss = 0;
    for (int g = 0; g < NRANGE; g++)
        for (unsigned k = 0; k < NREC; k++)
        {
            int f = 0;
            for (uint32_t o = ranges[g][0]; o < ranges[g][1]; o += 4)
                if ((w[o/4] >> 22) == recipe[k][0] && (w[o/4] & 0x3FFFFF) == recipe[k][1])
                { w[o/4] = (recipe[k][0] << 22) | recipe[k][2]; f++; }
            if (f == 1) hits++; else miss++;
        }
    rows[nrow][0] = 0x4C4C4E50; rows[nrow][1] = hits | (miss << 16); rows[nrow][2] = 0; rows[nrow][3] = 0; nrow++;
    if (miss || hits != NRANGE * NREC) { rows[0][0] = 0x4C4C4E3F; steplog("refused-patch"); return; }   /* 'LLN?' patch check failed */

    profile(prof[0]); sample(0); msleep(200); sample(1);
    measure(1000, 0x4C313142);                                           /* 'L11B' baseline */

    steplog("1 baseline done, setting pointer");
    CMOSPTR = (uint32_t)ccopy;
    steplog("2 pointer set, LV pause");
    PauseLiveView(); msleep(500);
    steplog("3 LV paused, resume (Canon sends patched image)");
    ResumeLiveView();
    if (!wait_frames(3000)) { steplog("4 NO FRAMES, aborting"); rows[nrow][0] = 0x4C314E46; nrow++; goto out; }
    steplog("4 frames running");
    msleep(1000);
    profile(prof[1]); sample(2); msleep(200); sample(3);
    steplog("4b sampled, holding 10 s");
    measure(10000, 0x4C313252);                            /* 'L12R' sensor line 900, 10 s */
    steplog("5 measured, restoring pointer");
out:
    restore_ptrs();
    steplog("6 pointer restored, LV pause");
    PauseLiveView(); msleep(500);
    steplog("7 LV paused, resume (stock image)");
    ResumeLiveView(); msleep(1500);
    steplog("8 resumed");
    measure(2000, 0x4C313353);                                           /* 'L13S' stock */
    profile(prof[2]);
    rows[nrow][0] = 0x4C313445; rows[nrow][1] = CMOSPTR; rows[nrow][2] = TBLPTR; rows[nrow][3] = TMRA1; nrow++;
    steplog("9 done");
}

void rawprobe_run(uint32_t result[4])
{
    if (!done) { done = 1; run(); restore_ptrs(); }
    /* rows, then 3 x 32 profile words (8 rows of 4 per profile... 24 rows) */
    if (cur < nrow) for (int i = 0; i < 4; i++) result[i] = rows[cur][i];
    else
    {
        unsigned k = cur - nrow;
        if (k < 24) for (int i = 0; i < 4; i++) result[i] = prof[k / 8][(k % 8) * 4 + i];
        else { k -= 24; const uint32_t *g = (const uint32_t *)grid; for (int i = 0; i < 4; i++) result[i] = k * 4 + i < sizeof(grid) / 4 ? g[k * 4 + i] : 0; }
    }
    cur++;
}
