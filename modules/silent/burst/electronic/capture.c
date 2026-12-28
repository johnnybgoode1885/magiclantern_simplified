/* 5D4 1.3.3. Extend the 4K window on both sides and above and below.
 * All sensor list and driver changes are made in RAM. */
enum
{
    WIDE_D = 1296,
    RX = 2304,
    KHZ = 50000
};
#include "raw_checks.h"
extern void raw_lv_request(void);
extern void raw_lv_release(void);
extern void PauseLiveView(void);
extern int ResumeLiveView(void);
extern void dcache_clean(uint32_t, uint32_t, uint32_t, uint32_t); /* write-back only, FE32CD3B */
#define CMOS (*(volatile uint32_t *)0x12f64)
#define STOCK ((const void *)0x7e12307c)
#define AF0 (*(volatile uint32_t *)0x21a98)
#define AF1 (*(volatile uint32_t *)0x21a9c)
#include "raw_redirect.h"
#include "sensor_timing.h"
#include "display_layer.h"
#include "progress.h"
/* When each step began: letter << 24 | ms since the call. The letters are listed at night_step() in
 * night_api.h. */
enum
{
    NSTEPS = 60
};
static uint32_t nstepat[NSTEPS], nstep0;
static unsigned nstepn;
static void nstep(char c)
{
    if (!nstepn)
        nstep0 = us();
    if (nstepn < NSTEPS)
        nstepat[nstepn++] = (uint32_t)c << 24 | ((us() - nstep0) / 1000 & 0xffffff);
}
#define ORIGINAL 0x7e12307cu
enum
{
    WORDS = 0x37dc / 4
};
static uint32_t image[WORDS] __attribute__((aligned(32)));
static uint32_t halves(uint32_t v)
{
    return (v >> 16) | (v << 16);
}
/* Canon's window code: 192-column groups, steps of four. Ends are exclusive here. */
static uint32_t enc(unsigned x, unsigned end)
{
    x -= 4 * end;
    return (x / 192 + 1) << 8 | (x % 192) / 4;
}
static unsigned dec(uint32_t v, unsigned end)
{
    return ((v >> 8 & 0x3f) - 1) * 192 + (v & 255) * 4 + 4 * end;
}
static uint32_t *find(uint32_t *l, unsigned n, unsigned swap, unsigned reg)
{
    uint32_t *hit = 0;
    for (unsigned i = 0; i < n; i++)
        if ((swap ? halves(l[i]) : l[i]) >> 22 == reg)
        {
            if (hit)
                return 0;
            hit = l + i;
        }
    return hit;
}
enum
{
    AF = 1344
};
/* Multiples of 24 also keep Canon at 2213 stored rows (FE20D338 drops one unless the frame is a multiple of
 * 32). */
_Static_assert(WIDE_D % 24 == 0 && WIDE_D <= 1296,
               "width step"); /* without AF columns the row is free up to the sensor's 6720 */
