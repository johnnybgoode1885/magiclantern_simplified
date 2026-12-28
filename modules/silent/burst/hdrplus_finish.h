/* The finished HDR+ / Night Sight look: a merged Bayer photo to a JPEG.
 *
 * Exposure and local contrast come from a small copy of the picture. Up to
 * three synthetic exposures of it are fused by local contrast pyramids, as in
 * HDR+, and the resulting brightness change is kept in a coarse grid over
 * position and brightness. Looking gains up by both keeps edges free of halos
 * without holding the full picture in memory.
 *
 * Then strips of rows are demosaiced, coloured, brightened, cleaned and
 * sharpened. No grain is added. Integer only. No file or camera code. */
#ifndef HDRPLUS_FINISH_H
#define HDRPLUS_FINISH_H

#include "hdrplus_burst.h"
#include "hdrplus_jpeg.h"

enum
{
    HF_ONE = 30720,         /* linear white */
    HF_SMALL = 16,          /* raw pixels per pixel of the small copy */
    HF_CELL = 8,            /* small pixels per grid cell */
    HF_DEEP = 32,           /* grid levels, half a stop each */
    HF_STRIP = 256,         /* rows per strip. The context of each is worked out twice. */
    HF_CHUNK = 256,         /* pixels across at a time, so that a few rows of them stay cached */
    HF_EDGE = 12,           /* rows of context above and below a strip */
    HF_SIDE = 8,
    HF_ROWS = HF_STRIP + 2 * HF_EDGE,
    HF_LEVELS = 7,
    HF_WHITE = 4080,        /* display white, 4 fraction bits */
};

/* Reads count rows of merged samples. Returns 0 on error or cancellation. */
typedef int (*hf_read_rows)(void *context, unsigned y, unsigned count, uint16_t *out);

struct hf_photo
{
    unsigned width, height;     /* multiples of 16, RGGB */
    unsigned black, white;      /* merged sample units */
    unsigned balance[3];        /* R, G, B gains, any common scale */
    int16_t colour[9];          /* balanced camera RGB to linear sRGB, 4096 = 1 */
    unsigned read_var;          /* one shot: sample units^2 * 16 */
    unsigned shot_gain;         /* one shot: variance per sample unit, * 4096 */
    unsigned shots;             /* average number merged */
    unsigned max_lift;          /* 1/256 stop, brightest exposure over the capture */
    unsigned quick;             /* look at every fourth row pair only, and finish at half size */
    void *context;
    hf_read_rows read;
};

struct hf_grid { int32_t gain, weight; };

struct hf_look
{
#ifdef HF_PIXEL
    const void *pixel_context;
    void *effects;
    int (*emit)(void *, unsigned, const int16_t *);
#endif
    int base, lift;             /* darkest and brightest exposure, 1/256 stop */
    uint16_t log2_table[257], exp2_table[256];
    uint16_t show[4097];        /* linear >> 3 to display, plain sRGB */
    uint32_t tone[4097];        /* the same with final contrast: value * 8 + 4 above, rise below */
    uint16_t noise[512];        /* display noise per display level, by brightness */
    uint32_t scale[3];
    unsigned gw, gh;
    struct hf_grid *grid;
    int16_t *gains;             /* finished grid */
};

/* log2(v) * 65536 for v >= 1. Slow. */
static inline int hf_log2_slow(uint32_t v)
{
    int whole = 31 - __builtin_clz(v), frac = 0;
    uint64_t m = (uint64_t)v << (30 - whole);
    for (int i = 0; i < 16; i++)
    {
        m = m * m >> 30;
        frac <<= 1;
        if (m >> 31) { m >>= 1; frac |= 1; }
    }
    return whole * 65536 + frac;
}

/* 2^(v / 65536) * 2^16, v from -16 to 15 stops. Slow. */
static inline uint32_t hf_exp2_slow(int v)
{
    static const uint32_t root[16] = {   /* 2^(2^-i) * 2^30, i = 1.. */
        1518500250, 1276901417, 1170923762, 1121280436, 1097253708, 1085434106, 1079572136, 1076653033,
        1075196435, 1074468888, 1074105294, 1073923544, 1073832680, 1073787251, 1073764537, 1073753181 };
    const int whole = v >> 16;
    uint64_t m = 1u << 30;
    for (int i = 0; i < 16; i++)
        if (v >> (15 - i) & 1)
            m = m * root[i] >> 30;
    return (uint32_t)(whole >= 14 ? m << (whole - 14) : m >> (14 - whole));
}

/* log2 * 256. v below 1 counts as 1. */
static inline int hf_log2(const struct hf_look *k, uint32_t v)
{
    if (v < 2) return 0;
    const int whole = 31 - __builtin_clz(v);
    const unsigned m = (whole > 16 ? v >> (whole - 16) : v << (16 - whole)) & 0xffff;
    const unsigned i = m >> 8, f = m & 255;
    return whole * 256 + ((k->log2_table[i] * (256 - f) + k->log2_table[i + 1] * f + 32768) >> 16);
}

/* 2^(v / 256) * 4096, for v from -8 to +8 stops. */
static inline uint32_t hf_exp2(const struct hf_look *k, int v)
{
    const uint32_t m = k->exp2_table[v & 255] + 32768u;     /* 2^frac * 32768 */
    const int whole = v >> 8;
    return whole >= 3 ? m << (whole - 3) : m >> (3 - whole);
}

/* sRGB curve: linear 0..32768 to 0..HF_WHITE. */
static inline unsigned hf_srgb(unsigned linear)
{
    if (linear >= 32768) return HF_WHITE;
    if (linear <= 103)
        return (linear * 1615u * (HF_WHITE / 16) + 128 * 1024) >> 18;     /* 12.92 */
    const uint32_t root = hf_exp2_slow((hf_log2_slow(linear) - 15 * 65536) * 5 / 12);
    const int v = (int)(((uint64_t)root * 1055 / 1000 * HF_WHITE) >> 16) - HF_WHITE * 55 / 1000;
    return v < 0 ? 0 : v > HF_WHITE ? HF_WHITE : v;
}

static inline unsigned hf_curve(const uint16_t table[4097], unsigned linear)
{
    if (linear >= HF_ONE) return HF_WHITE;
    const unsigned i = linear >> 3, f = linear & 7;
    return (table[i] * (8 - f) + table[i + 1] * f + 4) >> 3;
}

/* The same with final contrast, for linear up to HF_ONE. */
static inline int hf_tone(const uint32_t *tone, unsigned linear)
{
    const uint32_t t = tone[linear >> 3];
    return hd_mla_lo(t, linear & 7, t >> 16) >> 3;
}

/* Contrast of the finished picture, in display units: deeper shadows below a
 * fixed point, highlights as they are. */
