#ifndef FHD_LJ_HUFFMAN_H
#define FHD_LJ_HUFFMAN_H

#include <stdint.h>

/* Persisted raw.5d4.lossless values. Keep the original three indices. */
enum { LJ_PLAIN, LJ_CANON14, LJ_CANON12, LJ_NAVY12, LJ_NAVY10, LJ_FIT14, LJ_CANON10, LJ_FORMAT_COUNT };

/* Preserve precision for saved experimental formats without touching encoder
 * registers. Never reuse an old custom-table ID for new recordings. */
static inline int lj_record_format(int format)
{
    switch (format)
    {
        case LJ_PLAIN: return LJ_PLAIN;
        case LJ_CANON12: case LJ_NAVY12: return LJ_CANON12;
        case LJ_CANON10: case LJ_NAVY10: return LJ_CANON10;
        default: return LJ_CANON14;
    }
}

static inline int lj_next_format(int format, int delta)
{
    const int modes[] = {LJ_PLAIN, LJ_CANON14, LJ_CANON12, LJ_CANON10};
    int current = lj_record_format(format);
    int i = current == LJ_CANON10 ? 3 : current;
    return modes[(i + (delta > 0 ? 1 : 3)) % 4];
}

/* Keep one persisted format key. A table change must never change levels. */
static inline int lj_other_table(int format)
{
    switch (format)
    {
        case LJ_CANON14: return LJ_FIT14;
        case LJ_FIT14:   return LJ_CANON14;
        case LJ_CANON12: return LJ_NAVY12;
        case LJ_NAVY12:  return LJ_CANON12;
        default: return format;
    }
}

static inline unsigned lj_depth(int format)
{
    return format == LJ_NAVY10 || format == LJ_CANON10 ? 10 :
           format == LJ_NAVY12 || format == LJ_CANON12 ? 12 : 14;
}

/* Compare the actual DHT with the camera's own first bank. */
#define LJ_STOCK_DHT ((const uint32_t *)0xfeb1a448u)

/* Measured total bit cost per residual category (prefix plus amplitude).
 * The host estimator needs neither the codewords nor their symbol order. */
static inline unsigned lj_stock_cost(const unsigned hist[15])
{
    static const uint8_t bits[15] = { 5, 7, 7, 7, 7, 8, 8, 10, 11, 13, 15, 19, 19, 22, 24 };
    unsigned cost = 0;
    for (unsigned i = 0; i < 15; ++i) cost += bits[i] * hist[i];
    return cost;
}

/* Navy's 7D2 LJ92 tables (navy-huffman-tables, GPL-2.0).
 * Little endian BITS[16], HUFFVAL[15], pad. */
static const uint32_t lj_navy12[8] = {
    0x01030200, 0x01010101, 0x01010101, 1,
    0x02010300, 0x07060504, 0x0b0a0908, 0x000e0d0c
};
static const uint32_t lj_navy10[8] = {
    0x01010300, 0x01010101, 0x00010101, 3,
    0x03020100, 0x07060504, 0x0d0a0908, 0x000e0c0b
};

/* Trained on 5D4 RAW14 predictor-1 differences with eos-m10-raw
 * 94e2eff tools/m10huff.py (ssss_hist shift=0, add 30000
 * counts per category before table() to limit rare code lengths). Both components
 * use this same codebook. Keep Canon levels and precision. */
static const uint32_t lj_fit14[8] = {
    0x01040100, 0x00010503, 0x00000000, 0x00000000,
    0x03050400, 0x01080706, 0x0b0a0902, 0x000d0e0c
};

static inline const uint32_t *lj_custom_table(int format)
{
    if (format == LJ_FIT14) return lj_fit14;
    return format == LJ_NAVY12 ? lj_navy12 : format == LJ_NAVY10 ? lj_navy10 : 0;
}

/* Guest RAM fixtures only. Canon owns the live banks. */
#ifndef CONFIG_MAGICLANTERN
static int lj_banks_match(const volatile uint32_t *banks, const uint32_t *table)
{
    for (int b = 0; b <= 16; b += 16)
        for (int i = 0; i < 8; i++)
            if (banks[b + i] != table[i])
                return 0;
    return 1;
}

static int lj_write_banks(volatile uint32_t *banks, const uint32_t *table)
{
    for (int b = 0; b <= 16; b += 16)
        for (int i = 0; i < 8; i++)
            banks[b + i] = table[i];
    return lj_banks_match(banks, table);
}

#endif

/* Exact 5D4 SOI + combined DHT layout. Never patch a mismatched header:
 * the encoder might also have used a different table for the scan. */
static int lj_dht_matches(const volatile uint8_t *p, uint32_t size, const uint32_t *table)
{
    if (size < 70 || p[0] != 0xff || p[1] != 0xd8 || p[2] != 0xff ||
        p[3] != 0xc4 || p[4] != 0 || p[5] != 66 || p[6] != 0 || p[38] != 1)
        return 0;
    for (int i = 0; i < 31; i++)
    {
        uint8_t byte = table[i / 4] >> (8 * (i % 4));
        if (p[7 + i] != byte || p[39 + i] != byte)
            return 0;
    }
    return 1;
}

#endif
