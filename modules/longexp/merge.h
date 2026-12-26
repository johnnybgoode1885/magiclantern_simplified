/* Temporal mean and light trails over many Bayer frames.
 * Rows are kept in small bands, so no large contiguous block is needed. */
#ifndef LONGEXP_MERGE_H
#define LONGEXP_MERGE_H
#include <stdint.h>
#include <string.h>

enum { LX_SMOOTH, LX_TRAILS, LX_GRAD, LX_SWEEP, LX_SLIT, LX_CLEAR, LX_FLASH, LX_DOUBLE, LX_STACK };
enum { LX_ADD, LX_AVERAGE, LX_LIGHTEN };
enum { LX_TILES = 16 * 12 };
enum { LX_BAND = 32, LX_BANDS = 40, LX_MAXW = 2248, LX_LEVELS = 32, LX_DIFFS = 512, LX_MAXFRAMES = 200000,
       LX_CELL = 16, LX_CELLS = (LX_MAXW / 16 + 1) * (LX_BAND * LX_BANDS / 16) };

/* Picture layout, see looks.h. w and h are the picture's, picks the frames kept per pixel. */
struct lx_plan { unsigned total, w, h, dir, slit, step, from, picks; };

struct lx_merge
{
    struct lx_plan plan;
    int mode;
    /* flash: green mean and maximum of every tile, now and before */
    struct { uint32_t sum[LX_TILES], n[LX_TILES]; uint16_t top[LX_TILES], old[LX_TILES], old_top[LX_TILES]; unsigned found; } tile;
    unsigned w, h, bits, frames, noise_frames;
    unsigned noise[LX_LEVELS];          /* 16 x sigma, in clip units, by signal level */
    uint32_t *sum[LX_BANDS];
    uint16_t *peak[LX_BANDS];           /* trails: brightest value. sweep, slit, clear: the picked pixels */
    uint32_t *cell;                     /* focus stack: LX_CELLS each of best, current and smoothed sharpness */
    unsigned black, level;              /* focus stack: black level, brightness of the picture so far (4096 = frame 0) */
    uint16_t *hist;                     /* LX_LEVELS x LX_DIFFS, frame-to-frame differences */
};

static inline unsigned lx_level(const struct lx_merge *m, unsigned v)
{
    return v >> (m->bits - 5);
}

/* 16383 x 200000 < 2^32, so the sums cannot wrap. */
static inline int lx_row(struct lx_merge *m, unsigned y, const uint16_t *row)
{
    const unsigned band = y / LX_BAND, at = (y % LX_BAND) * m->w;
    uint32_t *sum = m->sum[band] + at;
    if (m->mode != LX_TRAILS)
    {
        for (unsigned x = 0; x < m->w; x++) sum[x] += row[x];
        return 1;
    }
    uint16_t *peak = m->peak[band] + at;
    if (m->frames == 1)     /* second frame: the peak still holds the first one */
        for (unsigned x = 0; x < m->w; x++)
        {
            unsigned d = row[x] > peak[x] ? row[x] - peak[x] : peak[x] - row[x];
            uint16_t *n = m->hist + lx_level(m, peak[x]) * LX_DIFFS + (d < LX_DIFFS ? d : LX_DIFFS - 1);
            if (*n != 65535) ++*n;
        }
    for (unsigned x = 0; x < m->w; x++)
    {
        sum[x] += row[x];
        if (row[x] > peak[x]) peak[x] = row[x];
    }
    return 1;
}

/* Noise from the median difference of two frames. A moving subject changes
 * few pixels of a level, so it does not move the median much. */
static inline void lx_noise(struct lx_merge *m)
{
    unsigned last = 0;
    for (unsigned l = 0; l < LX_LEVELS; l++)
    {
        const uint16_t *h = m->hist + l * LX_DIFFS;
        unsigned total = 0, run = 0, d = 0;
        for (unsigned i = 0; i < LX_DIFFS; i++) total += h[i];
        if (total >= 500)
        {
            while (run + h[d] < total / 2) run += h[d++];
            /* position inside the bin, then sigma = median / 0.954 */
            unsigned part = h[d] ? (total / 2 - run) * 16 / h[d] : 0;
            unsigned s = (d ? d * 16 - 8 + part : part / 2) * 100 / 95;
            last = s > 8 ? s : 8;
        }
        m->noise[l] = last;
    }
    /* Levels darker than the first measured one use that one. */
    for (unsigned l = LX_LEVELS - 1; l-- > 0;)
        if (!m->noise[l]) m->noise[l] = m->noise[l + 1];
}

