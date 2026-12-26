/* Looks that pick pixels from single frames: time sweep, slit-scan, and the
 * median that removes passers-by. Also the graduated filter for the mean.
 * Everything moves in 2x2 blocks, so the colour pattern survives. */
#ifndef LONGEXP_LOOKS_H
#define LONGEXP_LOOKS_H
#include "merge.h"

/* Before lx_alloc: how the picture is laid out for `total` frames of w x h. */
static inline int lx_plan(struct lx_plan *p, int mode, unsigned total, unsigned w, unsigned h, unsigned dir, unsigned slit, unsigned at)
{
    const unsigned vertical = dir >> 1, span = vertical ? h & ~1u : w, most = vertical ? 1264 : LX_MAXW;
    memset(p, 0, sizeof(*p));
    p->total = total; p->dir = dir; p->w = w; p->h = h; p->step = 1; p->picks = 1;
    if (total < 2) return 0;
    if (mode == LX_CLEAR)
    {
        p->picks = total >= 9 ? 9 : (total - 1) | 1;
        return p->picks >= 3;
    }
    if (mode == LX_FLASH || mode == LX_STACK) p->picks = 2;     /* result, current frame */
    if (mode != LX_SLIT) return 1;
    /* 0: as wide as fills the frame. Always whole colour blocks. */
    slit = (slit ? slit : most / total) & ~1u;
    if (slit < 2) slit = 2;
    if (slit > span) slit = span;
    while ((total + p->step - 1) / p->step * slit > most) p->step++;
    p->slit = slit;
    p->from = (uint64_t)(span - slit) * (at > 100 ? 100 : at) / 100 & ~1u;
    *(vertical ? &p->h : &p->w) = (total + p->step - 1) / p->step * slit;
    return (vertical ? p->h : p->w) >= 64;
}

/* Which part of the picture frame f fills, in pixels along the direction. */
static inline int lx_part(const struct lx_merge *m, unsigned f, unsigned *from, unsigned *to)
{
    const struct lx_plan *p = &m->plan;
    const unsigned size = p->dir >> 1 ? p->h : p->w;
    if (f >= p->total) return 0;
    if (m->mode == LX_SLIT)
    {
        if (f % p->step) return 0;
        *from = f / p->step * p->slit; *to = *from + p->slit;
    }
    else
    {
        const unsigned pairs = (size + 1) / 2;
        *from = ((uint64_t)f * pairs + p->total - 1) / p->total * 2;
        *to = ((uint64_t)(f + 1) * pairs + p->total - 1) / p->total * 2;
    }
    if (p->dir & 1)
    {
        const unsigned even = (size + 1) & ~1u, a = *from;
        *from = even - *to; *to = even - a;
    }
    if (*to > size) *to = size;
    return *from < *to;
}

/* Frame number of the kth of `picks` frames, spread over the clip. */
static inline unsigned lx_pick(const struct lx_plan *p, unsigned k) { return (2 * k + 1) * (uint64_t)p->total / (2 * p->picks); }
static inline int lx_picked(const struct lx_plan *p, unsigned f)
{
    for (unsigned k = 0; k < p->picks; k++) if (lx_pick(p, k) == f) return k;
    return -1;
}
/* Frames that add nothing are not decoded. */
static inline int lx_wants(const struct lx_merge *m, unsigned f)
{
    unsigned a, b;
    if (m->mode == LX_SWEEP || m->mode == LX_SLIT) return lx_part(m, f, &a, &b);
    return m->mode != LX_CLEAR || lx_picked(&m->plan, f) >= 0;
}

static inline int lx_brighter(const struct lx_merge *m, const uint16_t *a, const uint16_t *a_top, const uint16_t *b, const uint16_t *b_top)
{
    unsigned tiles = 0;
    const unsigned range = 1u << m->bits;
    for (unsigned i = 0; i < LX_TILES; i++)
        if (a[i] > b[i] + b[i] / 8 + range / 50 || a_top[i] > b_top[i] + range / 4) tiles++;
    return tiles >= 3;
}

