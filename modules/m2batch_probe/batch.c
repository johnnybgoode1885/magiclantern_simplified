/* 5D4.133: temporary 4K CMOS images. Keep TG, FIFO and DMA at Canon sizes.
 * One call per phase; always release the blob pointer before returning.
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
#define ROWS 136
const uint32_t rawprobe_abi = 1;
static uint32_t image[0x37dc / 4] __attribute__((aligned(32)));
static uint32_t rows[ROWS][3];
static unsigned phase, cursor;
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
        if (phase == 2)
            image[offset] = changes[i].wide;
    }
    if (phase == 1) {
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
           WORD(0x47bf4) == 1444 && WORD(SHADOW + 0x58010) == 0x0875180c;
}

/* Average 16 by 8 RAW12 samples per bin, three horizontal bands.
 * Each group of four pixels occupies three little-endian halfwords. */
static int profile(unsigned first)
{
    uint32_t address = WORD(SHADOW + 0x58008) & 0x3fffffff;
    if (address < 0x100000 || address > 0x40000000 - 6156 * 2166 || (address & 3))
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

static int cadence(void)
{
    unsigned start = get_ms_clock(), last = WORD(0x47704);
    unsigned low = 0xffffffff, high = 0, count = 0;
    while ((unsigned)get_ms_clock() - start < 1000) {
        if (!idle()) return 0;
        unsigned current = WORD(0x47704);
        unsigned lines = WORD(0x12f74);
        if (current != last) ++count;
        last = current;
        if (lines < low) low = lines;
        if (lines > high) high = lines;
        msleep(2);
    }
    rows[1][0] = count;
    rows[1][1] = low;
    rows[1][2] = high;
    return count >= 20 && count <= 30 && low >= 1384 && high <= 1387;
}

static unsigned run(void)
{
    if (WORD(0xfe5a3bb8) != 0x12f38 || WORD(0xfe20cb80) != 0x1362c ||
        CMOS != ORIGINAL || !idle() || WORD(0x1367c) != 0x406a6fa0 ||
        WORD(0x406a7104) != 0xfee31524)
        return 1;
    if (!prepare())
        return 2;
    if (phase) {
        if (phase < 3)
            CMOS = (uintptr_t)image;
        PauseLiveView();
        msleep(500);
        if (!lv_paused || !ResumeLiveView())
            return 3;
        msleep(1500);
    }
    if (!idle() || !profile(0) || !cadence())
        return 4;
    if (!idle() || !profile(1))
        return 5;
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

void rawprobe_run(uint32_t out[4])
{
    if (!cursor) {
        memset(rows, 0, sizeof(rows));
        rows[0][0] = phase;
        rows[0][1] = stopped || phase >= 4 ? 6 : run();
        if (CMOS == (uintptr_t)image)
            CMOS = ORIGINAL;
        rows[0][2] = CMOS;
        if (rows[0][1] || CMOS != ORIGINAL)
            stopped = 1;
    }
    out[0] = 0x4d420000 | cursor;
    memcpy(out + 1, rows[cursor], 12);
    if (++cursor == ROWS) {
        cursor = 0;
        ++phase;
    }
}
