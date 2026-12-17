#ifndef METER_PACKED_H
#define METER_PACKED_H
#include <stdint.h>

/* Bounds refer to the original owned allocation, before crop compaction.
 * RAW12 is GBRG, LJ input RAW14 is RGGB even at reduced output precision. */
struct meter_raster {
    unsigned pitch, rows, x, y, width, height, bits, precision;
};

static inline int meter_geometry(const struct meter_raster *v)
{
    unsigned group = v->bits == 12 ? 4 : 8;
    if (v->bits == 12) {
        if (v->precision != 12 || v->pitch != 6156 || v->rows != 2166) return 0;
    } else if (v->bits == 14) {
        if ((v->precision != 10 && v->precision != 12 && v->precision != 14) ||
            v->pitch != 3934 || v->rows != 1265) return 0;
    } else return 0;
    unsigned width = v->pitch*8/v->bits;
    return !(v->x % group || v->width % group || v->y % 2) &&
           v->width >= 96*group && v->width <= width && v->x <= width-v->width &&
           v->height >= 108 && v->height <= v->rows && v->y <= v->rows-v->height;
}

/* Read only the first pair in a complete packing group. MSB-first stream
 * of little-endian halfwords (see raw_pixblock in src/raw.h). */
static inline uint32_t meter_pair(const volatile uint16_t *p, unsigned bits)
{
    unsigned hi = p[0], lo = p[1], shift = 16-bits;
    /* The first sample's low bits must not leak into the second lane. */
    unsigned second = ((hi << 16) | lo) >> (2*shift);
    return (hi >> shift) | ((second & ((1u << bits)-1)) << 16);
}

static inline void meter_quad(const volatile uint16_t *p, const struct meter_raster *v,
                              unsigned *r, unsigned *g1, unsigned *g2, unsigned *b)
{
    unsigned a = meter_pair(p,v->bits), z = meter_pair(p+v->pitch/2,v->bits);
    unsigned mask = (1u << v->bits)-1;
    /* Model the reduced precision in the same 14-bit domain as the bins.
     * The actual encoder's rounding at a quantization edge may differ. */
    unsigned keep = 0x3fffu << (14-v->precision);
    if (v->bits == 12)
    {
        *g1 = (a & mask)<<2; *b = ((a>>16)&mask)<<2;
        *r = (z & mask)<<2; *g2 = ((z>>16)&mask)<<2;
    }
    else
    {
        *r = (a & mask)&keep; *g1 = (a>>16)&mask&keep;
        *g2 = (z & mask)&keep; *b = (z>>16)&mask&keep;
    }
}
#endif
