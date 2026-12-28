#include "dryos.h"
#include "propvalues.h"
extern int raw_lv_is_enabled(void);
extern void *lv_raw_get_buffer(void);
extern int lv_raw_get_width(void), lv_raw_get_height(void), lv_raw_get_bits_per_pixel(void);
extern unsigned int raw_5d4_write_completions(void);
extern int lv_paused;
extern uint32_t raw_5d4_write_ticks(void);
extern uint32_t raw_5d4_write_edmac8(void);
#define READ(a) (*(const volatile uint32_t *)(uintptr_t)(a))
#undef RECORDING_STATE
#define RECORDING_STATE __recording
/* 5D4 1.3.3 only. Observe channel 8 by cursor and completion. No DMA starts here.
 * Destination, pitch and width follow the layout under test. */
#define PIXEL(a) (*(volatile const uint32_t *)(uintptr_t)(a)) /* aligned words only */
/* Keep the original version word at the end of the read-only data. */
const uint32_t night_engine_version = 1;
/* Magic Lantern's clock is 64 bit. Differences against 32-bit start times are only right in 32 bits, else
 * every wait ends at once from 2^32 us (71.6 min) of uptime. */
static unsigned us(void)
{
    return (unsigned)get_us_clock();
}
#define SH 0x40d6c000u
#define TABLE 0xfede36e4u
#define BASE 0x06201988u
#define LAST (dest + pitch * rows)
#define ROUTE (SH + 0x37014)
#define SEL 0x56a34u
/* Per-frame request: ISO code in the low half, exposure lines in the high half. */
#define EXPOSURE 0x47c00u
enum
{
    PROW = 144 + 4104 + 2 * WIDE_D + 88
}; /* patch cells hold the longer of the stock and the new row */
enum
{
    N = 3,
    BYTES = 4 * PROW * 14 / 8,
    META = 6,
    STEP = META + (BYTES + 16 + 11) / 12,
    STRIDE = 1 + N * STEP,
    PHASES = 5,
    LCELL = 3 + PHASES * STRIDE,
    TRACE = 1200,
    DROWS = 8,
    DIAG = LCELL + 1,
    SCANS = 1,
    SROWS = 2214,
    SW = 56,
    /* Fixed scratch allocation in 12-byte rows. Its size affects the remaining photo buffers. */
    ROWS = 141096
};
static uint32_t (*report)[3];                                                  /* during a take only */
static unsigned dest = BASE, pitch = 7434, width = 4248, rows = 2213, tap = 8; /* physical destination */
static unsigned phase;
static unsigned hook, lineclk = 1444; /* clocks per row pair at 50 MHz */
static unsigned geom(void)
{
    return (rows - 1) << 16 | pitch;
}
static int ready(unsigned id)
{
    return lv && !lv_paused && is_movie_mode() && !RECORDING_STATE && video_mode_fps == 25 &&
           video_mode_resolution == 3 && !video_mode_crop && lv_dispsize == 1 && READ(0x1362c) == 11 &&
           READ(0x9fe8) == SH && READ(0x13658) == 4248 && READ(0x1365c) == 2214 && raw_lv_is_enabled() &&
           lv_raw_get_width() == (int)width && lv_raw_get_height() == 2214 &&
           lv_raw_get_bits_per_pixel() == 14 && (uintptr_t)lv_raw_get_buffer() == (BASE | 0x40000000u) &&
           READ(SH + 0x26408) == dest && READ(SH + 0x26410) == geom() && READ(SH + 0x3724c) == 0x20 &&
           READ(0x56a30) == 8 && READ(SEL) == id && READ(SEL + 4) == 0 && READ(SEL + 8) == width &&
           READ(SEL + 12) == rows && READ(SEL + 16) == 2 && READ(0x842c) == hook;
}
static unsigned route(void)
{
    return (READ(ROUTE) >> 16) & 63;
}
/* Completion callbacks can miss frames without AF data. Poll for a moving DMA cursor
 * followed by an idle channel exactly at the end of the buffer. */
static unsigned own_done, own_busy, own_tick;
static unsigned own(void)
{
    return width != 4248 && width != 5680;
}
static unsigned writes(void)
{
    if (!own())
        return raw_5d4_write_completions();
    unsigned s = READ(0xd0026400), p = READ(0xd0026408);
    if (s == 8 && p > dest && p < LAST)
        own_busy = 1;
    else if (!s && p == LAST && own_busy)
    {
        own_busy = 0;
        own_tick = us();
        own_done++;
    }
    return own_done;
}
static unsigned write_end(void)
{
    return own() ? READ(0xd0026408) : raw_5d4_write_edmac8();
}
static unsigned write_ticks(void)
{
    return own() ? own_tick & 0xfffff : raw_5d4_write_ticks();
}
static int end_ok(unsigned id, unsigned k)
{
    return ready(id) && route() == id && !READ(0xd0026400) && READ(0xd0026408) == LAST &&
           write_end() == LAST && writes() == k;
}
/* Complete rows, every column. Part 0: rows 18 and 19 (top mask), read once while the same frame is still
 * being written further down. Part 1 and 2: rows 1074 and 1075 after the write end, copy then verify. All
 * share a phase modulo 32. */