static inline unsigned hf_contrast(unsigned v)
{
    enum { AMOUNT = 150, PIVOT = 2000 };        /* AMOUNT / 64 */
    if (v >= PIVOT) return v;
    const uint64_t d = (uint64_t)v * (HF_WHITE - v) * (PIVOT - v);
    const unsigned less = (unsigned)(d * AMOUNT / 64 / (HF_WHITE * HF_WHITE));
    return less < v ? v - less : 0;             /* the lowest 4% go to black */
}

static inline unsigned hf_isqrt(uint64_t v)
{
    uint64_t r = 0;
    for (uint64_t bit = 1ull << 40; bit; bit >>= 2)
        if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; }
        else r >>= 1;
    return (unsigned)r;
}

static inline unsigned hf_pyramid_size(unsigned w, unsigned h)
{
    unsigned n = 0;
    for (unsigned l = 0; l < HF_LEVELS; l++, w = (w + 1) / 2, h = (h + 1) / 2) n += w * h;
    return n;
}

static inline unsigned hf_strip_bytes(unsigned width)
{
    const unsigned across = width + 2 * HF_SIDE;
    /* linear, green, luma; four quarter-size planes; two chroma results */
    return across * HF_ROWS * 2 * 3 + across / 2 * (HF_ROWS / 2) * 2 * 4 + width / 2 * (HF_STRIP / 2) * 2 * 2;
}

/* One allocation serves the analysis first and the strips afterwards. */
static inline unsigned hf_work_bytes(unsigned width, unsigned height)
{
    const unsigned w = width / HF_SMALL, h = height / HF_SMALL, n = hf_pyramid_size(w, h);
    const unsigned grid = (w / HF_CELL + 2) * (h / HF_CELL + 2) * HF_DEEP;
    unsigned look = w * h * 2 + n * (2 + 2 + 4 + 4) + w * h * 2 + width * HF_SMALL * 2 + 64;
    const unsigned strip = hf_strip_bytes(width) + 64;
    if (look < strip) look = strip;
    return grid * (sizeof(struct hf_grid) + 2) + look;
}

/* Half size, 1 4 6 4 1 in both directions. */
static inline void hf_reduce(const int16_t *in, unsigned w, unsigned h, int16_t *out)
{
    static const uint8_t tap[5] = {1, 4, 6, 4, 1};
    const unsigned ow = (w + 1) / 2, oh = (h + 1) / 2;
    for (unsigned y = 0; y < oh; y++)
        for (unsigned x = 0; x < ow; x++)
        {
            int sum = 0;
            for (int j = 0; j < 5; j++)
            {
                const int v = hb_clamp((int)y * 2 + j - 2, 0, h - 1);
                int row = 0;
                for (int i = 0; i < 5; i++)
                    row += in[v * w + hb_clamp((int)x * 2 + i - 2, 0, w - 1)] * tap[i];
                sum += row * tap[j];
            }
            out[y * ow + x] = (sum + 128) >> 8;
        }
}

/* Smoothly enlarged value of a half-size level at (x, y) of the finer one. */
static inline int hf_expand(const int32_t *in, unsigned w, unsigned h, unsigned x, unsigned y)
{
    static const uint8_t tap[2][3] = {{1, 6, 1}, {0, 4, 4}};
    int sum = 0;
    for (int j = 0; j < 3; j++)
    {
        const unsigned ty = tap[y & 1][j];
        if (!ty) continue;
        const int v = hb_clamp((int)(y / 2) + j - 1, 0, h - 1);
        for (int i = 0; i < 3; i++)
            sum += in[v * w + hb_clamp((int)(x / 2) + i - 1, 0, w - 1)] * (int)(ty * tap[x & 1][i]);
    }
    return sum >= 0 ? (sum + 32) >> 6 : -((-sum + 32) >> 6);
}

static inline int hf_expand16(const int16_t *in, unsigned w, unsigned h, unsigned x, unsigned y)
{
    static const uint8_t tap[2][3] = {{1, 6, 1}, {0, 4, 4}};
    int sum = 0;
    for (int j = 0; j < 3; j++)
    {
        const unsigned ty = tap[y & 1][j];
        if (!ty) continue;
        const int v = hb_clamp((int)(y / 2) + j - 1, 0, h - 1);
        for (int i = 0; i < 3; i++)
            sum += in[v * w + hb_clamp((int)(x / 2) + i - 1, 0, w - 1)] * (int)(ty * tap[x & 1][i]);
    }
    return sum >= 0 ? (sum + 32) >> 6 : -((-sum + 32) >> 6);
}

static inline void hf_tables(struct hf_look *k, const struct hf_photo *p)
{
    for (unsigned i = 0; i < 256; i++)
    {
        k->log2_table[i] = hf_log2_slow(256 + i) - 8 * 65536;
        k->exp2_table[i] = (hf_exp2_slow(i * 256) - 65536) / 2;
    }
    k->log2_table[256] = 65535;
    for (unsigned i = 0; i <= 4096; i++)
    {
        const unsigned v = i * 8 >= HF_ONE ? 32768 : i * 8 * 16 / 15;
        k->show[i] = hf_srgb(v);
    }
    for (unsigned i = 0; i <= 4096; i++)
    {
        const int own = hf_contrast(k->show[i]), next = i < 4096 ? (int)hf_contrast(k->show[i + 1]) : own;
        k->tone[i] = (uint32_t)(own * 8 + 4) << 16 | ((next - own) & 0xffff);
    }
    unsigned low = p->balance[0];
    for (unsigned c = 1; c < 3; c++) if (p->balance[c] < low) low = p->balance[c];
    for (unsigned c = 0; c < 3; c++)
        k->scale[c] = (uint32_t)(((uint64_t)p->balance[c] * HF_ONE * 4096 / low) / (p->white - p->black));
    /* Noise over signal, times the slope of the display curve there. */
    for (unsigned i = 0; i < 512; i++)
    {
        const uint32_t linear = hf_exp2_slow(i * 8 * 256) >> 8;                     /* * 256 */
        const uint64_t signal = (uint64_t)linear * (p->white - p->black) / HF_ONE;  /* * 256 */
        const uint64_t var = ((uint64_t)p->read_var * 4096 + (signal * p->shot_gain >> 4)) /
                             (p->shots ? p->shots : 1);                             /* * 65536 */
        const uint64_t rel = (uint64_t)hf_isqrt(var) * 4096 * 115 / 256 / (signal ? signal : 1);
        k->noise[i] = rel > 4096 ? 4096 : rel;
    }
}

/* Sample to balanced linear, clipped at the first channel to saturate. */
static inline int hf_linear(const struct hf_photo *p, uint32_t scale, unsigned v)
{
    const int d = (int)v - (int)p->black;
    if (scale < 32768)
    {
        /* Always so for real white balances: no 64-bit products. */
        if (d > (int)(p->white - p->black)) return HF_ONE;
        const int t = d * (int)scale, r = (t + (t >> 31 & 4095)) >> 12;
        return r > HF_ONE ? HF_ONE : r;
    }
    const int r = d >= 0 ? (int)((uint32_t)d > p->white - p->black ? HF_ONE + 1 :
                                 (uint64_t)(uint32_t)d * scale >> 12)
                         : -(int)((uint64_t)(uint32_t)-d * scale >> 12);
    return r > HF_ONE ? HF_ONE : r < -HF_ONE ? -HF_ONE : r;
}

