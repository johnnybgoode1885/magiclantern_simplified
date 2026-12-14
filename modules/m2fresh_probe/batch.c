/* 5D4.133: temporary 4K CMOS images. Keep TG, FIFO and DMA at Canon sizes.
 * Each modified trial and stock recovery share one USB invocation.
 * If LV stops advancing, never try a second pause on the stalled path. */
#include "dryos.h"
#include "propvalues.h"

extern void PauseLiveView(void);
extern int ResumeLiveView(void);
extern int lv_paused;
#define WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define CMOS WORD(0x12f64)
#define ORIGINAL 0x7e12307cu
#define SHADOW 0x40d6c000u
#define SAMPLES 48
#define ROWS (138 + SAMPLES)
const uint32_t rawprobe_abi = 1;
static uint32_t image[0x37dc / 4] __attribute__((aligned(32)));
static uint32_t report[2][ROWS][3];
static uint32_t (*rows)[3];
static unsigned phase, cursor, block;
enum { STOCK, SHIFT, BOTH, EVENTS, FLAGS, END };
static const uint32_t slots[] = {0x03b50000,0x361a8000};
static int stopped;

struct change { unsigned offset, stock, wide; };
static const struct change changes[] = {
    {0xb58, 0x14c102be, 0x14c002be},
    {0xb60, 0x16cb610f, 0x16ffffff},
    {0xb68, 0x174868b0, 0x177ff8b0},
    {0xb6c, 0x18010154, 0x18000154},
    {0xc00, 0x368efa06, 0x36bfffff},
    {0xc08, 0x378efa06, 0x37bfffff},
    {0xc3c, 0x49d15ab2, 0x49ffffff},
    {0xba8, 0x1d00072a, 0x1d000407},
    {0xbac, 0x1d401d0b, 0x1d40202e},
};

static int prepare(void)
{
    memcpy(image, (const void *)ORIGINAL, sizeof(image));
    for (unsigned i = 0; i < 9; ++i) {
        unsigned offset = changes[i].offset / 4;
        if (image[offset] != changes[i].stock)
            return 0;
        /* 53 and 60 are flags. 5B, 5D, DA, DE and 127 are events.
         * Every wide case uses the same HMD8/9 and nine ISO copies. */
        int flag = i == 0 || i == 3;
        if (phase == BOTH || (phase >= BOTH && i >= 7) ||
            (phase == EVENTS && !flag) || (phase == FLAGS && flag))
            image[offset] = changes[i].wide;
    }
    if (phase == SHIFT) {
        image[0xba8/4] = 0x1d00062a;
        image[0xbac/4] = 0x1d401c0b;
    }
    for (unsigned bank = 0; bank < 9; ++bank) {
        static const unsigned offsets[] = {0x1efc, 0x1f24, 0x1f28};
        for (unsigned i = 0; i < 3; ++i) {
            unsigned index = (offsets[i] + 196 * bank) / 4;
            unsigned stock = changes[6+i].stock;
            unsigned value = image[changes[6+i].offset / 4];
            if (image[index] != ((stock << 16) | (stock >> 16)))
                return 0;
            image[index] = (value << 16) | (value >> 16);
        }
    }
    return 1;
}

static int idle(void)
{
    return lv && !lv_paused && is_movie_mode() && !RECORDING_STATE &&
           video_mode_fps == 25 && video_mode_resolution == 3 &&
           !video_mode_crop && lv_dispsize == 1 &&
           WORD(0x1362c) == 11 && WORD(0x9fe8) == SHADOW &&
           WORD(0x13658) == 4248 && WORD(0x1365c) == 2214 &&
           WORD(0x47bf4) == 1444 && WORD(SHADOW + 0x26410) == 0x03751270 && WORD(SHADOW + 0x58010) == 0x0875180c;
}

/* Average 16 by 8 RAW12 samples per bin, three horizontal bands.
 * Each group of four pixels occupies three little-endian halfwords. */
static int profile(unsigned first)
{
    uint32_t address = WORD(SHADOW + 0x58008) & 0x3fffffff;
    if (address != slots[0] && address != slots[1])
        return 0;
    rows[5][first] = address;
    const volatile uint16_t *raw = (const volatile uint16_t *)(uintptr_t)(address | 0x40000000);
    for (unsigned band = 0; band < 3; ++band) {
        unsigned y = 448 + band * 624;
        for (unsigned bin = 0; bin < 256; ++bin) {
            unsigned sum = 0;
            for (unsigned dy = 0; dy < 8; ++dy) {
                const volatile uint16_t *p = raw + (y + dy) * 3078 + bin * 12;
                for (unsigned x = 0; x < 12; x += 3) {
                    unsigned a = p[x], b = p[x+1], c = p[x+2];
                    sum += (a >> 4) + ((a & 15) << 8) + (b >> 8);
                    sum += ((b & 255) << 4) + (c >> 12) + (c & 4095);
                }
            }
            unsigned level = sum / 128;
            uint32_t *word = &rows[8 + bin/2][band];
            unsigned shift = 16 * (bin % 2);
            if (first) {
                unsigned before = (*word >> shift) & 65535;
                rows[6][band] += before > level ? before - level : level - before;
                *word &= ~(65535u << shift);
            }
            *word |= level << shift;
        }
    }
    return 1;
}