static int patch(uint32_t (*r)[3], unsigned part)
{
    uint32_t *p = (uint32_t *)r[META] + (part ? pitch / 2 : 0);
    unsigned a = (dest | 0x40000000u) + (part ? 1074 : 18) * pitch;
    for (unsigned x = 0; x < pitch / 2; x++, a += 4, p++)
    {
        uint32_t v = PIXEL(a);
        if (part < 2)
            *p = v;
        else if (*p != v)
            return 0;
    }
    return 1;
}
/* The middle rows stay valid until the next frame reaches them, about 16 ms after it starts. */
static unsigned flips; /* reads during which ready() was briefly false, high half: reads refused */
static int rows_ok(unsigned id, unsigned k)
{
    /* Canon prepares the next frame 1.8 ms after this one at 5208 columns, so its settings may be in flux
     * here. The data is safe while the writer stays at the end. sample() checks the settings again right
     * after. */
    if (route() != id)
        return 0;
    if (!ready(id))
        flips++;
    unsigned p = READ(0xd0026408);
    return (READ(0xd0026400) ? p >= dest && p < dest + 900 * pitch : p == LAST) && writes() == k;
}
/* The gap between frames shrinks with the line length, down to 1.9 ms at 5208 columns. */
/* Rows 1074 and 1075 are safe for 40 ms and more: RAW is written every second frame. At 5208 the two reads
 * take 12 ms. */
#define READ_LIMIT 30000u
static unsigned slow; /* us from write end to the end of the reads, reported even on failure */
static unsigned since_end(void)
{
    return (us() - write_ticks()) & 0xfffff;
}
/* The frame lasts 8 sleeps. After a miss move on by 3 ms, or the same phase repeats. */
static void shift(void)
{
    for (unsigned w = us(); us() - w < 3000;)
        ;
}
static unsigned sample(unsigned stage, unsigned id)
{
    uint32_t (*r)[3] = report + 4 + phase * STRIDE + stage * STEP;
    unsigned start = us(), iso = 0, seen = 0, mask = 0, k = 0, prior = 0, late = 0;
    unsigned joined = 0, nomask = 0, noend = 0;
    unsigned off = 0;
    for (unsigned i = 0; i < 170; i++)
    {
        /* Why a frame was missed, kept when this fails. */
        r[5][0] = joined | nomask << 8 | noend << 16;
        if (!ready(id))
            return 3;
        unsigned n = writes(), t = us();
        unsigned s = READ(0xd0026400), p = READ(0xd0026408);
        if (t - start > 1600000)
            return late ? 9 : 4;
        if (n != writes() || s != READ(0xd0026400) || route() != id)
        {
            seen = 0;
        }
        else if (s == 8 && p > dest && p < LAST)
        {
            if (!seen || k != n)
            {
                k = n;
                seen = 1;
                mask = 0;
                iso = READ(EXPOSURE);
                r[0][0] = t;
                r[0][1] = p;
                r[0][2] = n;
            }
            else
            {
                if (p <= prior)
                    return 16;
                seen++;
                r[1][0] = t;
                r[1][1] = p;
                r[1][2] = n;
            }
            prior = p;
            if (!mask && p > dest + 24 * pitch && p < dest + 1600 * pitch)
            {
                patch(r, 0);
                unsigned q = READ(0xd0026408);
                if (READ(0xd0026400) == 8 && q > p && q < LAST && writes() == k)
                    mask = 1;
            }
            /* Meet the write end instead of finding it up to 10 ms later. Busy wait is bounded. */
            if (seen >= 2 && LAST - p < pitch * 831u)
            {
                unsigned w = us();
                while (us() - w < 14000 && (READ(0xd0026400) == 8 || writes() == k))
                    ;
                continue;
            }
        }
        else if (seen >= 2 && mask && n == k + 1 && end_ok(id, n))
        {
            unsigned dt = r[1][0] - r[0][0], dp = r[1][1] - r[0][1];
            if (dt < 1000 || dt > 39000 || dp / 100 * lineclk < dt * pitch / 100 * 97 ||
                dp / 100 * lineclk > dt * pitch / 100 * 103)
            {
                if (++off <= 2)
                {
                    shift();
                    seen = 0;
                    msleep(10);
                    continue;
                }
                return 7;
            }
            unsigned tick = write_ticks();
            if (since_end() > 2000)
            {
                joined++;
                shift();
                seen = 0;
                msleep(10);
                continue;
            } /* joined late, take the next frame */
            r[2][0] = t;
            r[2][1] = tick;
            r[2][2] = n;
            r[3][0] = id;
            r[3][1] = READ(ROUTE);
            r[3][2] = p;
            r[4][0] = dest;
            r[4][1] = start;
            patch(r, 1);
            unsigned first = since_end();
            if (!rows_ok(id, n) || !patch(r, 2) || !rows_ok(id, n) || tick != write_ticks())
            {
                flips += 1u << 16;
                slow = since_end();
                late = 1;
                seen = 0;
                msleep(10);
                continue;
            } /* too late for this frame, take another */
            r[4][2] = us();
            for (unsigned w = us(); !ready(id);)
                if (us() - w > 20000)
                    return 3; /* settings must come back unchanged */
            slow = since_end();
            if (slow > READ_LIMIT)
            {
                late = 1;
                seen = 0;
                msleep(10);
                continue;
            } /* too late for this frame, take another */
            ((uint32_t *)r[META])[BYTES / 4] = first;
            ((uint32_t *)r[META])[BYTES / 4 + 1] = slow;
            ((uint32_t *)r[META])[BYTES / 4 + 2] = iso;
            ((uint32_t *)r[META])[BYTES / 4 + 3] = READ(EXPOSURE);
            uint32_t hash = 2166136261u;
            for (unsigned j = 0; j < BYTES / 4; j++)
                hash = (hash ^ r[META + j / 3][j % 3]) * 16777619u;
            r[5][0] = seen;
            r[5][1] = hash;
            r[5][2] = READ(SH + 0x26410);
            return 0;
        }
        else
        {
            if (seen >= 2 && n == k + 1)
            {
                if (!mask)
                    nomask++;
                else
                    noend++;
                shift();
            }
            seen = 0;
        }
        msleep(10);
    }
    return late ? 9 : 4;
}