/* Exposure of the darkest and brightest rendition. small holds log2 * 256.
 * The limits were fitted to Google's finished pictures of 16 bursts. */
static inline void hf_expose(struct hf_look *k, const struct hf_photo *p,
                             const uint16_t *small, unsigned n)
{
    enum { TOP = 15 * 256 - 24 };               /* log2(HF_ONE) * 256 */
    uint32_t bins[256] = {0};
    for (unsigned i = 0; i < n; i++) bins[small[i] >> 4]++;
    int level[2] = {0, 0};
    const unsigned rank[2] = {n / 2, n - n / 200};
    for (unsigned r = 0; r < 2; r++)
    {
        unsigned sum = 0, i = 0;
        while (i < 255 && (sum += bins[i]) < rank[r]) i++;
        level[r] = i * 16 + 8;
    }
    int64_t mean = 0;
    for (unsigned i = 0; i < n; i++) mean += small[i];
    const int middle = ((int)(mean / n) + level[0]) / 2;
    k->base = hb_clamp(TOP - level[1] - 300, 0, p->max_lift);
    /* Dark scenes come up only part of the way, so night still looks like night. */
    const int below = TOP - middle;
    const int lift = below - 300 - (below > 1024 ? (below - 1024) / 3 : 0);
    k->lift = hb_clamp(lift, k->base, p->max_lift);
}

/* Small copy, exposure, fusion and grid. work is hf_work_bytes, 8-aligned. */
static inline int hf_analyse(struct hf_look *k, const struct hf_photo *p, void *work)
{
    const unsigned w = p->width / HF_SMALL, h = p->height / HF_SMALL, n = hf_pyramid_size(w, h);
    if ((p->width & 15) || (p->height & 15) || w < 64 || h < 64 || p->white <= p->black ||
        !p->balance[0] || !p->balance[1] || !p->balance[2])
        return 0;
    hf_tables(k, p);
    k->gw = w / HF_CELL + 2;
    k->gh = h / HF_CELL + 2;
    const unsigned cells = k->gw * k->gh * HF_DEEP;
    k->grid = work;
    k->gains = (int16_t *)(k->grid + cells);
    int32_t *sum = (int32_t *)(((uintptr_t)(k->gains + cells) + 7) & ~(uintptr_t)7);
    int32_t *weights = sum + n;
    int16_t *picture = (int16_t *)(weights + n), *mask = picture + n;
    uint16_t *small = (uint16_t *)(mask + n), *total = small + w * h, *rows = total + w * h;

    for (unsigned y = 0; y < h; y++)
    {
        const unsigned lines = p->quick ? 4 : HF_SMALL;
        if (!p->read(p->context, y * HF_SMALL + (HF_SMALL - lines) / 2, lines, rows))
            return 0;
        for (unsigned x = 0; x < w; x++)
        {
            uint32_t s[3] = {0};
            for (unsigned j = 0; j < lines; j++)
            {
                const uint16_t *r = rows + j * p->width + x * HF_SMALL;
                uint32_t even = 0, odd = 0;
                for (unsigned i = 0; i < HF_SMALL; i += 2) { even += r[i]; odd += r[i + 1]; }
                if (j & 1) { s[1] += even; s[2] += odd; } else { s[0] += even; s[1] += odd; }
            }
            const unsigned each = lines * HF_SMALL / 4;
            const int r = hf_linear(p, k->scale[0], s[0] / each), g = hf_linear(p, k->scale[1], s[1] / (2 * each));
            const int b = hf_linear(p, k->scale[2], s[2] / each);
            const int v = (r + 2 * g + b) >> 2;
            small[y * w + x] = hf_log2(k, v < 1 ? 1 : v);
        }
    }
    hf_expose(k, p, small, w * h);

    /* Exposure fusion after Mertens, brightness only: every pixel prefers the
     * exposure that puts it near mid-grey, blended band by band. */
    const unsigned count = k->lift - k->base < 64 ? 1 : k->lift - k->base < 384 ? 2 : 3;
    static const uint8_t well[17] = { 11, 23, 44, 76, 117, 165, 211, 243, 255, 242, 208, 162, 115, 73, 43, 22, 11 };
    int step[3];
    for (unsigned e = 0; e < count; e++)
        step[e] = k->base + (count > 1 ? (k->lift - k->base) * (int)e / (int)(count - 1) : 0);
    memset(sum, 0, n * 4);
    memset(weights, 0, n * 4);
    for (unsigned e = 0; e < count; e++)
    {
        for (unsigned i = 0; i < w * h; i++)
        {
            unsigned all = 0, own = 0, shown = 0;
            for (unsigned c = 0; c < count; c++)
            {
                const uint32_t v = hf_exp2(k, small[i] + step[c] - 12 * 256);
                const unsigned d = hf_curve(k->show, v);
                const unsigned a = d >> 8, f = d & 255;
                const unsigned t = 1 + ((well[a] * (256 - f) + well[a + 1 > 16 ? 16 : a + 1] * f) >> 2);
                all += t;
                if (c == e) { own = t; shown = d; }
            }
            picture[i] = shown;
            mask[i] = (own * 4096 + all / 2) / all;
        }
        unsigned lw = w, lh = h, at = 0;
        for (unsigned l = 0; l < HF_LEVELS; l++)
        {
            const unsigned nw = (lw + 1) / 2, nh = (lh + 1) / 2, next = at + lw * lh;
            if (l + 1 < HF_LEVELS)
            {
                hf_reduce(picture + at, lw, lh, picture + next);
                hf_reduce(mask + at, lw, lh, mask + next);
            }
            for (unsigned y = 0; y < lh; y++)
                for (unsigned x = 0; x < lw; x++)
                {
                    int band = picture[at + y * lw + x];
                    if (l + 1 < HF_LEVELS)
                        band -= hf_expand16(picture + next, nw, nh, x, y);
                    sum[at + y * lw + x] += band * mask[at + y * lw + x];
                }
            at = next;
            lw = nw;
            lh = nh;
        }
    }
    unsigned lw[HF_LEVELS], lh[HF_LEVELS], from[HF_LEVELS], at = 0;
    for (unsigned l = 0; l < HF_LEVELS; l++)
    {
        lw[l] = l ? (lw[l - 1] + 1) / 2 : w;
        lh[l] = l ? (lh[l - 1] + 1) / 2 : h;
        from[l] = at;
        at += lw[l] * lh[l];
    }
    for (unsigned i = 0; i < n; i++) sum[i] >>= 8;      /* display * 16 */
    for (int l = HF_LEVELS - 2; l >= 0; l--)
        for (unsigned y = 0; y < lh[l]; y++)
            for (unsigned x = 0; x < lw[l]; x++)
                sum[from[l] + y * lw[l] + x] += hf_expand(sum + from[l + 1], lw[l + 1], lh[l + 1], x, y);

    /* Brightness change per small pixel into the grid. */
    memset(k->grid, 0, cells * sizeof(*k->grid));
    int64_t level_gain[HF_DEEP] = {0};
    uint32_t level_count[HF_DEEP] = {0};
    for (unsigned y = 0; y < h; y++)
        for (unsigned x = 0; x < w; x++)
        {
            const unsigned i = y * w + x;
            const unsigned shown = hb_clamp(sum[i] >> 4, 4, HF_WHITE - 1);
            unsigned lo = 0, hi = HF_ONE / 8;       /* back to linear */
            while (lo < hi)
            {
                const unsigned mid = (lo + hi) / 2;
                if (k->show[mid] >= shown) hi = mid; else lo = mid + 1;
            }
            /* Blending beside something bright must not lift deep shadows
             * further than the brightest exposure does. */
            const int gain = hb_clamp(hf_log2(k, lo ? lo * 8 : 4) - small[i], k->base, k->lift);
            const unsigned gx = (x + HF_CELL / 2) / HF_CELL, gy = (y + HF_CELL / 2) / HF_CELL;
            unsigned gz = (small[i] + 64) >> 7;
            if (gz >= HF_DEEP) gz = HF_DEEP - 1;
            struct hf_grid *cell = k->grid + (gy * k->gw + gx) * HF_DEEP + gz;
            cell->gain += gain;
            cell->weight++;
            level_gain[gz] += gain;
            level_count[gz]++;
        }
    /* A weak whole-picture answer covers brightnesses a cell never saw. */
    int prior[HF_DEEP], known = 0;
    for (int z = 0; z < HF_DEEP; z++)
        if (level_count[z]) { known = (int)(level_gain[z] / level_count[z]); break; }
    for (int z = 0; z < HF_DEEP; z++)
        prior[z] = known = level_count[z] ? (int)(level_gain[z] / level_count[z]) : known;
    for (unsigned i = 0; i < cells; i++)
    {
        k->grid[i].gain = k->grid[i].gain * 64 + 16 * prior[i % HF_DEEP];
        k->grid[i].weight = k->grid[i].weight * 64 + 16;
    }
    /* Smooth in depth and across: 1 2 1 in place, twice across. */
    const unsigned stride[3] = {1, HF_DEEP, HF_DEEP * k->gw}, size[3] = {HF_DEEP, k->gw, k->gh};
    for (unsigned pass = 0; pass < 5; pass++)
    {
        const unsigned axis = pass ? 1 + (pass & 1) : 0;
        for (unsigned i = 0; i < cells; i++)
        {
            if (i / stride[axis] % size[axis])
                continue;
            struct hf_grid before = k->grid[i];
            for (unsigned c = 0; c < size[axis]; c++)
            {
                struct hf_grid *here = k->grid + i + c * stride[axis], own = *here;
                const struct hf_grid after = c + 1 < size[axis] ? here[stride[axis]] : own;
                here->gain = (before.gain + 2 * own.gain + after.gain) / 4;
                here->weight = (before.weight + 2 * own.weight + after.weight) / 4;
                before = own;
            }
        }
    }
    for (unsigned i = 0; i < cells; i++)
        k->gains[i] = k->grid[i].gain / k->grid[i].weight;
    return 1;
}

