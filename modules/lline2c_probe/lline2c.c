/* lline (L1): Experimental. The hardware run failed with Err 70. Writes RAM and TG registers.
 * 1080p25 movie LV, not recording. Shorten the sensor line from 1210 to 900
 * TG clocks (HFR line) at the same 25 fps.
 * In : ML copies of the CMOS blob ([0x12F64]) with the sm1->HFR line registers
 *      and of the 30039 table ([0xED24+0x3C]) with the 25p cell set to
 *      VSize 2222, timer A+1 900, PSAVE end 2181; LV pause/resume (Canon sends
 *      the image + PSAVE); as soon as LV frames run, TG timer A D0006008/0C/10
 *      = 0x383 (899).
 * Out: TG timer A back to 0x4B9, restore both pointers, LV pause/resume,
 *      verify stock 25 fps.
 * Abort: no frames 3 s after resume (before TG write) -> restore + restart;
 *      after TG write, buffer pair or lip-sync stalls 200 ms -> TG back at once,
 *      restore + restart. */
#define CONFIG_5D4
#include "dryos.h"
#include "fio-ml.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
extern int video_mode_fps, video_mode_resolution, video_mode_crop;
extern void PauseLiveView(void);
extern int ResumeLiveView(void);
extern void engio_write(uint32_t *list);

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
    {0x051,0x00225C,0x0021C1},{0x053,0x01025C,0x0101C1},{0x05B,0x0A40AE,0x3FFFFF},
    {0x05C,0x1220CA,0x0D48C1},{0x05D,0x0560C8,0x3FF8BF},{0x060,0x01021E,0x000FFF},
    {0x06C,0x02331D,0x09331D},{0x06E,0x000124,0x000100},{0x06F,0x002311,0x002335},
    {0x070,0x000124,0x000100},{0x071,0x002311,0x002335},{0x072,0x000124,0x000100},
    {0x073,0x002311,0x002335},{0x0A9,0x0B9972,0x0508A0},{0x0D3,0x000009,0x00000D},
    {0x0D4,0x00500A,0x00700E},{0x0DA,0x0DD9E2,0x3FFFFF},{0x0DC,0x3FFFFF,0x07991A},
    {0x0DE,0x0DD9E2,0x3FFFFF},{0x0E0,0x07991A,0x07982C},{0x119,0x1029B6,0x3FFFFF},
    {0x125,0x09F9A9,0x09F826},{0x127,0x103826,0x3FFFFF},
};
#define NREC (sizeof(recipe) / sizeof(recipe[0]))
#define NRANGE 1
static const uint32_t ranges[NRANGE][2] = { {0xD04, 0xD04 + 113 * 4} };

static uint32_t tg_old[] = { 0xD0006804, 0x02860472, 0xD0006008, 0x04B904B9, 0xD000600C, 0x04B904B9, 0xD0006010, 0x000004B9, 0xFFFFFFFF, 0xFFFFFFFF };

#define TGP10 (*(volatile uint32_t *)0x12F98)
#define TGP14 (*(volatile uint32_t *)0x12F9C)
#define TGBR  (*(volatile uint32_t *)0x12FC4)
static uint32_t tglist[] __attribute__((aligned(32))) = {
    0xD0007004, 0x00000001, 0xD00072B4, 0xFFFFFFFF, 0xD0007014, 0x00000003, 0xD0007018, 0x0000007C,
    0xD000707C, 0x00000000, 0xD000700C, 0x00000001,
    0xD0006804, 0x02860242, 0xD0006008, 0x03830383, 0xD000600C, 0x03830383, 0xD0006010, 0x00000383,
    0xFFFFFFFF, 0xFFFFFFFF };
static int tgp_set;
static void tgp_back(void) { if (tgp_set) { TGP10 = 0xFEE2E778; TGP14 = 0xFEE2E778; tgp_set = 0; } }
static uint8_t ccopy[CMOSLEN] __attribute__((aligned(32)));
static uint16_t tcopy[0x800] __attribute__((aligned(32)));
static uint32_t rows[16][4];
static unsigned nrow, cur; static int done, tg_written;
static uint32_t c0, t0p, prof[3][32];

