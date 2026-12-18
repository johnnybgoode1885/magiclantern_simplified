#ifndef LJ_SELECT_H
#define LJ_SELECT_H
#include "fhd_lj_huffman.h"
#include "fhd_lj_geometry.h"

/* Sample predictor-1 residuals in both channels of each Bayer row pair.
 * Input is the completed, uncached RAW14 prime, before worker ownership.
 * Cost excludes byte stuffing. Require a margin over stock before suggesting a different table. */
/* Estimate Canon12 from the RAW14 source. Keep the 14-bit scan midpoint. */
static inline int lj_sample_level(int raw, unsigned shift)
{
    return shift ? (raw + 2) >> 2 : raw;
}

static inline unsigned lj_category(int d)
{
    unsigned a = d < 0 ? -d : d;
    return a ? 32u - __builtin_clz(a) : 0;
}

static inline unsigned lj_table_bits(const unsigned hist[15], const uint32_t *words)
{
    const uint8_t *p = (const uint8_t *)words;
    unsigned cost = 0, k = 16;
    for (unsigned len = 1; len <= 16; len++)
        for (unsigned i = 0; i < p[len-1]; i++)
        {
            unsigned category = p[k++];
            cost += hist[category] * (len + category);
        }
    return cost;
}

static inline int lj_select_table(const volatile uint16_t *base, const struct lj_window *window,
                                  int format, unsigned *stock, unsigned *alternative)
{
    *stock = *alternative = 0;
    unsigned depth = lj_depth(format);
    if (!format || depth == 10) return format;
    int canon = depth == 14 ? LJ_CANON14 : LJ_CANON12;
    if (!base || !window || window->width < 128 || window->height < 64 ||
        window->x % 8 || window->x + window->width > LJ_CAPTURE_W ||
        window->y + window->height > LJ_CAPTURE_H) return canon;
    unsigned hist[15] = {0};
    unsigned shift = 14 - depth;
    for (unsigned y = 0; y < 32; y++)
    {
        unsigned line = window->y + 2 * (((2*y+1)*(window->height/2))/64);
        for (unsigned x = 0; x < 16; x++)
        {
            unsigned group = window->x/8 + (2*x+1)*(window->width/8)/32;
            for (unsigned i = 0; i < 2; i++)
            {
                const volatile uint16_t *p = base + (line+i)*(LJ_CAPTURE_PITCH/2) + 7*group;
                int a=p[0], b=p[1], c=p[2], d=p[3];
                int p0=a>>2, p1=((a&3)<<12)|(b>>4);
                int p2=((b&15)<<10)|(c>>6), p3=((c&63)<<8)|(d>>8);
                hist[lj_category(lj_sample_level(p2,shift)-lj_sample_level(p0,shift))]++;
                hist[lj_category(lj_sample_level(p3,shift)-lj_sample_level(p1,shift))]++;
            }
        }
    }
    int other = lj_other_table(canon);
    *stock = lj_table_bits(hist, lj_canon);
    *alternative = lj_table_bits(hist, lj_custom_table(other));
    return *alternative * 100 < *stock * 97 ? other : canon;
}
#endif