/* Brightness change at a raw position for a pixel of this brightness. */
static inline int hf_gain(const int16_t *cell, unsigned row, int fx, int fy, int z)
{
    if (z > (HF_DEEP - 1) * 128 - 1) z = (HF_DEEP - 1) * 128 - 1;
    const int fz = z & 127;
    cell += z >> 7;
    const int a = cell[0] * (128 - fz) + cell[1] * fz;
    const int b = cell[HF_DEEP] * (128 - fz) + cell[HF_DEEP + 1] * fz;
    cell += row;
    const int c = cell[0] * (128 - fz) + cell[1] * fz;
    const int d = cell[HF_DEEP] * (128 - fz) + cell[HF_DEEP + 1] * fz;
    const int top = (a * (128 - fx) + b * fx) >> 7, low = (c * (128 - fx) + d * fx) >> 7;
    return ((top >> 3) * (128 - fy) + (low >> 3) * fy) >> 11;
}

static inline void hf_mirror(int16_t *row, int width)
{
    for (int i = 1; i <= HF_SIDE; i++)
    {
        row[-i] = row[i];
        row[width - 1 + i] = row[width - 1 - i];
    }
}

/* Green of n red or blue pixels, two apart, and a copy of the measured green
 * beside each. */
static inline void hf_green(const int16_t *c, int across, int n, int16_t *out, int beside)
{
    int before = c[-2], l = c[-1], own = c[0];
    for (; n; n--, c += 2, out += 2)
    {
        const int r = c[1], after = c[2], u = c[-across], d = c[across];
        const int ch = 2 * own - before - after, cv = 2 * own - c[-2 * across] - c[2 * across];
        const int gh = hb_abs(l - r) + hb_abs(ch), gv = hb_abs(u - d) + hb_abs(cv);
        int g;
        if (gh * 2 < gv) g = (2 * (l + r) + ch) >> 2;
        else if (gv * 2 < gh) g = (2 * (u + d) + cv) >> 2;
        else g = (2 * (l + r + u + d) + ch + cv) >> 3;
        if ((unsigned)(g + HF_ONE) > 2 * HF_ONE) g = g < 0 ? -HF_ONE : HF_ONE;
        out[0] = g;
        out[beside] = beside < 0 ? l : r;
        before = own;
        own = after;
        l = r;
    }
}

/* Too bright for the display: fade to white at the same brightness. */
static __attribute__((noinline)) void hf_fade(uint32_t v[3], int most)
{
    const int lum = (54 * (v[0] >> 4) + 183 * (v[1] >> 4) + 19 * (v[2] >> 4)) >> 4;
    if (lum >= HF_ONE) v[0] = v[1] = v[2] = HF_ONE;
    else
    {
        const int keep = ((HF_ONE - lum) << 12) / (most - lum);
        for (int n = 0; n < 3; n++)
            v[n] = lum + (int)(((int64_t)((int)v[n] - lum) * keep) >> 12);
    }
}

/* One line of Bayer quads to display brightness, two rows from luma on, and
 * half size chroma, blue low and red high. line and green are the planes at the first quad, gain
 * its brightness change. */