/* Sparse observation, not a claim of completed DMA. Discard a read
 * spanning a shadow address transition. Track repeats per physical slot. */
static int observe(unsigned n, unsigned elapsed)
{
    unsigned addr = WORD(SHADOW + 0x58008) & 0x3fffffff;
    if (addr != slots[0] && addr != slots[1]) return 0;
    unsigned slot = addr == slots[1];
    const volatile uint32_t *p = (const volatile uint32_t *)(uintptr_t)(addr | 0x40000000);
    uint32_t hash = 2166136261u;
    for (unsigned y = 32; y < 2166; y += 64)
        for (unsigned x = 8; x < 1539; x += 96)
            hash = (hash ^ p[y * 1539 + x]) * 16777619u;
    if ((WORD(SHADOW + 0x58008) & 0x3fffffff) != addr) {
        ++rows[5][2];
        return 1;
    }
    uint32_t *stat = rows[136+slot];
    uint32_t *sample = rows[138+n];
    sample[0] = elapsed;
    sample[1] = addr;
    sample[2] = hash;
    ++stat[0];
    for (unsigned i = 0; i < n; i++)
        if (rows[138+i][1] == addr && rows[138+i][2] == hash) {
            ++stat[2];
            return 1;
        }
    ++stat[1];
    return 1;
}

static int cadence(void)
{
    unsigned start = get_ms_clock(), last = WORD(0x47704);
    unsigned low = 0xffffffff, high = 0, count = 0, prev = 0;
    while ((unsigned)get_ms_clock() - start < 1600) {
        if (!idle()) return 0;
        unsigned current = WORD(0x47704);
        unsigned lines = WORD(0x12f74);
        if (current != last) {
            unsigned elapsed = (unsigned)get_ms_clock() - start;
            if (count >= SAMPLES || elapsed-prev > 120 || !observe(count,elapsed)) return 0;
            prev = elapsed;
            ++count;
        }
        last = current;
        if (lines < low) low = lines;
        if (lines > high) high = lines;
        msleep(2);
    }
    rows[1][0] = count;
    rows[1][1] = low;
    rows[1][2] = high;
    return count >= 34 && count <= 46 && low >= 1384 && high <= 1387 &&
           (unsigned)get_ms_clock() - start - prev <= 120;
}

/* Require a usable reference before any trial and after each recovery.
 * A stuck slot, or a cycle of two old frames, cannot qualify. */
static int fresh(void)
{
    for (unsigned i = 136; i < 138; ++i)
        if (rows[i][0] < 10 || rows[i][1] * 4 < rows[i][0] * 3) return 0;
    return 1;
}

static unsigned measure(unsigned mode, int restart)
{
    phase = mode;
    if (WORD(0xfe5a3bb8) != 0x12f38 || WORD(0xfe20cb80) != 0x1362c ||
        CMOS != ORIGINAL || !idle() || WORD(0x1367c) != 0x406a6fa0 ||
        WORD(0x406a7104) != 0xfee31524)
        return 1;
    if (!prepare()) return 2;
    if (restart) {
        if (mode != STOCK) CMOS = (uintptr_t)image;
        PauseLiveView();
        msleep(500);
        if (!lv_paused || !ResumeLiveView()) return 3;
        msleep(1500);
    }
    if (!idle() || !profile(0) || !cadence()) return 4;
    if (!idle() || !profile(1)) return 5;
    rows[2][0] = WORD(0x13658);
    rows[2][1] = WORD(0x1365c);
    rows[2][2] = WORD(0x13058);
    rows[3][0] = WORD(SHADOW + 0x26410);
    rows[3][1] = WORD(SHADOW + 0x58010);
    rows[3][2] = WORD(0x47bf4);
    rows[4][0] = WORD(CMOS + 0xba8);
    rows[4][1] = WORD(CMOS + 0xbac);
    rows[4][2] = WORD(CMOS + 0xc3c);
    rows[7][0] = WORD(0x13784);
    rows[7][1] = WORD(0x47bf8);
    rows[7][2] = WORD(0x47bfc);
    return 0;
}

static unsigned collect(unsigned which, unsigned mode, int restart)
{
    rows = report[which];
    rows[0][0] = mode;
    unsigned status = measure(mode,restart);
    if (CMOS == (uintptr_t)image) CMOS = ORIGINAL;
    if (CMOS != ORIGINAL) status = 7;
    rows[0][1] = status;
    rows[0][2] = CMOS;
    return status;
}

void rawprobe_run(uint32_t out[4])
{
    unsigned length = block == STOCK ? ROWS : 2*ROWS;
    if (!cursor) {
        memset(report, 0, sizeof(report));
        report[1][0][1] = 6;
        if (stopped || block >= END) {
            stopped = 1;
            report[0][0][1] = 6;
        } else if (collect(0,block,block != STOCK)) {
            stopped = 1; /* never pause again after a cadence failure */
        } else {
            int valid = fresh();
            if (block != STOCK && (collect(1,STOCK,1) || !fresh())) stopped = 1;
            if (block <= SHIFT && !valid) stopped = 1;
        }
    }
    out[0] = 0x4d460000 | (block << 10) | cursor;
    memcpy(out+1, report[cursor/ROWS][cursor%ROWS], 12);
    if (++cursor == length) {
        cursor = 0;
        if (block < END) ++block;
    }
}