/* Row y of the picture (k 0) or of the current frame (k 1), for flash and stack. */
static inline uint16_t *lx_kept(const struct lx_merge *m, unsigned y, unsigned k) { return m->peak[y / LX_BAND] + (y % LX_BAND * 2 + k) * m->w; }

/* Brightness of the current frame against frame 0, 4096 = equal. The median over
 * the tiles ignores blur, moving subjects and burnt-out parts. 0: cannot tell. */
static inline unsigned lx_brightness(struct lx_merge *m)
{
    uint16_t r[LX_TILES];
    unsigned n = 0;
    const unsigned near = (1u << m->bits) - (1u << m->bits) / 8;
    for (unsigned i = 0; i < LX_TILES; i++)
    {
        const unsigned v = m->tile.n[i] ? m->tile.sum[i] / m->tile.n[i] : 0, top = m->tile.top[i];
        m->tile.sum[i] = m->tile.n[i] = m->tile.top[i] = 0;
        if (!m->frames) { m->tile.old[i] = v; m->tile.old_top[i] = top; }
        const unsigned old = m->tile.old[i];
        if (top > near || m->tile.old_top[i] > near || v <= m->black || old < m->black + (1u << m->bits) / 256) continue;
        const unsigned q = (v - m->black) * 4096 / (old - m->black);
        unsigned k = n++;
        while (k && r[k - 1] > q) { r[k] = r[k - 1]; k--; }
        r[k] = q > 65535 ? 65535 : q;
    }
    return n >= LX_TILES / 16 ? r[n / 2] : 0;
}

static inline void lx_brighten(const struct lx_merge *m, unsigned k, unsigned gain)
{
    const int top = (1 << m->bits) - 1, black = m->black;
    for (unsigned y = 0; y < m->h; y++)
    {
        uint16_t *p = lx_kept(m, y, k);
        for (unsigned x = 0; x < m->w; x++)
        {
            const int d = (int)p[x] - black, v = black + (d * (int)gain + (d < 0 ? -2048 : 2048)) / 4096;
            p[x] = v < 0 ? 0 : v > top ? top : v;
        }
    }
}

/* Brightened frames are noisier, and noise looks like detail. Takes the extra
 * noise off, going by the smoothest 5% of the cells. */
static inline void lx_calm(uint32_t *cell, unsigned n, unsigned gain)
{
    uint16_t bin[256] = {0};
    uint64_t all = 0;
    unsigned root = 0, k = 0, run = 0;
    for (unsigned i = 0; i < n; i++) all += cell[i];
    const unsigned mean = all / n / 64 + 1;
    for (unsigned i = 0; i < n; i++) { const unsigned b = cell[i] / mean; bin[b < 255 ? b : 255]++; }
    while (run + bin[k] < n / 20) run += bin[k++];
    while ((root + 1) * (root + 1) <= gain * 4096) root++;      /* 4096 x square root */
    const unsigned extra = (uint64_t)k * mean * (root - 4096) / root;
    for (unsigned i = 0; i < n; i++) cell[i] = cell[i] > extra ? cell[i] - extra : 0;
}

/* Focus stack: every 16x16 cell takes the frame in which its surroundings are
 * sharpest. Cells fade into each other, whole colour blocks at a time. */
