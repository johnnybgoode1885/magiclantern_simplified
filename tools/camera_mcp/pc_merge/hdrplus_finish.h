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
    HF_STRIP = 64,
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
    void *context;
    hf_read_rows read;
};

struct hf_grid { int32_t gain, weight; };

struct hf_look
{
    int base, lift;             /* darkest and brightest exposure, 1/256 stop */
    uint16_t log2_table[257], exp2_table[256];
    uint16_t show[4097];        /* linear >> 3 to display, plain sRGB */
    uint16_t tone[4097];        /* the same with final contrast */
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
        k->tone[i] = hf_contrast(k->show[i]);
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
        if (!p->read(p->context, y * HF_SMALL, HF_SMALL, rows))
            return 0;
        for (unsigned x = 0; x < w; x++)
        {
            uint32_t s[3] = {0};
            for (unsigned j = 0; j < HF_SMALL; j++)
            {
                const uint16_t *r = rows + j * p->width + x * HF_SMALL;
                uint32_t even = 0, odd = 0;
                for (unsigned i = 0; i < HF_SMALL; i += 2) { even += r[i]; odd += r[i + 1]; }
                if (j & 1) { s[1] += even; s[2] += odd; } else { s[0] += even; s[1] += odd; }
            }
            const int r = hf_linear(p, k->scale[0], s[0] / 64), g = hf_linear(p, k->scale[1], s[1] / 128);
            const int b = hf_linear(p, k->scale[2], s[2] / 64);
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

/* Render the photo after hf_analyse, in the same work memory. */
static inline int hf_render(const struct hf_look *k, const struct hf_photo *p,
                            struct hj_writer *out)
{
    const int w = p->width, h = p->height, across = w + 2 * HF_SIDE, half = across / 2;
    const unsigned cells = k->gw * k->gh * HF_DEEP;
    int16_t *line = k->gains + cells + HF_SIDE, *green = line + across * HF_ROWS;
    int16_t *luma = green + across * HF_ROWS;
    int16_t *guide = luma + across * HF_ROWS - HF_SIDE + HF_SIDE / 2, *gain = guide + half * (HF_ROWS / 2);
    int16_t *cb = gain + half * (HF_ROWS / 2), *cr = cb + half * (HF_ROWS / 2);
    int16_t *cbo = cr + half * (HF_ROWS / 2) - HF_SIDE / 2, *cro = cbo + w / 2 * (HF_STRIP / 2);
    const int16_t *m = p->colour;
#define AT(plane, y, x) (plane)[(y) * across + (x)]
#define QT(plane, y, x) (plane)[(y) * half + (x)]
    for (int top = 0; top < h; top += HF_STRIP)
    {
        /* Rows top - EDGE .. top + STRIP + EDGE. Keep the overlap. */
        int have = 0;
        if (top)
        {
            memmove(line - HF_SIDE, line - HF_SIDE + across * HF_STRIP, across * 2 * HF_EDGE * 2);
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

        /* Green along the smoother direction, corrected by the local colour. */
        for (int y = 2; y < HF_ROWS - 2; y++)
        {
            const int first = y & 1;            /* column of the first red or blue */
            for (int x = -4; x < w + 4; x += 2)
            {
                const int16_t *c = &AT(line, y, x + first);
                AT(green, y, x + 1 - first) = AT(line, y, x + 1 - first);
                const int l = c[-1], r = c[1], u = c[-across], d = c[across];
                const int ch = 2 * c[0] - c[-2] - c[2], cv = 2 * c[0] - c[-2 * across] - c[2 * across];
                const int gh = hb_abs(l - r) + hb_abs(ch), gv = hb_abs(u - d) + hb_abs(cv);
                int g;
                if (gh * 2 < gv) g = (2 * (l + r) + ch) >> 2;
                else if (gv * 2 < gh) g = (2 * (u + d) + cv) >> 2;
                else g = (2 * (l + r + u + d) + ch + cv) >> 3;
                AT(green, y, x + first) = hb_clamp(g, -HF_ONE, HF_ONE);
            }
        }

        /* Brightness of each Bayer quad, then its change from the grid. */
        for (int y = 0; y < HF_ROWS / 2; y++)
            for (int x = -HF_SIDE / 2; x < (w + HF_SIDE) / 2; x++)
            {
                const int16_t *c = &AT(line, 2 * y, 2 * x);
                const int v = (c[0] + c[1] + c[across] + c[across + 1]) >> 2;
                QT(guide, y, x) = hf_log2(k, v < 1 ? 1 : v);
            }
        for (int y = 1; y < HF_ROWS / 2 - 1; y++)
        {
            const int py = hb_clamp(top - HF_EDGE + 2 * y + 1, 0, h - 1);
            const int gy = py >> 7, fy = py & 127;      /* cells sit 128 raw pixels apart */
            for (int x = -2; x < w / 2 + 2; x++)
            {
                const int px = hb_clamp(2 * x + 1, 0, w - 1), gx = px >> 7, fx = px & 127;
                const int own = QT(guide, y, x);
                int sum = 4 * own;
                /* Neighbours count only up to half a stop away. */
#define NEAR(j, i, t) sum += (t) * (own + hb_clamp(QT(guide, y + (j), x + (i)) - own, -128, 128))
                NEAR(-1, 0, 2); NEAR(1, 0, 2); NEAR(0, -1, 2); NEAR(0, 1, 2);
                NEAR(-1, -1, 1); NEAR(-1, 1, 1); NEAR(1, -1, 1); NEAR(1, 1, 1);
#undef NEAR
                QT(gain, y, x) = hf_gain(k->gains + (gy * k->gw + gx) * HF_DEEP, k->gw * HF_DEEP,
                                         fx, fy, sum >> 4);
            }
        }

        /* Colour. Chroma is kept at half size from here on. */
        for (int y = 4; y < HF_ROWS - 4; y += 2)
            for (int x = -2; x < w + 2; x += 2)
            {
                const int q0 = QT(gain, y / 2, x / 2);
                int sb = 0, sr = 0;
                for (int j = 0; j < 2; j++)
                    for (int i = 0; i < 2; i++)
                    {
                        const int16_t *c = &AT(line, y + j, x + i), *g = &AT(green, y + j, x + i);
                        const int G = *g;
                        int R, B;
#define DIFF(o) (c[o] - g[o])
                        if (i == j)
                        {
                            const int far = (DIFF(-across - 1) + DIFF(-across + 1) +
                                             DIFF(across - 1) + DIFF(across + 1)) >> 2;
                            R = i ? G + far : c[0];
                            B = i ? c[0] : G + far;
                        }
                        else
                        {
                            const int level = (DIFF(-1) + DIFF(1)) >> 1, plumb = (DIFF(-across) + DIFF(across)) >> 1;
                            R = G + (j ? plumb : level);
                            B = G + (j ? level : plumb);
                        }
#undef DIFF
                        R = hb_clamp(R, -HF_ONE, HF_ONE);
                        B = hb_clamp(B, -HF_ONE, HF_ONE);
                        /* Gain between quad centres. */
                        const int side = i ? 1 : -1, down = j ? 1 : -1;
                        const int q = (9 * q0 + 3 * QT(gain, y / 2, x / 2 + side) +
                                       3 * QT(gain, y / 2 + down, x / 2) +
                                       QT(gain, y / 2 + down, x / 2 + side)) >> 4;
                        const int boost = hf_exp2(k, q);
                        int v[3];
                        for (int n = 0; n < 3; n++)
                        {
                            const int t = (m[3 * n] * R + m[3 * n + 1] * G + m[3 * n + 2] * B) >> 12;
                            v[n] = t <= 0 ? 0 : (int)(((uint64_t)(uint32_t)t * (uint32_t)boost) >> 12);
                        }
                        int most = v[0] > v[1] ? v[0] : v[1];
                        if (v[2] > most) most = v[2];
                        if (most > HF_ONE)
                        {
                            /* Fade to white at the same brightness. */
                            const int lum = (54 * (v[0] >> 4) + 183 * (v[1] >> 4) + 19 * (v[2] >> 4)) >> 4;
                            if (lum >= HF_ONE) v[0] = v[1] = v[2] = HF_ONE;
                            else
                            {
                                const int keep = ((HF_ONE - lum) << 12) / (most - lum);
                                for (int n = 0; n < 3; n++)
                                    v[n] = lum + (int)(((int64_t)(v[n] - lum) * keep) >> 12);
                            }
                        }
                        const int r = hf_curve(k->tone, v[0]), gg = hf_curve(k->tone, v[1]);
                        const int b = hf_curve(k->tone, v[2]);
                        const int Y = (77 * r + 150 * gg + 29 * b + 128) >> 8;
                        AT(luma, y + j, x + i) = Y;
                        sb += b - Y;
                        sr += r - Y;
                    }
                /* 0.564 and 0.713 over four samples, saturation 1.08 */
                QT(cb, y / 2, x / 2) = (sb * 156) >> 10;
                QT(cr, y / 2, x / 2) = (sr * 197) >> 10;
            }
        for (int y = 2; y < HF_ROWS / 2 - 2; y++)
            for (int c = 0; c < 2; c++)
            {
                int16_t *r = c ? &QT(cr, y, 0) : &QT(cb, y, 0);
                for (int i = 2; i <= 4; i++) { r[-i] = r[i]; r[w / 2 - 1 + i] = r[w / 2 - 1 - i]; }
            }

        /* Colour noise: average neighbours that differ by no more than noise. */
        for (int y = 0; y < HF_STRIP / 2; y++)
            for (int x = 0; x < w / 2; x++)
            {
                const int qy = y + HF_EDGE / 2;
                const int level = AT(luma, 2 * qy, 2 * x) + 128;
                const int limit = 6 + ((k->noise[QT(guide, qy, x) >> 3] * level) >> 11);
                const int b0 = QT(cb, qy, x), r0 = QT(cr, qy, x);
                int b = 0, r = 0;
                for (int j = -4; j <= 4; j += 2)
                {
                    const int16_t *pb = &QT(cb, qy + j, x), *pr = &QT(cr, qy + j, x);
                    for (int i = -4; i <= 4; i += 2)
                    {
                        const int db = pb[i] - b0, dr = pr[i] - r0;
                        if ((int)hb_abs(db) <= limit && (int)hb_abs(dr) <= limit) { b += db; r += dr; }
                    }
                }
                cbo[y * (w / 2) + x] = b0 + b / 25;
                cro[y * (w / 2) + x] = r0 + r / 25;
            }

        /* Detail below the noise fades, detail above it is sharpened. */
        const int rows = h - top < HF_STRIP ? h - top : HF_STRIP;
        for (int my = 0; my < rows; my += 16)
            for (int mx = 0; mx < w; mx += 16)
            {
                int block[64];
                for (int n = 0; n < 4; n++)
                {
                    const int x0 = mx + (n & 1) * 8, y0 = HF_EDGE + my + (n >> 1) * 8;
                    for (int j = 0; j < 8; j++)
                        for (int i = 0; i < 8; i++)
                        {
                            const int16_t *c = &AT(luma, y0 + j, x0 + i);
                            const int blur = (4 * c[0] + 2 * (c[-1] + c[1] + c[-across] + c[across]) +
                                              c[-across - 1] + c[-across + 1] + c[across - 1] + c[across + 1] + 8) >> 4;
                            const int d = c[0] - blur, a = hb_abs(d);
                            const int noise = (k->noise[QT(guide, (y0 + j) >> 1, (x0 + i) >> 1) >> 3] *
                                               (blur + 64)) >> 12;
                            int over = a - noise;
                            int keep;
                            if (over <= 0) keep = a >> 1;
                            else
                            {
                                if (over > 320) over = 320;     /* no hard rims */
                                keep = a - (noise >> 1) + over;
                            }
                            block[j * 8 + i] = hb_clamp(blur + (d < 0 ? -keep : keep), 0, HF_WHITE) - 2048;
                        }
                    hj_block(out, 0, block);
                }
                for (unsigned c = 1; c < 3; c++)
                {
                    const int16_t *in = (c == 1 ? cbo : cro) + my / 2 * (w / 2) + mx / 2;
                    for (int j = 0; j < 8; j++)
                        for (int i = 0; i < 8; i++)
                            block[j * 8 + i] = in[j * (w / 2) + i];
                    hj_block(out, c, block);
                }
            }
        if (out->failed)
            return 0;
    }
#undef AT
#undef QT
    return 1;
}

#endif