static inline void hf_colour(const struct hf_look *k, const int16_t *m, int quads, int across, int half,
                             const int16_t *line, const int16_t *green, const int16_t *gain,
                             int16_t *luma, uint32_t *tint)
{
    const uint32_t m01 = hd_pack(m[0], m[1]), m34 = hd_pack(m[3], m[4]), m67 = hd_pack(m[6], m[7]);
    const uint32_t m25 = hd_pack(m[2], m[5]), m8 = (uint16_t)m[8];
    const int a = across;
#define DIFF(o) (line[o] - green[o])
#define UP(o) (3 * gain[o] + gain[(o) - half])
#define DOWN(o) (3 * gain[o] + gain[(o) + half])
    /* Red minus green left above and below, blue minus green the same. */
    int r0 = DIFF(0), r1 = DIFF(2 * a), b0 = DIFF(-a - 1), b1 = DIFF(a - 1);
    int up[3] = {UP(-1), UP(0)}, down[3] = {DOWN(-1), DOWN(0)};
    for (int n = 0; n < quads; n++)
    {
        const int r2 = DIFF(2), r3 = DIFF(2 * a + 2), b2 = DIFF(-a + 1), b3 = DIFF(a + 1);
        const int G[4] = {green[0], green[1], green[a], green[a + 1]};
        int R[4] = {line[0], G[1] + ((r0 + r2) >> 1), G[2] + ((r0 + r1) >> 1), G[3] + ((r0 + r1 + r2 + r3) >> 2)};
        int B[4] = {G[0] + ((b0 + b1 + b2 + b3) >> 2), G[1] + ((b2 + b3) >> 1), G[2] + ((b1 + b3) >> 1), line[a + 1]};
        r0 = r2; r1 = r3; b0 = b2; b1 = b3;
        up[2] = UP(1);
        down[2] = DOWN(1);
        /* Gain between quad centres. */
        const int q[4] = {(3 * up[1] + up[0]) >> 4, (3 * up[1] + up[2]) >> 4,
                          (3 * down[1] + down[0]) >> 4, (3 * down[1] + down[2]) >> 4};
        up[0] = up[1]; up[1] = up[2];
        down[0] = down[1]; down[1] = down[2];
        int sb = 0, sr = 0;
        for (int i = 0; i < 4; i++)
        {
            int red = R[i], blue = B[i];
            if ((unsigned)(red + HF_ONE) > 2 * HF_ONE) red = red < 0 ? -HF_ONE : HF_ONE;
            if ((unsigned)(blue + HF_ONE) > 2 * HF_ONE) blue = blue < 0 ? -HF_ONE : HF_ONE;
            const uint32_t rg = hd_pack(red, G[i]), boost = hf_exp2(k, q[i]) << 7;
            uint32_t v0 = hd_boost(hd_mix_lo(rg, m01, blue, m25), boost);
            uint32_t v1 = hd_boost(hd_mix_hi(rg, m34, blue, m25), boost);
            uint32_t v2 = hd_boost(hd_mix_lo(rg, m67, blue, m8), boost);
            if (__builtin_expect(v0 > HF_ONE || v1 > HF_ONE || v2 > HF_ONE, 0))
            {
                uint32_t v[3] = {v0, v1, v2};
                hf_fade(v, v0 > v1 ? v0 > v2 ? v0 : v2 : v1 > v2 ? v1 : v2);
                v0 = v[0]; v1 = v[1]; v2 = v[2];
            }
            int r = hf_tone(k->tone, v0), g = hf_tone(k->tone, v1), b = hf_tone(k->tone, v2);
#ifdef HF_PIXEL
            /* Full-size RGB, before chroma subsampling. */
            HF_PIXEL(k->pixel_context, &r, &g, &b);
#endif
            const int Y = hd_dual(29 * b + 128, hd_pack(r, g), 77 | 150 << 16) >> 8;
            luma[(i >> 1) * a + (i & 1)] = Y;
            sb += b - Y;
            sr += r - Y;
        }
#ifdef HF_PIXEL
        /* The grade already sets the saturation. */
        *tint++ = hd_pack((sb * 144) >> 10, (sr * 183) >> 10);
#else
        /* 0.564 and 0.713 over four samples, saturation 1.08 */
        *tint++ = hd_pack((sb * 156) >> 10, (sr * 197) >> 10);
#endif
        line += 2; green += 2; luma += 2; gain++;
    }
#undef DIFF
#undef UP
#undef DOWN
}

/* An 8x8 block for the JPEG. Detail below the noise fades, detail above it is
 * sharpened. */
static inline void hf_detail(const struct hf_look *k, const int16_t *luma, int across,
                             const int16_t *guide, int half, int16_t block[64])
{
    const uint32_t ones = 0x00010001;
    for (int j = 0; j < 8; j++, luma += across)
    {
        const hd_pair *c = (const hd_pair *)(const void *)luma;
        const hd_pair *u = (const hd_pair *)(const void *)(luma - across);
        const hd_pair *d = (const hd_pair *)(const void *)(luma + across);
        hd_pair *to = (hd_pair *)(void *)(block + j * 8);
        const int16_t *g = guide + (j >> 1) * half;
        /* Sums of 16 display values still fit 16 bits. */
        uint32_t before = u[-1] + 2 * c[-1] + d[-1], own = u[0] + 2 * c[0] + d[0];
        for (int i = 0; i < 4; i++)
        {
            const uint32_t after = u[i + 1] + 2 * c[i + 1] + d[i + 1], here = c[i];
            const uint32_t blur = ((before >> 16 | own << 16) + 2 * own + (own >> 16 | after << 16) +
                                   8 * ones) >> 4 & 0x0fff0fff;
            before = own;
            own = after;
            const uint32_t level = blur + 64 * ones, by = k->noise[g[i] >> 3];
            const uint32_t noise = (level & 0xffff) * by >> 12 | (level >> 16) * by >> 12 << 16;
            const uint32_t size = hd_less2(here, blur) | hd_less2(blur, here);
            uint32_t over = hd_less2(size, noise);
            over -= hd_less2(over, 320 * ones);         /* no hard rims */
            const uint32_t keep = hd_pick2(over, ones,
                hd_add2(hd_sub2(size, noise >> 1 & 0x7fff7fff), over), size >> 1 & 0x7fff7fff);
            uint32_t v = hd_pick2(here, blur, blur + keep, hd_less2(blur, keep));
            v -= hd_less2(v, HF_WHITE * ones);
            to[i] = hd_sub2(v, 2048 * ones);
        }
    }
}

/* Brightness of n Bayer quads, log2 * 256. */
static inline void hf_guide(const struct hf_look *k, const int16_t *line, int across, int n, int16_t *guide)
{
    for (; n; n--, line += 2)
    {
        const int v = (line[0] + line[1] + line[across] + line[across + 1]) >> 2;
        *guide++ = hf_log2(k, v < 1 ? 1 : v);
    }
}

/* Brightness change of quads x to end at raw row py, from the grid. guide and
 * gain are the planes at quad 0. Neighbours count only up to half a stop
 * away. */