/* Follow the writer down one frame. The AF block ends in 68 or more columns of filler, two alternating values
 * near 2048, so two neighbouring 16-column groups (7 words) there are identical. Per row: first such group +1
 * | writer row << 16, then the 7 words before it. Every lost pixel moves the filler of all later rows. Reads
 * only. */
static int filler(unsigned a)
{
    uint32_t v = PIXEL(a);
    unsigned p = (v & 0xffff) >> 2;
    if (p < 2030 || p > 2066 || v != PIXEL(a + 28))
        return 0;
    for (unsigned i = 1; i < 7; i++)
        if (PIXEL(a + 4 * i) != PIXEL(a + 28 + 4 * i))
            return 0;
    return 1;
}
static void scan_rows(uint32_t *o)
{
    unsigned groups = pitch / 28, g = 0, w = us();
    for (unsigned i = 0; i < SROWS * 8; i++)
        o[i] = 0;
    while (us() - w < 90000)
    { /* join a frame near its top */
        unsigned p = READ(0xd0026408);
        if (READ(0xd0026400) == 8 && p > dest + 20 * pitch && p < dest + 200 * pitch)
            break;
    }
    w = us();
    for (unsigned y = 0; y < SROWS && y < rows; y++, o += 8)
    {
        unsigned b = us(), p;
        if (b - w > 60000)
            return;
        while ((p = READ(0xd0026408)) < dest + (y + 4) * pitch && READ(0xd0026400) == 8)
            if (us() - b > 2000)
                return; /* writer stands still */
        unsigned a = (dest | 0x40000000u) + y * pitch, n;
        for (n = 0; n + 1 < groups; n++)
        {
            unsigned k = (g + groups + 2 - n) % groups;
            if (k + 1 < groups && filler(a + 28 * k))
            {
                while (k && filler(a + 28 * (k - 1)))
                    k--;
                g = k;
                o[0] = (k + 1) | (p - dest) / pitch << 16;
                if (k)
                    for (unsigned i = 0; i < 7; i++)
                        o[1 + i] = PIXEL(a + 28 * (k - 1) + 4 * i);
                break;
            }
        }
    }
}
static const uint16_t drow[DROWS] = {18, 19, 600, 1074, 1800, 2100, 2150, 2212};
static void trace(void)
{
    uint32_t *o = (uint32_t *)report[DIAG];
    for (unsigned i = 0; i < TRACE; i++, o += 4)
    {
        unsigned w = us();
        o[0] = w;
        o[1] = READ(0xd0026408);
        o[2] = writes();
        o[3] = READ(0xd0026400) << 24 | route() << 16 | (READ(0xed2c) & 0xffff);
        if (i % 120 == 119)
            msleep(10);
        else
            while (us() - w < 100)
                ;
    }
    for (unsigned i = 0; i < DROWS; i++, o += PROW * 14 / 8 / 4)
        for (unsigned x = 0; x < pitch / 4; x++)
            o[x] = PIXEL((dest | 0x40000000u) + (drow[i] + (i > 3 ? RX : 0)) * pitch + 4 * x);
    for (unsigned i = 0; i < SCANS; i++, o += SROWS * 8)
        scan_rows(o);
}