/* make=1: turn one stock list into the wide layout. make=0: check that a list is wide. */
static int layout(uint32_t *l, unsigned n, unsigned swap, unsigned make, unsigned mask)
{
    static const uint8_t pairs[] = {0x70, 0x74, 0x6e, 0x72};
    for (unsigned i = 0; i < (swap ? 2u : 4u); i++)
    {
        unsigned reg = pairs[i], img = reg == 0x74;
        uint32_t *p = find(l, n, swap, reg), *q = find(l, n, swap, reg + 1);
        if (!p || !q)
            return 0;
        unsigned x = dec((swap ? halves(*p) : *p) & 0x3fffff, 0),
                 y = dec((swap ? halves(*q) : *q) & 0x3fffff, 1);
        if (!make)
        {
            if (x != 1320 - WIDE_D || y != 5424 + WIDE_D)
                return 0;
            continue;
        }
        if (img ? (x != 1320 || y != 5424) : (y - x != AF || x % 4 || x > 6720 - AF))
            return 0;
        /* Use the image window for AF coordinates even with separate AF readout disabled. */
        x = 1320 - WIDE_D;
        y = 5424 + WIDE_D;
        uint32_t v = reg << 22 | enc(x, 0), w = (reg + 1) << 22 | enc(y, 1);
        *p = swap ? halves(v) : v;
        *q = swap ? halves(w) : w;
    }
    if (!swap)
    {
        /* The line period is encoded in pairs of clocks, minus one. */
        uint32_t *s = find(l, n, 0, 0x51);
        if (!s || (*s & 0x3fffff) != 0x2000u + (make ? 1444 : LCLK) / 2 - 1)
            return 0;
        if (make)
            *s += (LCLK - 1444) / 2;
    }
    uint32_t *m = find(l, n, swap, 0x76);
    if (!m)
        return 0;
    uint32_t v = swap ? halves(*m) : *m;
    if ((v & 0x3fffff) != (make ? 0xffu : mask))
        return 0;
    if (make)
    {
        v = (v & ~0x3fffffu) | mask;
        *m = swap ? halves(v) : v;
    }
    return 1;
}
#include "sensor_af.h"
/* Extend the window in row pairs. Only the main list sets the frame length. */
static int tall(uint32_t *l, unsigned n, unsigned swap, unsigned make)
{
    static const struct
    {
        uint8_t reg, full;
        int32_t d;
        uint32_t stock;
    } r[] = {
        {0x68, 0, -(RX / 4), 0x26e},
        {0x69, 0, RX / 4, 0x6aa},
        {0x97, 1, RX / 2, 0x453},
        /* Canon updates the active ISO bank each frame. Adjust the main list for the longer readout. */
        {0x2c, 1, RX / 2, 0x456},
        {0x42, 1, RX / 2, 0x461},
        {0x44, 1, RX / 2, 0x461},
        {0x46, 1, RX / 2, 0x461},
        {0x7f, 1, (0x10000 + LVS - 4) - 0x10480, 0x10480},
        {0x80, 1, (0x10000 + LVS - 4) - 0x10480, 0x10480},
        {0x50, 1, (LVS - 1) - 0x482, 0x482},
    };
    for (unsigned i = 0; i < sizeof(r) / sizeof(*r); i++)
    {
        if (swap && r[i].full)
            continue;
        uint32_t *p = find(l, n, swap, r[i].reg);
        if (!p)
            return 0;
        uint32_t v = swap ? halves(*p) : *p, want = make ? r[i].stock : (uint32_t)(r[i].stock + r[i].d);
        if ((v & 0x3fffff) != want)
            return 0;
        if (make)
        {
            v += r[i].d;
            *p = swap ? halves(v) : v;
        }
    }
    return 1;
}
static int all_lists(unsigned make)
{
    for (int k = -1; k < 9; k++)
    {
        uint32_t *l = image + (k < 0 ? 0xb24 : 0x1e8c + 196 * k) / 4;
        if (!layout(l, k < 0 ? 113 : 49, k >= 0, make, WIDE_D ? 0 : 0xff) ||
            !afoff(l, k < 0 ? 113 : 49, k >= 0, make) || !tall(l, k < 0 ? 113 : 49, k >= 0, make))
            return 0;
    }
    return 1;
}
static int prepare(void)
{
    memcpy(image, STOCK, sizeof(image));
    if (!all_lists(1))
        return 0;
    /* Canon sends the per-frame bank by DMA. */
    dcache_clean((uint32_t)(uintptr_t)image, sizeof(image), 0, 0);
    return 1;
}
/* Canon copies AF0/AF1 into the active bank of whichever image is selected, every frame. */
static unsigned af[2], rewrites;
static int af_stock(void)
{
    unsigned a = AF0, b = AF1;
    return b - a == AF && !(a % 4) && a <= 6720 - AF;
}
#define AFX0 (1320u - WIDE_D)
#define AFX1 (5424u + WIDE_D)
static int af_trimmed(void)
{
    return AF0 == AFX0 && AF1 == AFX1;
}
static int af_hold(void)
{
    if (af_trimmed())
        return 1;
    if (!af_stock())
        return 0;
    af[0] = AF0;
    af[1] = AF1;
    AF0 = AFX0;
    AF1 = AFX1;
    rewrites++;
    return 1;
}
static void af_release(void)
{
    if (af[1] && af_trimmed())
    {
        AF0 = af[0];
        AF1 = af[1];
    }
}
static int stock_movie(void)
{
    return lv && !lv_paused && is_movie_mode() && !RECORDING_STATE && video_mode_fps == 25 &&
           video_mode_resolution == 3 && !video_mode_crop && lv_dispsize == 1 && READ(0x1362c) == 11 &&
           READ(0x9fe8) == SH && READ(0x13658) == 4248 && READ(0x1365c) == 2214 && READ(0x842c) == TABLE;
}
/* A start of Live View has settled: the frame counter ran for half a second without a gap of more than 250 ms
 * (a tall frame lasts 84 ms) and the times of the mode that was asked for are the live ones. Asked every 10
 * ms or so. */