static inline void hf_change(const struct hf_look *k, const int16_t *guide, int half, int w, int py,
                             int x, int end, int16_t *gain)
{
    const uint32_t ones = 0x00010001;
    const int16_t *cells = k->gains + (py >> 7) * k->gw * HF_DEEP;      /* 128 raw pixels apart */
    const int16_t *up = guide - half + x, *here = guide + x, *down = guide + half + x;
    int ul = up[-1], u = up[0], l = here[-1], own = here[0], dl = down[-1], d = down[0];
    for (; x < end; x++)
    {
        const int ur = *++up, r = *++here, dr = *++down;
        /* Differences from -128 to 128, all plus 128. */
        const uint32_t from = (uint32_t)(own - 128) * 0x10001u + (own < 128 ? 0x10000u : 0), most = 256 * ones;
#define NEAR(a, b) ({ uint32_t t = hd_above2(hd_sub2(hd_pack(a, b), from)); t - hd_less2(t, most); })
        const uint32_t s = NEAR(ul, ur) + NEAR(dl, dr) + 2 * (NEAR(u, d) + NEAR(l, r));
#undef NEAR
        const int sum = 16 * own + (int)(s & 0xffff) + (int)(s >> 16) - 12 * 128;
        const int px = hb_clamp(2 * x + 1, 0, w - 1);
        gain[x] = hf_gain(cells + (px >> 7) * HF_DEEP, k->gw * HF_DEEP, px & 127, py & 127, sum >> 4);
        ul = u; u = ur;
        l = own; own = r;
        dl = d; d = dr;
    }
}

/* Colour noise of n quads: average neighbours that differ by no more than
 * noise. */
static inline void hf_denoise(const struct hf_look *k, const uint32_t *tint, const int16_t *guide, int half,
                              const int16_t *luma, int n, int16_t *cb, int16_t *cr)
{
    for (; n; n--, tint++, guide++, luma += 2)
    {
        const int limit = 6 + ((k->noise[*guide >> 3] * (*luma + 128)) >> 11);
        const int b0 = (int16_t)*tint, r0 = (int16_t)(*tint >> 16);
        int b = 0, r = 0;
        if (limit <= HD_NEAR_MOST)
        {
            const uint32_t sums = hd_near_sum(tint - 4 * half - 4, 2 * half, limit);
            b = (int16_t)sums;
            r = (int16_t)(sums >> 16);
        }
        else for (int j = -4; j <= 4; j += 2)
        {
            const uint32_t *near = tint + j * half;
            for (int i = -4; i <= 4; i += 2)
            {
                const int db = (int16_t)near[i] - b0, dr = (int16_t)(near[i] >> 16) - r0;
                if ((int)hb_abs(db) <= limit && (int)hb_abs(dr) <= limit) { b += db; r += dr; }
            }
        }
        *cb++ = b0 + b / 25;
        *cr++ = r0 + r / 25;
    }
}

/* Filmlook may need neighbouring rows before it can encode a block. */
static inline int hf_emit(const struct hf_look *k, struct hj_writer *out,
                          unsigned channel, const int16_t *block)
{
#ifdef HF_PIXEL
    if (k->emit) return k->emit(k->effects, channel, block);
#else
    (void)k;
#endif
    hj_block(out, channel, block);
    return 1;
}

/* Render the photo after hf_analyse, in the same work memory. */
static inline int hf_render(const struct hf_look *k, const struct hf_photo *p,
                            struct hj_writer *out)
{
    const int w = p->width, h = p->height, across = w + 2 * HF_SIDE, half = across / 2;
    const unsigned cells = k->gw * k->gh * HF_DEEP;
    int16_t *line = k->gains + cells + HF_SIDE, *green = line + across * HF_ROWS;
    int16_t *luma = green + across * HF_ROWS;
    int16_t *guide = luma + across * HF_ROWS - HF_SIDE + HF_SIDE / 2, *gain = guide + half * (HF_ROWS / 2);
    uint32_t *tint = (uint32_t *)(void *)(gain + half * (HF_ROWS / 2));
    int16_t *cbo = (int16_t *)(tint + half * (HF_ROWS / 2) - HF_SIDE / 2), *cro = cbo + w / 2 * (HF_STRIP / 2);
#define AT(plane, y, x) (plane)[(y) * across + (x)]
#define QT(plane, y, x) (plane)[(y) * half + (x)]
    for (int top = 0; top < h; top += HF_STRIP)
    {
        /* Rows top - EDGE .. top + STRIP + EDGE. Keep the overlap. */
        int have = 0;
        if (top)
        {
            hd_copy(line - HF_SIDE, line - HF_SIDE + across * HF_STRIP, across * 2 * HF_EDGE * 2);
            have = 2 * HF_EDGE;
        }
        else have = HF_EDGE;
        for (int y = have; y < HF_ROWS; )
        {
            const int from = top - HF_EDGE + y;
            int count = HF_ROWS - y;
            if (from >= h) break;
            if (count > h - from) count = h - from;
            /* Unpack from the end of the buffer's own free rows. */
            uint16_t *raw = (uint16_t *)&AT(green, 0, -HF_SIDE);
            if (!p->read(p->context, from, count, raw))
                return 0;
            for (int j = 0; j < count; j++)
            {
                int16_t *to = &AT(line, y + j, 0);
                const uint16_t *in = raw + j * w;
                const uint32_t s0 = (from + j) & 1 ? k->scale[1] : k->scale[0];
                const uint32_t s1 = (from + j) & 1 ? k->scale[2] : k->scale[1];
                for (int x = 0; x < w; x += 2)
                {
                    to[x] = hf_linear(p, s0, in[x]);
                    to[x + 1] = hf_linear(p, s1, in[x + 1]);
                }
                hf_mirror(to, w);
            }
            y += count;
        }
        if (!top)
            for (int j = 1; j <= HF_EDGE; j++)
                memcpy(&AT(line, HF_EDGE - j, -HF_SIDE), &AT(line, HF_EDGE + j, -HF_SIDE), across * 2);
        const int end = h - top + HF_EDGE;      /* first row past the picture */
        for (int j = 0; j < HF_EDGE && end + j < HF_ROWS; j++)
            memcpy(&AT(line, end + j, -HF_SIDE), &AT(line, end - 2 - j, -HF_SIDE), across * 2);

        const int used = end + HF_EDGE < HF_ROWS ? end + HF_EDGE : HF_ROWS;
        const int rows = used - 2 * HF_EDGE;

#define CHUNKS(first, end) (int x = (first), n; n = hb_min((end) - x, HF_CHUNK / 2), n > 0; x += n)
        for CHUNKS(-2, w / 2 + 2)
            for (int y = 2; y < used - 2; y++)
            {
                const int odd = y & 1;          /* column of the first red or blue */
                hf_green(&AT(line, y, 2 * x + odd), across, n, &AT(green, y, 2 * x + odd), odd ? -1 : 1);
            }
        /* Brightness of each quad, then its change. */
        for (int y = 0; y < used / 2; y++)
            hf_guide(k, &AT(line, 2 * y, -HF_SIDE), across, half, &QT(guide, y, -HF_SIDE / 2));
        for CHUNKS(-2, w / 2 + 2)
            for (int y = 1; y < used / 2 - 1; y++)
                hf_change(k, &QT(guide, y, 0), half, w, hb_clamp(top - HF_EDGE + 2 * y + 1, 0, h - 1),
                          x, x + n, &QT(gain, y, 0));
        /* Colour. Chroma is kept at half size from here on. */
        for CHUNKS(-1, w / 2 + 1)
            for (int y = 4; y < used - 4; y += 2)
                hf_colour(k, p->colour, n, across, half, &AT(line, y, 2 * x), &AT(green, y, 2 * x),
                          &QT(gain, y / 2, x), &AT(luma, y, 2 * x), &QT(tint, y / 2, x));
        for (int y = 2; y < used / 2 - 2; y++)
        {
            uint32_t *r = &QT(tint, y, 0);
            for (int i = 2; i <= 4; i++) { r[-i] = r[i]; r[w / 2 - 1 + i] = r[w / 2 - 1 - i]; }
        }
        for CHUNKS(0, w / 2)
            for (int y = 0, q = HF_EDGE / 2; y < rows / 2; y++, q++)
                hf_denoise(k, &QT(tint, q, x), &QT(guide, q, x), half, &AT(luma, 2 * q, 2 * x), n,
                           cbo + y * (w / 2) + x, cro + y * (w / 2) + x);
#undef CHUNKS

        /* The JPEG takes squares of 16. */
        for (int my = 0; my < rows; my += 16)
            for (int mx = 0; mx < w; mx += 16)
            {
                int16_t block[64] __attribute__((aligned(4)));
                for (int n = 0; n < 4; n++)
                {
                    const int x0 = mx + (n & 1) * 8, y0 = HF_EDGE + my + (n >> 1) * 8;
                    hf_detail(k, &AT(luma, y0, x0), across, &QT(guide, y0 >> 1, x0 >> 1), half, block);
                    if (!hf_emit(k, out, 0, block)) return 0;
                }
                for (unsigned c = 1; c < 3; c++)
                {
                    const int16_t *in = (c == 1 ? cbo : cro) + my / 2 * (w / 2) + mx / 2;
                    for (int j = 0; j < 8; j++)
                        for (int i = 0; i < 8; i++)
                            block[j * 8 + i] = in[j * (w / 2) + i];
                    if (!hf_emit(k, out, c, block)) return 0;
                }
            }
        if (out->failed)
            return 0;
    }
#undef AT
#undef QT
    return 1;
}

