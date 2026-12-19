/* 5D4 1.3.3. Longer sensor line: 144 + 4104+2*WIDE_D image, 88 + 1344 AF. AF stays Canon's. RAM
 * only. Phases: 0 stock, 1 stock layout into the owned buffer, 2 stock 5680 row with the stock
 * sensor window, 3 longer row with the wide sensor window, 4 stock again. */
#include "tap.h"
#ifndef MOCK_PHASE
extern void raw_lv_request(void);
extern void raw_lv_release(void);
extern void PauseLiveView(void);
extern int ResumeLiveView(void);
extern void dcache_clean(uint32_t, uint32_t, uint32_t, uint32_t); /* write-back only, FE32CD3B */
#define CMOS (*(volatile uint32_t *)0x12f64)
#define STOCK ((const void *)0x7e12307c)
#define AF0 (*(volatile uint32_t *)0x21a98)
#define AF1 (*(volatile uint32_t *)0x21a9c)
#endif
#include "row.h"
#include "long.h"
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
    AF = 1344,
    TRIM = 0
};
/* Multiples of 24 also keep Canon at 2213 stored rows (FE20D338 drops one unless the frame is a
 * multiple of 32). */
_Static_assert(WIDE_D % 24 == 0 && 2 * WIDE_D < AF, "width step");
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
            if (img ? (x != 1320 - WIDE_D || y != 5424 + WIDE_D) : (y - x != AF - 2 * TRIM))
                return 0;
            continue;
        }
        if (img ? (x != 1320 || y != 5424) : (y - x != AF || x % 4 || x > 6720 - AF))
            return 0;
        x = img ? 1320 - WIDE_D : x + TRIM;
        y = img ? 5424 + WIDE_D : y - TRIM;
        uint32_t v = reg << 22 | enc(x, 0), w = (reg + 1) << 22 | enc(y, 1);
        *p = swap ? halves(v) : v;
        *q = swap ? halves(w) : w;
    }
    if (!swap)
    {
        /* Line period, clocks/2 - 1. Registers 60, 5B, 5C and 5D keep Canon's AF to image switch.
         */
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
static int all_lists(unsigned make)
{
    for (int k = -1; k < 9; k++)
        if (!layout(image + (k < 0 ? 0xb24 : 0x1e8c + 196 * k) / 4, k < 0 ? 113 : 49, k >= 0, make,
                    0))
            return 0;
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
static int af_trimmed(void)
{
    return AF0 == af[0] + TRIM && AF1 == af[1] - TRIM;
}
static int af_hold(void)
{
    if (af_trimmed())
        return 1;
    if (!af_stock())
        return 0;
    af[0] = AF0;
    af[1] = AF1;
    AF0 = af[0] + TRIM;
    AF1 = af[1] - TRIM;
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
           video_mode_resolution == 3 && !video_mode_crop && lv_dispsize == 1 &&
           READ(0x1362c) == 11 && READ(0x9fe8) == SH && READ(0x13658) == 4248 &&
           READ(0x1365c) == 2214 && READ(0x842c) == TABLE;
}
static unsigned cycle(int wide)
{
    PauseLiveView();
    msleep(500);
    if (!lv_paused)
        return 12;
    /* PauseLiveView sets lv_paused even when Canon did not confirm within its 1 s wait. The RAW
     * tap is requested here, so a running Live View completes a write every 80 ms. Change nothing
     * of Canon's unless the writes have stopped. */
    unsigned writes = raw_5d4_write_completions();
    msleep(200);
    if (raw_5d4_write_completions() != writes || READ(0xd0026400) & 8)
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
    if (!ResumeLiveView())
        return 12;
    unsigned quiet = 0, seen = rewrites;
    for (unsigned i = 0; i < 150; i++)
    {
        msleep(10);
        if (!wide)
            continue;
        if (!af_hold())
            return 15;
        quiet = seen == rewrites ? quiet + 1 : 0;
        seen = rewrites;
    }
    return wide && quiet < 50 ? 15 : 0;
}
static void *block;
static uint32_t grant, pinned;
enum
{
    GUARD = 0x541fea44,
    SPAN = WBYTES
};
static int guards(void)
{
    for (unsigned i = 1; i <= 16; i++)
        if (W32(grant - 4 * i) != GUARD || W32(grant + ((SPAN + 3) & ~3u) + 4 * i) != GUARD)
            return 0;
    return 1;
}
/* Same memory bank as Canon's fixed buffer (0x4.., 0x5..), so the suppressed requests stay
 * suppressed. */
static int reserve(void)
{
    void *skip[12];
    unsigned n = 0;
    while (n < 12 && !block)
    {
        void *p = fio_malloc(SPAN + 4096);
        if (!p)
            break;
        uint32_t a = (uint32_t)(uintptr_t)p;
        if (a >= 0x40010000 && a + SPAN + 4096 <= 0x5ff00000)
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
/* Require advancing frames before another Live View pause. */
static int alive(void)
{
    unsigned last = READ(0x47704), n = 0;
    if (!lv || lv_paused)
        return 0;
    for (unsigned i = 0; i < 100; i++)
    {
        msleep(10);
        unsigned v = READ(0x47704);
        n += v != last;
        last = v;
    }
    report[1][2] = report[1][2] << 8 | n;
    return n >= 15;
}
static void layout_is(uint32_t to, unsigned w)
{
    dest = to & 0x3fffffff;
    width = w;
    pitch = w * 14 / 8;
    rows = w != 4248 ? WROWS : 2213;
    tap = w != 4248 ? 16 : 8;
    lineclk = w == WLONG ? LCLK : 1444;
}
static unsigned capture(void)
{
    uint32_t (*r)[3] = report + HEADERS + phase * STRIDE;
    if (!ready(tap) || route() != tap)
        return 1;
    if (wrow == WLONG && phase == 3)
        scan_rows((uint32_t *)report[DIAG]);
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
static unsigned settled(void)
{
    for (unsigned i = 0; i < 60; i++)
    {
        if (ready(tap) && route() == tap)
            return 1;
        msleep(10);
    }
    return 0;
}
static uint32_t live_periods, live_clocks, live_audio_periods;

static unsigned wide(int sensor)
{
    unsigned before = winstalls;
    wwiden = 1;
    if (!wide_evf_set())
        return 32;
    wrow = WSTOCK;
    if (sensor)
    {
        if (!long_evf_set())
            return wide_evf_clear() ? 34 : (pinned = 1, 33);
        wrow = WLONG;
    }
    unsigned error = cycle(sensor);
    /* Restore the sensor pointers and stop without another pause if frames stall. */
    if (sensor && !error && !alive())
    {
        long_clear();
        CMOS = ORIGINAL;
        wwiden = 0; /* a later Live View start keeps Canon's tap, matching the stock sensor row */
        wrow = WSTOCK;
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
    if (!error)
    {
        layout_is(grant, wrow);
        /* Canon sends its stock width list every frame in mode 3. Ours must follow for as long as
         * frames are read. */
        error = settled() ? capture() : 1;
    }
    if (sensor && !error)
    {
        live_periods = W32(LTIME);
        live_clocks = W32(LTIME + 4);
        live_audio_periods = W32(0x12f74);
        if (live_periods != LVS || live_clocks != LCLK || live_audio_periods - (LVS - 2) > 4)
            error = 38;
    }
    /* The width-list hook stays installed until phases() has restored the stock row. Canon
     * resends its stock list every frame, so removing ours earlier runs frames with a 6784 row and
     * 5680 widths. */
    if (!error && sensor && (!af_trimmed() || !all_lists(0)))
        error = 16;
    return error;
}
static unsigned phases(void)
{
    hook = TABLE;
    layout_is(BASE, 4248);
    if (!ready(8))
    {
        unsigned g = READ(SH + 0x26410), s = READ(SH + 0x3724c);
        if (!((g == 0x03751270 && s == 0x120) || (g == 0x08a41d0a && s == 0x20)))
            return 22;
        if (cycle(0))
            return 23;
    }
    if (!ready(8) || route() != 8)
        return 24;
    phase = 0;
    unsigned error = capture();
    if (error)
        return error;
    report[0][1] = 1;
    if (!wide_prepare(grant) || !wide_hook())
        return 27;
    hook = READ(WSLOT);
    layout_is(grant, 4248);
    phase = 1;
    error = settled() ? capture() : 1;
    if (!error)
    {
        report[0][1] = 2;
        for (int s = 0; s < 2 && !error; s++)
        {
            phase = 2 + s;
            error = alive() ? wide(s) : 28;
            if (!error)
                report[0][1] = 3 + s;
            if (pinned)
                return error ? error : 33;
        }
        if (!alive())
        {
            long_clear();
            CMOS = ORIGINAL;
            wwiden = 0;
            wrow = WSTOCK;
            pinned = 1;
            return error ? error : 29;
        }
        wwiden = 0;
        if (cycle(0))
        {
            pinned = 1;
            return error ? error : 12;
        }
        if (!long_stock())
        {
            pinned = 1;
            return error ? error : 37;
        }
        /* Stock row restored while paused. Only now stop following Canon's width list. */
        if (!long_evf_clear())
        {
            pinned = 1;
            return error ? error : 33;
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
    unsigned last = settled() ? capture() : 1;
    if (last)
    {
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
    raw_lv_request();
    msleep(350);
    unsigned error = stock_movie() && raw_lv_is_enabled() ? phases() : 21;
    /* Pinned: the writer may still use the grant and this module's hook. Change nothing else. */
    if (pinned)
        return error;
    raw_lv_release();
    msleep(350);
    if (guards())
        fio_free(block);
    else if (!error)
        error = 31;
    return error;
}
void rawprobe_run(uint32_t out[4])
{
    static unsigned once;
    if (!once)
    {
        once = 1;
        report[0][0] = armed();
        report[0][2] = slow;
        report[0][1] |= WIDE_D << 16;
        report[1][0] = CMOS;
        report[1][1] = phase | pinned << 8 | raw_lv_is_enabled() << 9 |
                       (af_stock() ? 1u : 0u) << 10 | (READ(WSLOT) == TABLE ? 1u : 0u) << 11 |
                       rewrites << 16;
        report[2][0] = grant;
        report[2][1] =
            winstalls | wrefused << 8 | (wother & 15) << 16 | (wcalls & 15) << 20 | wcaught << 24;
        report[2][2] = wredirect;
    }
    if (cursor == 3)
    {
        report[3][0] = WIDE_D * 2 + 4104;
        report[3][1] = WROWS;
        report[3][2] = WLONG;
        report[4][0] = lcell[0];
        report[4][1] = lcell[1];
        report[4][2] = lcell[2];
        report[5][0] = lfixed;
        report[5][1] = ltimed;
        report[5][2] = flips;
        report[6][0] = live_periods;
        report[6][1] = live_clocks;
        report[6][2] = live_audio_periods;
    }
    out[0] = TAG | cursor;
    memcpy(out + 1, report[cursor], 12);
    if (++cursor == ROWS)
        cursor = 0;
}

/* The driver can still reference our buffers or callbacks after a stalled
 * transfer. Keep this probe resident in that case until a power cycle. */
int rawprobe_can_unload(void)
{
    return !pinned;
}
