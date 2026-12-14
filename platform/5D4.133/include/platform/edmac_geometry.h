#ifndef ML_5D4_EDMAC_GEOMETRY_H
#define ML_5D4_EDMAC_GEOMETRY_H
#include <edmac.h>

/* Relative address envelope of a stream of transfers, including the
 * final cursor. Repeated negative strides can reach below the origin. */
struct dma_span { int64_t low, high, step; };

static inline struct dma_span dma_append(struct dma_span a, struct dma_span b, unsigned count)
{
    if (!count) return a;
    int64_t last = (count - 1) * b.step;
    int64_t low = a.step + b.low + (last < 0 ? last : 0);
    int64_t high = a.step + b.high + (last > 0 ? last : 0);
    if (low < a.low) a.low = low;
    if (high > a.high) a.high = high;
    a.step += last + b.step;
    return a;
}

static inline struct dma_span dma_tile(unsigned width, unsigned rows_minus_one,
                                      int32_t row_skip, int32_t tile_skip)
{
    struct dma_span rows = {0, width, (int64_t)width + row_skip};
    struct dma_span last = {0, width, (int64_t)width + tile_skip};
    return dma_append(dma_append((struct dma_span){0}, rows, rows_minus_one), last, 1);
}

/* FE147894 checks flags against the channel capabilities at FEB82484.
 * FE14736C packs the eleven words with masks at FE1474FC. Keep all
 * operations in signed 64 bits, including the largest 13/12-bit repeats. */
static inline int edmac_5d4_valid(uint32_t caps, uint32_t flags, uint32_t addr,
                                  const struct edmac_info *g)
{
    if ((caps & 0x40000) || (flags & ~0x40001000u)) return 0;
    if (flags == 0x40001000 && !(caps & 0x80)) return 0;
    if (flags == 0x1000 && (caps & 0x40)) return 0;
    unsigned align = flags == 0x40001000 ? 16 : flags == 0x1000 ? 8 :
                     flags == 0x40000000 ? 4 : 2;
    if ((addr | g->xa | g->xb | g->off1a | g->off1b | g->off2a |
         g->off2b | g->off3) & (align - 1)) return 0;
    if (!g->xb || (g->xn && !g->xa) || g->xa > 0xfffe || g->xb > 0xfffe ||
        g->ya > 0x7fff || g->yb > 0x7fff || g->xn > 0x1fff || g->yn > 0xfff ||
        ((g->xn || g->yn) && !(caps & 0x100))) return 0;
    if (g->off1a + 0x40000u >= 0x80000u || g->off1b + 0x40000u >= 0x80000u)
        return 0;
    struct dma_span empty = {0};
    struct dma_span group = dma_append(empty,
        dma_tile(g->xa, g->ya, g->off1a, g->off2a), g->xn);
    group = dma_append(group, dma_tile(g->xb, g->ya, g->off1b, g->off3), 1);
    struct dma_span all = dma_append(empty, group, g->yn);
    all = dma_append(all, dma_tile(g->xa, g->yb, g->off1a, g->off2b), g->xn);
    all = dma_append(all, dma_tile(g->xb, g->yb, g->off1b, g->off3), 1);
    int64_t base = addr & 0x3fffffff;
    return addr < 0x80000000 && base + all.low >= 0x10000 &&
           base + all.high <= 0x40000000 && base + all.step >= 0x10000 &&
           base + all.step <= 0x40000000;
}
#endif