/* The half size picture. One Bayer quad makes one pixel, so nothing has to be
 * guessed. Rows come in order, HF_BAND quads at a time. */
enum { HF_BAND = 64, HF_KEEP = 24, HF_HALF_ROWS = HF_BAND + HF_KEEP };

struct hf_half
{
    const struct hf_look *look;
    const struct hf_photo *photo;
    struct hj_writer *out;
    int done;                   /* quad rows taken in */
    int16_t *luma, *guide, *cb, *cr;
    uint32_t *tint;
    int16_t *cells;             /* the grid at one row */
};

static inline unsigned hf_half_bytes(const struct hf_look *k, unsigned width)
{
    const unsigned w = width / 2, across = w + 2 * HF_SIDE;
    return across * HF_HALF_ROWS * 2 + across / 2 * (HF_HALF_ROWS / 2) * (2 + 4) + w / 2 * (HF_BAND / 2) * 2 * 2 +
           k->gw * HF_DEEP * 2;
}

/* After hf_analyse. The finished grid stays in place, so work is behind it. */
static inline void hf_half_begin(struct hf_half *f, const struct hf_look *k, const struct hf_photo *p, struct hj_writer *out)
{
    const unsigned w = p->width / 2, across = w + 2 * HF_SIDE;
    f->look = k;
    f->photo = p;
    f->out = out;
    f->done = 0;
    f->luma = (int16_t *)(((uintptr_t)(k->gains + k->gw * k->gh * HF_DEEP) + 7) & ~(uintptr_t)7);
    f->tint = (uint32_t *)(void *)(f->luma + across * HF_HALF_ROWS);
    f->guide = (int16_t *)(f->tint + across / 2 * (HF_HALF_ROWS / 2));
    f->cb = f->guide + across / 2 * (HF_HALF_ROWS / 2);
    f->cr = f->cb + w / 2 * (HF_BAND / 2);
    f->cells = f->cr + w / 2 * (HF_BAND / 2);
}

/* hf_linear for white balances below 8, where white in every channel reaches
 * HF_ONE and higher samples need no check of their own. */
static inline int hf_level(const struct hf_photo *p, uint32_t scale, unsigned v)
{
    const int r = ((int)v - (int)p->black) * (int)scale >> 12;
    return r > HF_ONE ? HF_ONE : r;
}