static inline void lx_sharper(struct lx_merge *m)
{
    const unsigned w = m->w, h = m->h, gw = (w + LX_CELL - 1) / LX_CELL, gh = (h + LX_CELL - 1) / LX_CELL;
    uint32_t *best = m->cell, *now = best + LX_CELLS, *soft = now + LX_CELLS;
    /* The exposure may change during the pull. The brightest frame sets the
     * level: darker frames, or the picture so far, are brightened to it. */
    unsigned level = lx_brightness(m), gain = 4096;
    if (!m->frames) m->level = 4096;
    if (!m->frames || !level) level = m->level;
    if (level > m->level + m->level / 100)
    {
        const unsigned up = level * 4096ull / m->level;
        const unsigned more = up < 65536 ? up : 65536;
        lx_brighten(m, 0, more);
        for (unsigned i = 0; i < gw * gh; i++) best[i] = (uint64_t)best[i] * more / 4096;
        lx_calm(best, gw * gh, more);
        m->level = level;
    }
    else if (level < m->level - m->level / 100)
    {
        gain = m->level * 4096ull / level;
        if (gain > 65536) gain = 65536;
        lx_brighten(m, 1, gain);
    }
    memset(now, 0, gw * gh * 4);
    /* second difference between pixels of the same colour, half of the rows */
    for (unsigned y = 2; y + 2 < h; y += y % 4 == 3 ? 3 : 1)
    {
        const uint16_t *v = lx_kept(m, y, 1), *up = lx_kept(m, y - 2, 1), *down = lx_kept(m, y + 2, 1);
        for (unsigned x = 2; x + 2 < w; x++)
        {
            const int c = 2 * v[x], a = c - v[x - 2] - v[x + 2], b = c - up[x] - down[x];
            now[y / LX_CELL * gw + x / LX_CELL] += (a < 0 ? -a : a) + (b < 0 ? -b : b);
        }
    }
    for (unsigned y = 0; y < gh; y++)
        for (unsigned x = 0; x < gw; x++)
        {
            const unsigned ys[3] = {y ? y - 1 : 0, y, y + 1 < gh ? y + 1 : y}, xs[3] = {x ? x - 1 : 0, x, x + 1 < gw ? x + 1 : x};
            unsigned s = 0;
            for (unsigned k = 0; k < 9; k++) s += now[ys[k / 3] * gw + xs[k % 3]] / 9;
            soft[y * gw + x] = s;
        }
    if (gain > 4096) lx_calm(soft, gw * gh, gain);
    /* now: 1 where this frame wins. 4% more keeps noise from swapping flat areas all the time. */
    for (unsigned i = 0; i < gw * gh; i++)
    {
        now[i] = !m->frames || soft[i] > best[i] + best[i] / 25;
        if (now[i]) best[i] = soft[i];
    }
    for (unsigned y = 0; y < h; y++)
    {
        uint16_t *out = lx_kept(m, y, 0);
        const uint16_t *in = lx_kept(m, y, 1);
        if (!m->frames) { memcpy(out, in, w * 2); continue; }
        const unsigned at = (y & ~1u) + 1 + LX_CELL / 2, down = at % LX_CELL, g = at / LX_CELL;
        const uint32_t *a = now + (g ? g - 1 : 0) * gw, *b = now + (g < gh ? g : gh - 1) * gw;
        for (unsigned c = 0; c <= gw; c++)
        {
            /* from the middle of cell c - 1 to the middle of cell c */
            const unsigned l = c ? c - 1 : 0, r = c < gw ? c : gw - 1;
            const unsigned left = a[l] * (LX_CELL - down) + b[l] * down, right = a[r] * (LX_CELL - down) + b[r] * down;
            if (!left && !right) continue;
            const unsigned from = c ? c * LX_CELL - LX_CELL / 2 : 0, to = c * LX_CELL + LX_CELL / 2 < w ? c * LX_CELL + LX_CELL / 2 : w;
            for (unsigned x = from; x < to; x++)
            {
                const unsigned across = ((x & ~1u) + 1 + LX_CELL / 2) % LX_CELL, part = left * (LX_CELL - across) + right * across;
                out[x] = (out[x] * (256 - part) + in[x] * part + 128) >> 8;
            }
        }
    }
}