enum
{
    NSTEADY = 500000,
    NGAP = 250000
};
static uint32_t nframe, nframeat, nsteady, nruns;
static int steady(int wide)
{
    uint32_t v = READ(0x47704), now = us();
    if (v != nframe)
    {
        if (!nruns || now - nframeat > NGAP)
            nsteady = now;
        nruns = 1;
        nframe = v;
        nframeat = now;
    }
    else if (now - nframeat > NGAP)
        nruns = 0;
    if (W32(LTIME) != (wide ? LVS : 1385) || W32(LTIME + 4) != (wide ? LCLK : 1444))
        return 0;
    return nruns && now - nsteady >= NSTEADY;
}
static unsigned nstops; /* stops of Live View in this series: 2 when all goes well */

static unsigned cycle(int wide)
{
    nstops++;
    nstep('S');
    PauseLiveView();
    nstep('s');
    cover_wait(500);
    if (!lv_paused)
        return 12;
    row_stock(); /* stock tap and sizes before every start, whenever Canon derives them */
    if (wide ? !af_hold() : (af_release(), 0))
        return 15;
    if (wide)
    {
        CMOS = (uint32_t)(uintptr_t)image;
        long_set();
    }
    else if (lactive || !long_stock())
    {
        long_clear();
        CMOS = ORIGINAL;
        if (!long_stock())
            return 37;
    }
    nstep('R');
    if (!ResumeLiveView())
        return 12;
    nstep('r');
    unsigned quiet = 0, seen = rewrites;
    nframe = READ(0x47704);
    nframeat = us();
    nruns = 0;
    /* Wait for 50 consecutive polls without another change to the AF window. */
    for (unsigned i = 0; i < 150; i++)
    {
        cover_wait(10);
        if (steady(wide) && (!wide || quiet >= 50))
            break;
        if (!wide)
            continue;
        if (!af_hold())
            return 15;
        quiet = seen == rewrites ? quiet + 1 : 0;
        seen = rewrites;
    }
    nstep('w');
    return wide && quiet < 50 ? 15 : 0;
}
/* The second guard and release stay dormant. Removing those checks changes
 * GCC code layout in the capture and restore paths. Only block is allocated. */