/* Two rows of quads: brightness, and colour at half their size. */
static inline void hf_half_rows(const struct hf_half *f, const uint16_t *raw, int y, int16_t *luma, uint32_t *tint, int16_t *guide)
{
    const struct hf_look *k = f->look;
    const struct hf_photo *p = f->photo;
    const int w = p->width / 2, across = w + 2 * HF_SIDE;
    const int16_t *m = p->colour;
    const uint32_t m01 = hd_pack(m[0], m[1]), m34 = hd_pack(m[3], m[4]), m67 = hd_pack(m[6], m[7]);
    const uint32_t m25 = hd_pack(m[2], m[5]), m8 = (uint16_t)m[8];
    /* The grid between its two rows, once for both rows of quads. */
    const int py = 2 * y + 2, fy = py & 127;
    const int16_t *above = k->gains + (py >> 7) * k->gw * HF_DEEP, *below = above + k->gw * HF_DEEP;
    for (unsigned i = 0; i < k->gw * HF_DEEP; i++) f->cells[i] = (above[i] * (128 - fy) + below[i] * fy) >> 7;
    for (int x = 0; x < w; x += 2, luma += 2)
    {
        if (!(x & 7))
            for (int i = 0; i < 4; i++) hd_ahead(raw + i * 2 * w + 2 * x + 32);
        const int px = 2 * x + 2, fx = (px & 127) >> 1;
        const int16_t *cell = f->cells + (px >> 7) * HF_DEEP;
        uint32_t rg[4], light = 0;
        int blue[4], bright[4], sb = 0, sr = 0;
        for (int i = 0; i < 4; i++)
        {
            const uint16_t *q = raw + (i >> 1) * 4 * w + 2 * x + 2 * (i & 1);
            const int red = hf_level(p, k->scale[0], q[0]), green = hf_level(p, k->scale[1], (q[1] + q[2 * w]) >> 1);
            blue[i] = hf_level(p, k->scale[2], q[2 * w + 1]);
            rg[i] = hd_pack(red, green);
            const int v = red + 2 * green + blue[i];
            light += bright[i] = v > 0 ? v : 0;
        }
        const int level = hf_log2(k, light >> 4);
        const int z = level < (HF_DEEP - 1) * 128 ? level : (HF_DEEP - 1) * 128 - 1, fz = z & 127;
        const int16_t *c = cell + (z >> 7);
        const int near = c[0] * (128 - fz) + c[1] * fz, far = c[HF_DEEP] * (128 - fz) + c[HF_DEEP + 1] * fz;
        /* The brightness change at their mean, and for each quad by how far it
         * is from there: a slope in the logarithm is one in d / mean too. */
        const uint32_t middle = hf_exp2(k, (near * (64 - fx) + far * fx) >> 13) << 7;
        const int slope = hd_saturate(c[1] - c[0], -96, 96);
        const int over = (k->exp2_table[-level & 255] + 32768) >> 2, whole = 6 - (-level >> 8);
        for (int i = 0; i < 4; i++)
        {
            const int d = hd_saturate((bright[i] - (int)(light >> 2)) * over >> whole, -512, 511) >> 1;
            const uint32_t boost = middle + (int)(middle >> 15) * (d * slope);
            uint32_t v0 = hd_boost(hd_mix_lo(rg[i], m01, blue[i], m25), boost);
            uint32_t v1 = hd_boost(hd_mix_hi(rg[i], m34, blue[i], m25), boost);
            uint32_t v2 = hd_boost(hd_mix_lo(rg[i], m67, blue[i], m8), boost);
            if (__builtin_expect(v0 > HF_ONE || v1 > HF_ONE || v2 > HF_ONE, 0))
            {
                uint32_t t[3] = {v0, v1, v2};
                hf_fade(t, v0 > v1 ? v0 > v2 ? v0 : v2 : v1 > v2 ? v1 : v2);
                v0 = t[0]; v1 = t[1]; v2 = t[2];
            }
            const int r = hf_tone(k->tone, v0), g = hf_tone(k->tone, v1), b = hf_tone(k->tone, v2);
            const int Y = hd_dual(29 * b + 128, hd_pack(r, g), 77 | 150 << 16) >> 8;
            luma[(i >> 1) * across + (i & 1)] = Y;
            sb += b - Y;
            sr += r - Y;
        }
        *guide++ = level;
        *tint++ = hd_pack((sb * 156) >> 10, (sr * 197) >> 10);
    }
}

/* Take HF_BAND rows of quads, 2 * HF_BAND rows of merged samples. The last
 * call, past the end of the picture, has none and writes what is held back. */
static inline int hf_half_add(struct hf_half *f, const uint16_t *raw)
{
    const int w = f->photo->width / 2, across = w + 2 * HF_SIDE, half = across / 2;
#define LUMA(y) (f->luma + (y) * across + HF_SIDE)
#define TINT(y) (f->tint + (y) * half + HF_SIDE / 2)
#define GUIDE(y) (f->guide + (y) * half + HF_SIDE / 2)
    const int first = !f->done;
    if (!first)
    {
        hd_copy(LUMA(0) - HF_SIDE, LUMA(HF_BAND) - HF_SIDE, across * HF_KEEP * 2);
        hd_copy(TINT(0) - HF_SIDE / 2, TINT(HF_BAND / 2) - HF_SIDE / 2, half * (HF_KEEP / 2) * 4);
        hd_copy(GUIDE(0) - HF_SIDE / 2, GUIDE(HF_BAND / 2) - HF_SIDE / 2, half * (HF_KEEP / 2) * 2);
    }
    for (int j = 0; j < HF_BAND; j += 2)
    {
        const int y = HF_KEEP + j;
        if (raw)
        {
            hf_half_rows(f, raw + j * 4 * w, f->done + j, LUMA(y), TINT(y / 2), GUIDE(y / 2));
            for (int i = 0; i < 2; i++) hf_mirror(LUMA(y + i), w);
            uint32_t *t = TINT(y / 2);
            for (int i = 1; i <= 4; i++) { t[-i] = t[i]; t[w / 2 - 1 + i] = t[w / 2 - 1 - i]; }
        }
        else        /* below the picture: the last rows once more */
        {
            hd_copy(LUMA(y) - HF_SIDE, LUMA(HF_KEEP - 1) - HF_SIDE, across * 2);
            hd_copy(LUMA(y + 1) - HF_SIDE, LUMA(HF_KEEP - 1) - HF_SIDE, across * 2);
            hd_copy(TINT(y / 2) - HF_SIDE / 2, TINT(HF_KEEP / 2 - 1) - HF_SIDE / 2, half * 4);
            hd_copy(GUIDE(y / 2) - HF_SIDE / 2, GUIDE(HF_KEEP / 2 - 1) - HF_SIDE / 2, half * 2);
        }
    }
    if (first)
        for (int j = 0; j < HF_KEEP; j += 2)
        {
            hd_copy(LUMA(j) - HF_SIDE, LUMA(HF_KEEP) - HF_SIDE, across * 2);
            hd_copy(LUMA(j + 1) - HF_SIDE, LUMA(HF_KEEP) - HF_SIDE, across * 2);
            hd_copy(TINT(j / 2) - HF_SIDE / 2, TINT(HF_KEEP / 2) - HF_SIDE / 2, half * 4);
            hd_copy(GUIDE(j / 2) - HF_SIDE / 2, GUIDE(HF_KEEP / 2) - HF_SIDE / 2, half * 2);
        }
    /* Eight rows around each are needed, so the last 16 wait for the next call. */
    const int from = first ? HF_KEEP : 8, to = raw ? HF_BAND + 8 : HF_KEEP;
    for (int y = from; y < to; y += 2)
        hf_denoise(f->look, TINT(y / 2), GUIDE(y / 2), half, LUMA(y), w / 2,
                   f->cb + (y - from) / 2 * (w / 2), f->cr + (y - from) / 2 * (w / 2));
    for (int y = from; y < to; y += 16)
        for (int x = 0; x < w; x += 16)
        {
            int16_t block[64] __attribute__((aligned(4)));
            for (int n = 0; n < 4; n++)
            {
                const int x0 = x + (n & 1) * 8, y0 = y + (n >> 1) * 8;
                hf_detail(f->look, LUMA(y0) + x0, across, GUIDE(y0 / 2) + x0 / 2, half, block);
                hj_block(f->out, 0, block);
            }
            for (unsigned c = 1; c < 3; c++)
            {
                const int16_t *in = (c == 1 ? f->cb : f->cr) + (y - from) / 2 * (w / 2) + x / 2;
                for (int j = 0; j < 64; j++) block[j] = in[j / 8 * (w / 2) + j % 8];
                hj_block(f->out, c, block);
            }
        }
    f->done += HF_BAND;
    return !f->out->failed;
#undef LUMA
#undef TINT
#undef GUIDE
}

#endif