/* Two finished rows, 16 bit. A quad switches to its peak as one piece, so
 * trails keep their colour. Peaks that noise alone explains stay out. */
static inline void lx_pair(const struct lx_merge *m, unsigned y, uint16_t *top, uint16_t *bottom)
{
    const unsigned shift = 16 - m->bits, rows = y + 1 < m->h ? 2 : 1;
    uint16_t *out[2] = {top, bottom};
    for (unsigned r = 0; r < rows; r++)
    {
        const uint32_t *sum = m->sum[(y + r) / LX_BAND] + ((y + r) % LX_BAND) * m->w;
        for (unsigned x = 0; x < m->w; x++)
            out[r][x] = (((uint64_t)sum[x] << shift) + m->frames / 2) / m->frames;
    }
    if (m->mode != LX_TRAILS) return;
    for (unsigned x = 0; x + 1 < m->w; x += 2)
    {
        unsigned best = 0;      /* 1/16 sigma above the mean */
        for (unsigned k = 0; k < rows * 2; k++)
        {
            const unsigned yy = y + k / 2, xx = x + (k & 1), mean = out[k / 2][xx] >> shift;
            const unsigned p = m->peak[yy / LX_BAND][(yy % LX_BAND) * m->w + xx];
            const unsigned s = m->noise[lx_level(m, mean)];
            const unsigned d = p > mean ? (p - mean) * 256 / (s ? s : 1) : 0;
            if (d > best) best = d;
        }
        /* Highest of a few thousand noisy samples is about 4 sigma. */
        const unsigned lo = 6 * 16, hi = 10 * 16;
        if (best <= lo) continue;
        const unsigned weight = best >= hi ? 256 : (best - lo) * 256 / (hi - lo);
        for (unsigned k = 0; k < rows * 2; k++)
        {
            const unsigned yy = y + k / 2, xx = x + (k & 1), mean = out[k / 2][xx];
            const unsigned p = (unsigned)m->peak[yy / LX_BAND][(yy % LX_BAND) * m->w + xx] << shift;
            if (p > mean) out[k / 2][xx] = mean + (p - mean) * weight / 256;
        }
    }
}

static inline void lx_free(struct lx_merge *m, void (*drop)(void *))
{
    for (unsigned i = 0; i < LX_BANDS; i++)
    {
        if (m->sum[i]) drop(m->sum[i]);
        if (m->peak[i]) drop(m->peak[i]);
    }
    if (m->hist) drop(m->hist);
    if (m->cell) drop(m->cell);
    memset(m, 0, sizeof(*m));
}

/* plan is needed for all looks that pick pixels. */
static inline int lx_alloc(struct lx_merge *m, int mode, unsigned w, unsigned h, unsigned bits, const struct lx_plan *plan,
                           void *(*take)(unsigned), void (*drop)(void *))
{
    const int sums = mode <= LX_GRAD || mode == LX_DOUBLE;
    memset(m, 0, sizeof(*m));
    if (!w || (w & 1) || w > LX_MAXW || !h || h > LX_BAND * LX_BANDS || bits < 10 || bits > 14 || (!sums && !plan)) return 0;
    if (plan) m->plan = *plan;
    m->mode = mode; m->w = w; m->h = h; m->bits = bits;
    const unsigned rows = sums ? h : m->plan.h;
    const unsigned n = w * LX_BAND, picked = sums ? n : m->plan.w * LX_BAND * m->plan.picks;
    if (rows > LX_BAND * LX_BANDS) return 0;
    for (unsigned i = 0; i * LX_BAND < rows; i++)
    {
        if (sums)
        {
            if (!(m->sum[i] = take(n * 4))) goto fail;
            memset(m->sum[i], 0, n * 4);
        }
        if (sums && mode != LX_TRAILS) continue;
        if (!(m->peak[i] = take(picked * 2))) goto fail;
        memset(m->peak[i], 0, picked * 2);
    }
    if (mode == LX_TRAILS)
    {
        if (!(m->hist = take(LX_LEVELS * LX_DIFFS * 2))) goto fail;
        memset(m->hist, 0, LX_LEVELS * LX_DIFFS * 2);
    }
    if (mode == LX_STACK)
    {
        if (!(m->cell = take(LX_CELLS * 12))) goto fail;
        memset(m->cell, 0, LX_CELLS * 12);
    }
    return 1;
fail:
    lx_free(m, drop);
    return 0;
}
#endif