static void *block, *block2;
static uint32_t grant, grant2, pinned;
enum
{
    GUARD = 0x541fea44,
    SPAN = WALLOC
};
static int guards(void)
{
    for (unsigned i = 1; i <= 16; i++)
        if (W32(grant - 4 * i) != GUARD || W32(grant + ((SPAN + 3) & ~3u) + 4 * i) != GUARD)
            return 0;
    if (grant2)
        for (unsigned i = 1; i <= 16; i++)
            if (W32(grant2 - 4 * i) != GUARD || W32(grant2 + ((SPAN + 3) & ~3u) + 4 * i) != GUARD)
                return 0;
    return 1;
}
/* Same memory bank as Canon's fixed buffer (0x4.., 0x5..), so the suppressed requests stay suppressed. */
static int reserve(void)
{
    void *skip[12];
    unsigned n = 0;
    while (n < 12 && (!block))
    {
        /* Keep the allocation site ID used by ML memory diagnostics. */
#line 233 "burst/electronic/batch.c"
        void *p = fio_malloc(SPAN + 4096);
        if (!p)
            break;
        uint32_t a = (uint32_t)(uintptr_t)p;
        if (!block && a >= 0x40010000 && a + SPAN + 4096 <= 0x5ff00000)
            block = p;
        else
            skip[n++] = p;
    }
    while (n)
        fio_free(skip[--n]);
    if (!block)
        return 0;
    grant = ((uint32_t)(uintptr_t)block + 127) & ~63u;
    for (unsigned i = 1; i <= 16; i++)
        W32(grant - 4 * i) = W32(grant + ((SPAN + 3) & ~3u) + 4 * i) = GUARD;
    return guards();
}
/* Canon's display path must be producing frames before any further pause (Err 70). */
static unsigned alive_min = 15; /* of 25 a second; 6 of the 11.9 a second of the whole sensor */
static int alive(void)
{
    unsigned last = READ(0x47704), n = 0;
    if (!lv || lv_paused)
        return 0;
    for (unsigned i = 0; i < 100; i++)
    {
        cover_wait(10);
        unsigned v = READ(0x47704);
        n += v != last;
        last = v;
        if (n >= alive_min)
            break; /* the question is answered */
    }
    nstep('v');
    report[1][2] = report[1][2] << 8 | n;
    return n >= alive_min;
}
static void layout_is(uint32_t to, unsigned w)
{
    dest = to & 0x3fffffff;
    width = w;
    pitch = w * 14 / 8;
    rows = w == WLONG ? TROWS_ : w != 4248 ? WROWS : 2213;
    tap = w != 4248 ? 16 : 8;
    lineclk = w == WLONG ? LCLK * 50000u / KHZ : 1444;
} /* line time in 20 ns */
static unsigned capture(void)
{
    uint32_t (*r)[3] = report + 3 + phase * STRIDE;
    if (!ready(tap) || route() != tap)
        return 1;
    if (wrow == WLONG && phase == 3)
        trace();
    for (unsigned i = 0; i < N; i++)
    {
        unsigned error = sample(i, tap);
        for (unsigned j = 0; j < i && !error; j++)
            if (r[6 + i * STEP][1] == r[6 + j * STEP][1])
                error = 14;
        if (error)
            return error;
        r[0][1]++;
    }
    return ready(tap) && route() == tap ? 0 : 5;
}
static uint32_t seen_rows[2][3][12];
static unsigned settled(void)
{
    for (unsigned i = 0; i < 60; i++)
    {
        if (ready(tap) && route() == tap)
            return 1;
        cover_wait(10);
    }
    return 0;
}
#include "mlv_buffers.h"
/* Keep the stock-layout check separate from full-frame capture. GCC specializes this call for sensor=1. */
static unsigned wide(int sensor)
{
    unsigned before = winstalls;
    wwiden = 1;
    if (!wide_evf_set())
        return 32;
    wrow = WSTOCK;
    /* Install timing hooks before restarting Live View. */
    if (!long_evf_set())
        return wide_evf_clear() ? 34 : (pinned = 1, 33);
    if (sensor)
    {
        wrow = WLONG;
        alive_min = 6;
    }
    unsigned error = cycle(sensor);
    /* No frames: put Canon's pointers back and stop. A further pause here caused Err 70. */
    if (sensor && !error && !alive())
    {
        long_clear();
        CMOS = ORIGINAL;
        pinned = 1;
        return 35;
    }
    if (!wide_evf_clear())
    {
        pinned = 1;
        return error ? error : 33;
    }
    if (sensor && !error && !lfixed)
        error = 36;
    if (!error && (wrefused || winstalls != before + 1))
        error = 26;
    if (wleak)
    {
        pinned = 1;
        return 63;
    } /* a tall frame was written although its request was made to skip: memory beyond Canon's buffer is lost
       */
    if (!error)
    {
        layout_is(grant, wrow);
        if (sensor)
        {
            /* No RAW is written until the burst: every request is made to skip. Frames go straight into the
             * photo memory, then into one file. */
            nstep('n');
            error = night();
            nstep('b');
            if (suite && !pinned)
            {
                shoot_free_suite(suite);
                suite = 0;
            }
        }
        else
        {
            error = settled() ? capture() : 1;
        }
    }
    if (sensor)
    {
        /* Preserve the timing records and reserved sensor status fields in the report. */
        uint32_t *o = (uint32_t *)report[DIAG] + TRACE * 4 + DROWS * BYTES / 16 + SCANS * SROWS * 8 + 4 * SW;
        llogs = llogs > 24 ? 24 : llogs;
        while (llogs < LLOG)
        {
            long_log(2);
            msleep(10);
        }
        memcpy(o, llog, sizeof(llog));
        o[LLOG * 8] = ltimed;
        o[LLOG * 8 + 1] = flips;
        memcpy(o + 12 * SW, seen_rows, sizeof(seen_rows));
    }
    if (sensor && !error && (W32(LTIME) != LVS || W32(LTIME + 4) != LCLK || W32(0x12f74) - (LVS - 2) > 4))
        error = 38; /* the shorter frame never took hold */
    if (!long_evf_clear())
    {
        pinned = 1;
        return error ? error : 33;
    }
    if (!error && sensor && (!af_trimmed() || !all_lists(0)))
        error = 16;
    return error;
}
/* Each Live View start recalculates RAW dimensions before installing the driver table.
 * Intercept that installation once for capture and restore the stock layout on the next start. */