static void steplog(const char *msg)
{
    FILE *f = FIO_CreateFileOrAppend("B:/LLINE2C.LOG");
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
static void tg_back(void) { if (tg_written) { engio_write(tg_old); tg_written = 0; } }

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
        if (tg_written && (t - tp > 200 || t - tl > 200)) { tg_back(); ok = 0; break; }
    }
    rows[nrow][0] = tag; rows[nrow][1] = n | (l << 16); rows[nrow][2] = vmin | (vmax << 16);
    rows[nrow][3] = (lv & 1) | ((CMOSPTR == (uint32_t)ccopy) << 1) | ((TBLPTR == (uint32_t)tcopy) << 2) |
                    (tg_written << 3) | (!ok << 4) | (TMRA1 << 16);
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
        c0 != 0x7E12307C || TGP10 != 0xFEE2E778 || TGP14 != 0xFEE2E778 || TGBR != 1 || t0p != 0x7E21414C || TBLALT != 0 || VSIZE < 1641 || VSIZE > 1665 || TMRA1 != 1210 || PSEND != VSIZE - 41)
    { rows[0][0] = 0x4C4C4E21; return; }                                  /* 'LLN!' refused */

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
    /* table copy: 25p cell(s) */
    uint32_t v0 = VSIZE, n = 0, bad = 0;
    for (unsigned i = 0; i < 0x390 / 2; i++)
        if (tcopy[i] == v0 || tcopy[i] == v0 + 1)
        {
            if (tcopy[i + 0x558/2] != tcopy[i] - 41 || tcopy[i + 0x720/2] != 1210) { bad++; continue; }
            tcopy[i] = NEWV; tcopy[i + 0x558/2] = NEWV - 41; tcopy[i + 0x720/2] = NEWA1; n++;
        }
    rows[nrow][0] = 0x4C4C4E50; rows[nrow][1] = hits | (miss << 16); rows[nrow][2] = n | (bad << 16); rows[nrow][3] = 0; nrow++;
    if (miss || hits != NRANGE * NREC || n == 0 || n > 8 || bad) { rows[0][0] = 0x4C4C4E3F; return; }   /* 'LLN?' patch check failed */

    profile(prof[0]);
    measure(1000, 0x4C313142);                                           /* 'L11B' baseline */

    steplog("1 pointers set, LV pause");
    CMOSPTR = (uint32_t)ccopy; TBLPTR = (uint32_t)tcopy;
    TGP10 = (uint32_t)tglist; TGP14 = (uint32_t)tglist; tgp_set = 1;
    PauseLiveView(); msleep(500);
    steplog("2 resume (Canon sends patched image)");
    ResumeLiveView();
    if (!wait_frames(3000)) { steplog("3 NO FRAMES, aborting"); rows[nrow][0] = 0x4C314E46; nrow++; goto out; }
    steplog("3 first frame (Canon applied TG list), settle");
    msleep(1000);
    steplog("5 hold 10 s");
    int ok = measure(10000, 0x4C313252);
    steplog(ok ? "6 hold done" : "6 WATCHDOG fired");                                  /* 'L12R' short line */
    if (ok) profile(prof[1]);
out:
    tgp_back();
    steplog("7 TG list pointers restored");
    restore_ptrs();
    steplog("8 pointers restored, LV pause");
    PauseLiveView(); msleep(500);
    ResumeLiveView(); msleep(1500);
    steplog("9 resumed stock");
    measure(2000, 0x4C313353);                                           /* 'L13S' stock */
    profile(prof[2]);
    rows[nrow][0] = 0x4C313445; rows[nrow][1] = CMOSPTR; rows[nrow][2] = TBLPTR; rows[nrow][3] = TMRA1; nrow++;
    steplog("10 done");
}

void rawprobe_run(uint32_t result[4])
{
    if (!done) { done = 1; run(); tgp_back(); restore_ptrs(); }
    /* rows, then 3 x 32 profile words (8 rows of 4 per profile... 24 rows) */
    if (cur < nrow) for (int i = 0; i < 4; i++) result[i] = rows[cur][i];
    else
    {
        unsigned k = cur - nrow;
        for (int i = 0; i < 4; i++) result[i] = k < 24 ? prof[k / 8][(k % 8) * 4 + i] : 0;
    }
    cur++;
}