/* End of a frame. Flash: keep the frame if at least 3 of 192 tiles jumped up. */
static inline void lx_frame_done(struct lx_merge *m)
{
    if (m->mode == LX_STACK) lx_sharper(m);
    if (m->mode != LX_FLASH) return;
    uint16_t now[LX_TILES];
    for (unsigned i = 0; i < LX_TILES; i++) now[i] = m->tile.n[i] ? m->tile.sum[i] / m->tile.n[i] : 0;
    const int first = !m->frames, flash = !first && lx_brighter(m, now, m->tile.top, m->tile.old, m->tile.old_top);
    /* Frame 0 is the background. If it was lit itself, it is kept as well. */
    if (first || flash)
        for (unsigned y = 0; y < m->h; y++)
        {
            uint16_t *out = lx_kept(m, y, 0), *in = lx_kept(m, y, 1);
            for (unsigned x = 0; x < m->w; x++) if (in[x] > out[x]) out[x] = in[x];
        }
    m->tile.found += flash || (m->frames == 1 && lx_brighter(m, m->tile.old, m->tile.old_top, now, m->tile.top));
    if (!flash) { memcpy(m->tile.old, now, sizeof(now)); memcpy(m->tile.old_top, m->tile.top, sizeof(m->tile.top)); }
    memset(m->tile.sum, 0, sizeof(m->tile.sum)); memset(m->tile.n, 0, sizeof(m->tile.n)); memset(m->tile.top, 0, sizeof(m->tile.top));
}

/* One source row of frame m->frames into the picture. */
static inline void lx_place(struct lx_merge *m, unsigned y, const uint16_t *row)
{
    const struct lx_plan *p = &m->plan;
    unsigned from, to;
    if (m->mode == LX_CLEAR)
    {
        const int k = lx_picked(p, m->frames);
        if (k >= 0) memcpy(m->peak[y / LX_BAND] + (y % LX_BAND * p->picks + k) * m->w, row, m->w * 2);
        return;
    }
    if (m->mode == LX_FLASH || m->mode == LX_STACK)
    {
        memcpy(lx_kept(m, y, 1), row, m->w * 2);
        if (y % 4) return;
        const unsigned t = y * 12 / m->h * 16;
        for (unsigned i = 0; i < 16; i++)
            for (unsigned x = (m->w * i / 16 + 7) & ~7u; x < m->w * (i + 1) / 16; x += 8)
            {
                /* both sites of the pair, one of them is green */
                const unsigned v = row[x] > row[x + 1] ? row[x] : row[x + 1];
                m->tile.sum[t + i] += v; m->tile.n[t + i]++;
                if (v > m->tile.top[t + i]) m->tile.top[t + i] = v;
            }
        return;
    }
    if (!lx_part(m, m->frames, &from, &to)) return;
    unsigned oy = y, sx = from;
    if (p->dir >> 1)
    {
        const unsigned sy = m->mode == LX_SLIT ? p->from : from;
        if (y < sy || y - sy >= to - from) return;
        oy = from + y - sy;
        memcpy(m->peak[oy / LX_BAND] + oy % LX_BAND * p->w, row, p->w * 2);
        return;
    }
    if (m->mode == LX_SLIT) sx = p->from;
    memcpy(m->peak[oy / LX_BAND] + oy % LX_BAND * p->w + from, row + sx, (to - from) * 2);
}

static inline void lx_placed_row(const struct lx_merge *m, unsigned y, uint16_t *out)
{
    const struct lx_plan *p = &m->plan;
    const unsigned shift = 16 - m->bits, n = p->picks;
    const uint16_t *in = m->peak[y / LX_BAND] + y % LX_BAND * n * p->w;
    if (m->mode != LX_CLEAR)
    {
        for (unsigned x = 0; x < p->w; x++) out[x] = in[x] << shift;
        return;
    }
    for (unsigned x = 0; x < p->w; x++)
    {
        uint16_t v[9] = {0};
        for (unsigned k = 0; k < n; k++)
        {
            const uint16_t s = in[k * p->w + x];
            unsigned i = k;
            while (i && v[i - 1] > s) { v[i] = v[i - 1]; i--; }
            v[i] = s;
        }
        out[x] = v[n / 2] << shift;
    }
}