static unsigned direct(void)
{
    cover_on();
    if (!wide_prepare(grant))
        return 27;
    hook = (uint32_t)(uintptr_t)wtable; /* from the start on. Until then Canon's table stays */
    phase = 3;
    cover_check();
    unsigned error = alive() ? wide(1) : 28;
    cover_check();
    return error;
}
static unsigned phases(void)
{
    unsigned error = direct();
    if (pinned)
        return error ? error : 33;
    if (!nstops)
    {
        wwiden = 0;
        return error ? error : 28;
    } /* Live View was never stopped: nothing of Canon's was changed, nothing to put back */
    {
        if (!alive())
        {
            wwiden = 0; /* a later start of Live View gets Canon's own size */
            long_clear();
            CMOS = ORIGINAL;
            pinned = 1;
            return error ? error : 29;
        }
        wwiden = 0;
        if (cycle(0))
        {
            pinned = 1;
            return error ? error : 12;
        }
        alive_min = 15;
        if (!lip_back() && !error)
            error = 37;
        if (!long_stock())
        {
            pinned = 1;
            return error ? error : 37;
        }
    }
    if (!wide_unhook())
    {
        pinned = 1;
        return error ? error : 30;
    }
    hook = TABLE;
    layout_is(BASE, 4248);
    phase = 4;
    unsigned last = 1;
    /* Allow brief delays after a card write before declaring restoration unsafe. */
    for (unsigned i = 0; i < 3 && last; i++)
    {
        report[3 + phase * STRIDE][1] = 0;
        last = settled() ? capture() : 1;
    }
    if (last)
    {
        /* Canon's table, sizes and destination are back and the writer is in Canon's buffer for 200 ms:
         * nothing left to protect. */
        unsigned safe = 1;
        for (unsigned i = 0; i < 20; i++)
        {
            unsigned p = READ(0xd0026408);
            safe &= ready(tap) && route() == tap && p >= BASE && p <= BASE + pitch * rows;
            msleep(10);
        }
        if (!safe)
            pinned = 1;
        return error ? error : 100 + last;
    }
    if (!error)
        report[0][1] = 5;
    if (!af_stock())
        return error ? error : 17;
    return error;
}
static unsigned armed(void)
{
    if (!stock_movie() || raw_lv_is_enabled())
        return 20;
    if (CMOS != ORIGINAL || READ(0xfe5a3bb8) != 0x12f38)
        return 10;
    if (!af_stock() || !prepare())
        return 11;
    unsigned bad = long_prepare();
    if (bad)
        return bad;
    if (!reserve())
        return 25;
    nstep('a');
    raw_lv_request();
    msleep(350);
    nstep('p');
    unsigned error = stock_movie() && raw_lv_is_enabled() ? phases() : 21;
    if (!pinned)
        cover_off(); /* pinned: the sensor may still send the tall rows, Canon's picture would be pink and
                        black lines */
    /* Pinned: the writer may still use the grant and this module's hook. Change nothing else. */
    if (pinned)
        return error;
    raw_lv_release();
    msleep(350);
    if (guards())
    {
        fio_free(block);
        if (block2)
            fio_free(block2);
    }
    else if (!error)
        error = 31;
    return error;
}
#include "series_state.h"