/* Two exposures on one frame, black level counted once. Lighten picks whole colour blocks. */
static inline void lx_blend(int how, unsigned black, unsigned w, uint16_t *const a[2], uint16_t *const b[2])
{
    for (unsigned x = 0; x + 1 < w; x += 2)
    {
        uint16_t *p[4] = { a[0] + x, a[0] + x + 1, a[1] ? a[1] + x : 0, a[1] ? a[1] + x + 1 : 0 };
        const uint16_t *q[4] = { b[0] + x, b[0] + x + 1, b[1] ? b[1] + x : 0, b[1] ? b[1] + x + 1 : 0 };
        int more = 0;
        for (unsigned k = 0; k < 4; k++) if (p[k]) more += (int)*q[k] - (int)*p[k];
        for (unsigned k = 0; k < 4; k++)
        {
            if (!p[k]) continue;
            int v = how == LX_ADD ? (int)*p[k] + *q[k] - (int)black : how == LX_AVERAGE ? (*p[k] + *q[k] + 1) / 2 : more > 0 ? *q[k] : *p[k];
            *p[k] = v < 0 ? 0 : v > 65535 ? 65535 : v;
        }
    }
}

/* Graduated filter: darkens rows above the horizon by up to `stops`.
 * The DNG asks the converter for the same amount of brightness back, so the
 * sky looks as recorded and the ground is lifted. */
struct lx_grad { unsigned stops, horizon, soft, black, white, neutral[3], green; };

static inline unsigned lx_gain(const struct lx_grad *g, unsigned y, unsigned h)     /* 65536 = unchanged */
{
    static const uint16_t part[17] = {65535,62757,60097,57549,55109,52773,50535,48393,46341,44376,42495,40693,38968,37316,35734,34219,32768};
    const int half = h * (g->soft ? 30 : 6) / 200 + 1, d = (int)y - (int)(h * g->horizon / 100);
    if (d >= half) return 65536;
    /* smoothstep from 0 at the lower edge to 1 at the upper edge, in 1/4096 */
    const unsigned t = d <= -half ? 4096 : (unsigned)(half - d) * 2048 / half;
    const unsigned s = (uint64_t)t * t * (3 * 4096 - 2 * t) >> 24;
    const unsigned e = s * g->stops, whole = e >> 12, f = e & 4095, i = f >> 8, r = f & 255;
    if (!e) return 65536;
    return (part[i] - ((part[i] - part[i < 16 ? i + 1 : 16]) * r >> 8)) >> whole;
}

static inline void lx_grade(const struct lx_grad *g, unsigned y, unsigned w, unsigned h, uint16_t *top, uint16_t *bottom)
{
    const unsigned gain = lx_gain(g, y, h), range = g->white - g->black, near = range - range / 20;
    if (gain == 65536) return;
    for (unsigned x = 0; x + 1 < w; x += 2)
    {
        uint16_t *q[4] = { top + x, top + x + 1, bottom ? bottom + x : 0, bottom ? bottom + x + 1 : 0 };
        unsigned peak = 0;
        for (unsigned k = 0; k < 4; k++) if (q[k] && *q[k] > g->black + peak) peak = *q[k] - g->black;
        /* Burnt-out blocks would turn pink once darkened: fade them to neutral. */
        const unsigned burnt = peak <= near ? 0 : peak >= range ? 256 : (peak - near) * 256 / (range - near);
        for (unsigned k = 0; k < 4; k++)
        {
            if (!q[k]) continue;
            const int is_green = (k == 0 || k == 3) == !!g->green;
            const unsigned c = is_green ? 1 : (k < 2) == (g->green == 1) ? 2 : 0;
            int v = (int)*q[k] - (int)g->black;
            if (burnt) v += ((int)((uint64_t)range * g->neutral[c] >> 16) - v) * (int)burnt / 256;
            v = (int)g->black + (int)(((int64_t)v * gain + 32768) >> 16);
            *q[k] = v < 0 ? 0 : v;
        }
    }
}
#endif
