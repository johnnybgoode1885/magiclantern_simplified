/* Handheld burst merge for full-size Bayer frames (HDR+ and Night Sight).
 *
 * Equal-exposure frames are aligned to one reference in 64-pixel tiles and
 * averaged where they agree with it to within sensor noise. Everything that
 * disagrees keeps the reference, so moving subjects stay single-exposure.
 *
 * Integer only and streaming. The caller supplies row access to decoded
 * frames and two work buffers. No file, camera or menu code in here. */
#ifndef HDRPLUS_BURST_H
#define HDRPLUS_BURST_H

#include <stdint.h>
#include <string.h>

enum
{
    HB_MAX_FRAMES = 100,    /* the sums below have room for 254 */
    HB_TILE = 64,           /* merge tile, raw pixels; tiles overlap by half */
    HB_STEP = 32,
    HB_CELL = 8,            /* motion is judged per cell */
    HB_CELLS = HB_TILE / HB_CELL,
    HB_THUMB = 8,           /* raw pixels per thumbnail pixel */
    HB_REACH = 48,          /* local motion allowed around the global shift */
    HB_ROWS = HB_TILE + 2 * HB_REACH,
    HB_OUT_SHIFT = 2,       /* output has two extra bits for the average */
};

/* Reads count rows of width samples starting at row y. Returns 0 on error. */
typedef int (*hb_read_rows)(void *context, unsigned frame, unsigned y,
                            unsigned count, uint16_t *out);
typedef int (*hb_write_rows)(void *context, unsigned y, unsigned count,
                             const uint16_t *rows);

struct hb_frame
{
    uint16_t *thumb;        /* (width / 8) * (height / 8) samples */
    uint32_t sharpness;
    int dx, dy;             /* global shift, raw pixels, even */
    unsigned gain[4];       /* 4096 = same light as the reference */
    unsigned used;
    int alt_x, alt_y;       /* second peak in thumbnail pixels */
};

struct hb_burst
{
    unsigned width, height, count, reference;
    unsigned black, white;  /* raw levels; white is the clipping test */
    unsigned read_var;      /* read noise variance, DN^2 * 16 */
    unsigned shot_gain;     /* photon variance per DN of signal, * 4096 */
    void *context;
    hb_read_rows read;
    hb_write_rows write;
    struct hb_frame frame[HB_MAX_FRAMES];
    uint64_t cells, cells_merged;   /* weight sum / 256, for the report */
};

static inline unsigned hb_abs(int v) { return v < 0 ? -v : v; }
static inline int hb_clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static inline unsigned hb_thumb_bytes(const struct hb_burst *b)
{
    return (b->width / HB_THUMB) * (b->height / HB_THUMB) * 2;
}

struct hb_choice { int dx, dy, band; };

/* One line of tiles: donor rows, reference rows, per-tile sums and output. */
static inline unsigned hb_tiles_across(const struct hb_burst *b)
{
    return b->width / HB_STEP + 1;
}

static inline unsigned hb_work_bytes(const struct hb_burst *b)
{
    return hb_tiles_across(b) * sizeof(struct hb_choice) + b->width * HB_ROWS * 2 + b->width * HB_TILE * 2 +
           hb_tiles_across(b) * HB_TILE * HB_TILE * 6 +
           b->width * HB_TILE * 4 + b->width * HB_STEP * 2;
}

/* Thumbnail and a sharpness score. rows holds 8 rows. */
static inline int hb_scan_frame(struct hb_burst *b, unsigned f, uint16_t *rows)
{
    struct hb_frame *fr = &b->frame[f];
    const unsigned w = b->width, tw = w / HB_THUMB, th = b->height / HB_THUMB;
    uint64_t energy = 0;
    for (unsigned ty = 0; ty < th; ty++)
    {
        if (!b->read(b->context, f, ty * HB_THUMB, HB_THUMB, rows))
            return 0;
        for (unsigned tx = 0; tx < tw; tx++)
        {
            unsigned sum = 0;
            for (unsigned y = 0; y < HB_THUMB; y++)
                for (unsigned x = 0; x < HB_THUMB; x++)
                    sum += rows[y * w + tx * HB_THUMB + x];
            fr->thumb[ty * tw + tx] = sum >> 4;     /* mean * 4 */
        }
        /* Same-colour gradients two and four pixels apart. Their noise is
         * equal, so the difference responds to detail only. */
        for (unsigned x = 0; x + 8 < w; x += 8)
        {
            const uint16_t *p = rows + x;
            const uint16_t *q = rows + 4 * w + x;
            int a = p[0] - p[4], c = p[0] + p[2] - q[0] - q[2];
            energy += a * a + ((c * c) >> 1);
            a = p[0] - 2 * p[2] + p[4];
            energy += (uint64_t)(a * a) * 2;
        }
    }
    energy >>= 12;
    fr->sharpness = energy > UINT32_MAX ? UINT32_MAX : energy;
    return 1;
}

/* Sharpest of the first three, as in HDR+: later frames add shutter lag. */
static inline void hb_pick_reference(struct hb_burst *b)
{
    b->reference = 0;
    for (unsigned f = 1; f < b->count && f < 3; f++)
        if (b->frame[f].sharpness > b->frame[b->reference].sharpness)
            b->reference = f;
}

static inline uint32_t hb_thumb_cost(const uint16_t *a, const uint16_t *d,
                                     int w, int h, int dx, int dy, int step,
                                     int x0, int y0, int x1, int y1, int offset)
{
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > w) x1 = w;
    if (y1 > h) y1 = h;
    if (x0 + dx < 0) x0 = -dx;
    if (y0 + dy < 0) y0 = -dy;
    if (x1 + dx > w) x1 = w - dx;
    if (y1 + dy > h) y1 = h - dy;
    uint64_t sum = 0;
    unsigned n = 0;
    for (int y = y0; y < y1; y += step)
        for (int x = x0; x < x1; x += step)
        {
            sum += hb_abs((int)a[y * w + x] - (int)d[(y + dy) * w + x + dx] - offset);
            n++;
        }
    return n < 16 ? UINT32_MAX : (uint32_t)((sum * 64) / n);
}

/* A sparse grid keeps the search cost independent of sensor size. Compare
 * 4x4 samples per block, spaced 24 raw pixels apart. Subtract each block's
 * own mean. A match earns at most 256, a mismatch or missing block zero.
 * Never renormalize by overlap (cropping away the TV must not help). */
static inline unsigned hb_support(const struct hb_burst *b, unsigned f, int dx, int dy)
{
    const int w = b->width / HB_THUMB, h = b->height / HB_THUMB;
    const uint16_t *a = b->frame[b->reference].thumb, *d = b->frame[f].thumb;
    unsigned score = 0;
    for (int y = (h % 12) / 2; y + 9 < h; y += h / 16 > 12 ? h / 16 : 12)
    {
        if (y + dy < 0 || y + dy + 9 >= h) continue;
        for (int x = (w % 12) / 2; x + 9 < w; x += w / 24 > 12 ? w / 24 : 12)
        {
            if (x + dx < 0 || x + dx + 9 >= w) continue;
            int av = 0, dv = 0, diff[16], sample[16];
            for (int j = 0; j < 4; j++)
                for (int i = 0; i < 4; i++)
                {
                    int p = (y + 3*j) * w + x + 3*i, k = 4*j + i;
                    av += sample[k] = a[p];
                    dv += diff[k] = a[p] - d[p + dy*w + dx];
                }
            av = (av + 8) / 16;
            dv /= 16;
            /* A local offset handles flicker. Discard gross brightness
             * changes even when the shapes happen to line up. */
            if (hb_abs(dv) > 64 + hb_abs(av - 4*(int)b->black)/2) continue;
            unsigned contrast = 0, error = 0;
            for (int i = 0; i < 16; i++)
            {
                contrast += hb_abs(sample[i] - av);
                error += hb_abs(diff[i] - dv);
            }
            /* Thumbnail = 4 times the mean of 64 pixels, variance V/4.
             * Require mean absolute contrast above two thumbnail sigmas. */
            unsigned signal = av/4 > (int)b->black ? av/4 - b->black : 0;
            unsigned var = b->read_var/16 + ((signal * b->shot_gain) >> 12);
            if (error < contrast && (uint64_t)contrast * contrast > 256ull * var)
                score += 256 - 256 * error / contrast;
        }
    }
    return score;
}

static inline void hb_align_global(struct hb_burst *b, unsigned f)
{
    struct hb_frame *fr = &b->frame[f];
    int bx = 0, by = 0;
    unsigned best = hb_support(b, f, 0, 0);
    unsigned grid[41][41];
    for (int y = -40; y <= 40; y += 2)
        for (int x = -40; x <= 40; x += 2)
        {
            unsigned c = hb_support(b, f, x, y);
            grid[20+y/2][20+x/2] = c;
            if (c > best) { best = c; bx = x; by = y; }
        }
    int cx = bx, cy = by;
    for (int y = cy - 2; y <= cy + 2; y++)
        for (int x = cx - 2; x <= cx + 2; x++)
        {
            unsigned c = hb_support(b, f, x, y);
            if (c > best) { best = c; bx = x; by = y; }
        }
    /* Less than two full votes gives no dependable displacement. */
    if (best < 512) bx = by = 0;
    fr->dx = bx * HB_THUMB;
    fr->dy = by * HB_THUMB;
    /* Best independent peak outside the local search. */
    unsigned second = 0;
    fr->alt_x = fr->alt_y = 0;
    for (int y = -40; y <= 40; y += 2)
        for (int x = -40; x <= 40; x += 2)
        {
            unsigned c = grid[20+y/2][20+x/2];
            if (c > second && (hb_abs(x-bx) > 4 || hb_abs(y-by) > 4))
            {
                second = c;
                fr->alt_x = x;
                fr->alt_y = y;
            }
        }
    cx = fr->alt_x;
    cy = fr->alt_y;
    for (int y = cy - 2; y <= cy + 2; y++)
        for (int x = cx - 2; x <= cx + 2; x++)
        {
            unsigned c = hb_support(b, f, x, y);
            if (c > second && (hb_abs(x-bx) > 4 || hb_abs(y-by) > 4))
            {
                second = c;
                fr->alt_x = x;
                fr->alt_y = y;
            }
        }
    if (second > best && second >= 512)
    {
        fr->dx = fr->alt_x * HB_THUMB;
        fr->dy = fr->alt_y * HB_THUMB;
        fr->alt_x = bx;
        fr->alt_y = by;
    }
    else if (second < 512)
        fr->alt_x = fr->alt_y = 0;
}

/* Lamps flicker. Match each colour's brightness over the stationary middle,
 * using the median of blocks so that a moving subject does not count. */
static inline int hb_match_light(struct hb_burst *b, unsigned f, uint16_t *ref, uint16_t *don)
{
    enum { ACROSS = 16, DOWN = 12, BLOCK = 32 };
    struct hb_frame *fr = &b->frame[f];
    uint16_t ratio[4][ACROSS * DOWN];
    unsigned n = 0;
    const int w = b->width, h = b->height;
    for (int j = 0; j < DOWN; j++)
    {
        int y = ((h - BLOCK) * (j + 1) / (DOWN + 1)) & ~1;
        int v = y + fr->dy;
        if (v < 0 || v + BLOCK > h)
            continue;
        if (!b->read(b->context, b->reference, y, BLOCK, ref) ||
            !b->read(b->context, f, v, BLOCK, don))
            return 0;
        for (int i = 0; i < ACROSS; i++)
        {
            int x = ((w - BLOCK) * (i + 1) / (ACROSS + 1)) & ~1;
            int u = x + fr->dx;
            if (u < 0 || u + BLOCK > w)
                continue;
            unsigned a[4] = {0}, d[4] = {0}, clipped = 0;
            for (int yy = 0; yy < BLOCK; yy++)
                for (int xx = 0; xx < BLOCK; xx++)
                {
                    unsigned c = (yy & 1) * 2 + (xx & 1);
                    unsigned p = ref[yy * w + x + xx], q = don[yy * w + u + xx];
                    clipped |= p >= b->white || q >= b->white;
                    a[c] += p;
                    d[c] += q;
                }
            const unsigned zero = b->black * (BLOCK * BLOCK / 4);
            unsigned good = !clipped;
            for (unsigned c = 0; c < 4; c++)
                good &= a[c] > zero + 32 * 256 && d[c] > zero + 32 * 256;
            if (!good)
                continue;
            for (unsigned c = 0; c < 4; c++)
            {
                unsigned r = (unsigned)(((uint64_t)(a[c] - zero) << 12) / (d[c] - zero));
                ratio[c][n] = r > 65535 ? 65535 : r;
            }
            n++;
        }
    }
    for (unsigned c = 0; c < 4; c++)
    {
        fr->gain[c] = 4096;
        if (n < 12)
            continue;
        for (unsigned i = 1; i < n; i++)
        {
            uint16_t v = ratio[c][i];
            unsigned k = i;
            for (; k && ratio[c][k - 1] > v; k--) ratio[c][k] = ratio[c][k - 1];
            ratio[c][k] = v;
        }
        unsigned m = ratio[c][n / 2];
        if (m < 3072 || m > 5461)       /* more than 1/3 stop: another exposure */
            return -1;
        fr->gain[c] = m;
    }
    return 1;
}

static inline uint32_t hb_quad_cost(const uint16_t *a, const uint16_t *d, unsigned w)
{
    uint32_t sum = 0;
    for (unsigned y = 0; y < HB_TILE; y += 4)
        for (unsigned x = 0; x < HB_TILE; x += 2)
        {
            const uint16_t *p = a + y * w + x, *q = d + y * w + x;
            sum += hb_abs((int)(p[0] + p[1] + p[w] + p[w + 1]) -
                          (int)(q[0] + q[1] + q[w] + q[w + 1]));
        }
    return sum;
}

struct hb_strip
{
    uint16_t *donor, *ref, *tile_weight, *out;
    uint32_t *tile_sum, *acc;
    int donor_y;            /* row held in donor[0] */
};

/* Local shift of one tile, in raw pixels, even. The incumbent wins ties
 * within 3%, or flat tiles would chase noise. */
static inline void hb_choose_tile(const struct hb_burst *b,
                                 unsigned f, int x, int y, struct hb_choice *pick)
{
    const struct hb_frame *fr = &b->frame[f], *rf = &b->frame[b->reference];
    const int w = b->width, h = b->height, tw = w / HB_THUMB, th = h / HB_THUMB;
    const int tx = x / HB_THUMB, ty = y / HB_THUMB;
    const int gx = fr->dx / HB_THUMB, gy = fr->dy / HB_THUMB;
    int bx = gx, by = gy;
    uint32_t best = hb_thumb_cost(rf->thumb, fr->thumb, tw, th, gx, gy, 1,
                                  tx - 4, ty - 4, tx + 12, ty + 12, 0);
    best -= best >> 5;
    for (int j = gy - 4; j <= gy + 4; j++)
        for (int i = gx - 4; i <= gx + 4; i++)
        {
            uint32_t c = hb_thumb_cost(rf->thumb, fr->thumb, tw, th, i, j, 1,
                                       tx - 4, ty - 4, tx + 12, ty + 12, 0);
            if (c < best) { best = c; bx = i; by = j; }
        }
    /* Only leave the winning neighbourhood for a clear improvement
     * over its best local match. Require a full donor tile. */
    pick->band = 0;
    for (int k = 1; k <= 2; k++)
    {
        int i = k == 1 ? 0 : fr->alt_x, j = k == 1 ? 0 : fr->alt_y;
        if (tx < 0 || ty < 0 || tx+8 > tw || ty+8 > th ||
            (hb_abs(i-gx) <= 4 && hb_abs(j-gy) <= 4) ||
            tx+i < 0 || ty+j < 0 || tx+i+8 > tw || ty+j+8 > th)
            continue;
        uint32_t c = hb_thumb_cost(rf->thumb, fr->thumb, tw, th, i, j, 1,
                                   tx - 4, ty - 4, tx + 12, ty + 12, 0);
        if (c < best - best/4)
        {
            /* A different patch of flat wall can match by chance. Demand
             * reference texture and an error small relative to that texture.
             * Both contrast and c are scaled by 64. */
            unsigned mean = 0, contrast = 0;
            const uint16_t *p = rf->thumb + ty*tw + tx;
            for (int v = 0; v < 8; v++)
                for (int u = 0; u < 8; u++)
                    mean += p[v*tw+u];
            mean /= 64;
            for (int v = 0; v < 8; v++)
                for (int u = 0; u < 8; u++)
                    contrast += hb_abs((int)p[v*tw+u] - (int)mean);
            unsigned level = mean/4 > b->black ? mean/4 - b->black : 0;
            unsigned var = b->read_var/16 + ((level * b->shot_gain) >> 12);
            if (c >= contrast/2 || (uint64_t)c * c > 4096ull * var ||
                (uint64_t)contrast * contrast <= 4096ull * var)
                continue;
            bx = i; by = j; best = c;
            pick->band = hb_abs(j-gy)*HB_THUMB + 10 <= HB_REACH ? 0 : k;
        }
    }
    pick->dx = bx * HB_THUMB;
    pick->dy = by * HB_THUMB;
}

static inline void hb_refine_tile(const struct hb_burst *b, const struct hb_strip *s,
                                  int x, int y, int *dx, int *dy)
{
    const int w = b->width, h = b->height;
    uint32_t best;
    if (x < 0 || y < 0 || x + HB_TILE > w || y + HB_TILE > h)
        return;
    const uint16_t *a = s->ref + x;
    best = UINT32_MAX;
    for (int range = 8; range; range = range == 8 ? 2 : 0)
    {
        const int cx = *dx, cy = *dy, step = range == 8 ? 4 : 2;
        for (int j = cy - range; j <= cy + range; j += step)
            for (int i = cx - range; i <= cx + range; i += step)
            {
                int u = x + i, v = y + j - s->donor_y;
                if (u < 0 || u + HB_TILE > w || v < 0 || v + HB_TILE > HB_ROWS ||
                    y + j < 0 || y + j + HB_TILE > h)
                    continue;
                uint32_t c = hb_quad_cost(a, s->donor + v * w + u, w);
                if (i == cx && j == cy)
                    c -= c >> 5;
                if (c < best) { best = c; *dx = i; *dy = j; }
            }
    }
}

/* 256 below lo, 0 above hi, linear between. */
static inline unsigned hb_ramp(uint64_t v, uint64_t unit, unsigned lo16, unsigned hi16)
{
    if (v * 16 <= unit * lo16) return 256;
    if (v * 16 >= unit * hi16) return 0;
    return (unsigned)((unit * hi16 - v * 16) * 256 / (unit * (hi16 - lo16)));
}

/* Compare one tile with the reference in noise units and add what agrees. */
static inline void hb_merge_tile(struct hb_burst *b, struct hb_strip *s, unsigned f,
                                 unsigned index, int x, int y, int dx, int dy)
{
    enum { N = HB_CELLS };
    const struct hb_frame *fr = &b->frame[f];
    const int w = b->width, h = b->height, black = b->black;
    uint16_t val[HB_TILE * HB_TILE];
    uint8_t bad[HB_TILE * HB_TILE];
    uint64_t dev[N * N], unit[N * N];
    int mean[N * N][4], colour[N * N][4];
    uint16_t cell[N * N];
    unsigned cells = 0, cells_merged = 0;
    for (int cy = 0; cy < N; cy++)
        for (int cx = 0; cx < N; cx++)
        {
            const int k = cy * N + cx, x0 = x + cx * HB_CELL, y0 = y + cy * HB_CELL;
            const int v0 = y0 + dy - s->donor_y;
            dev[k] = 0; unit[k] = 0;
            memset(mean[k], 0, sizeof(mean[k]));
            memset(colour[k], 0, sizeof(colour[k]));
            if (x0 < 0 || y0 < 0 || x0 + HB_CELL > w || y0 + HB_CELL > h ||
                x0 + dx < 0 || x0 + dx + HB_CELL > w ||
                y0 + dy < 0 || y0 + dy + HB_CELL > h || v0 < 0 || v0 + HB_CELL > HB_ROWS)
                continue;
            uint32_t sq = 0;
            int signal = 0;
            for (int j = 0; j < HB_CELL; j++)
            {
                const uint16_t *p = s->ref + (cy * HB_CELL + j) * w + x0;
                const uint16_t *q = s->donor + (v0 + j) * w + x0 + dx;
                const int o = (cy * HB_CELL + j) * HB_TILE + cx * HB_CELL;
                for (int i = 0; i < HB_CELL; i++)
                {
                    const unsigned c = (j & 1) * 2 + (i & 1);
                    int d = q[i] - black;
                    d = (d * (int)fr->gain[c] + 512) >> 10;     /* DN * 4 */
                    int diff = d - ((int)p[i] - black) * 4;
                    mean[k][c] += diff;
                    diff = hb_clamp(diff, -8191, 8191) >> 1;    /* DN * 2 */
                    sq += (diff * diff) >> 2;                   /* DN^2 */
                    colour[k][c] += (int)p[i] - black;
                    val[o + i] = hb_clamp(d + black * 4, 0, 65535);
                    bad[o + i] = p[i] >= b->white || q[i] >= b->white;
                }
            }
            /* Lamps drift unevenly across a scene. A brightness step under 3%
             * is not visible, so it does not count as change. */
            for (unsigned c = 0; c < 4; c++)
            {
                const int allow = hb_clamp(colour[k][c], 0, INT32_MAX) >> 3;    /* DN * 4 / 32 */
                const int even = hb_clamp(mean[k][c], -allow, allow);
                /* sum(d^2) - sum((d - e/n)^2), n = 16, d in DN * 4 */
                const int64_t less = ((int64_t)2 * mean[k][c] * even - (int64_t)even * even) >> 8;
                sq = (int64_t)sq > less ? sq - (uint32_t)less : 0;
                mean[k][c] -= even;
                signal += colour[k][c];
            }
            if (signal < 0) signal = 0;
            /* Variance of a difference summed over the cell. */
            dev[k] = sq;
            unit[k] = 2 * ((uint64_t)b->read_var * HB_CELL * HB_CELL / 16 +
                           ((uint64_t)signal * b->shot_gain >> 12)) + 1;
        }
    for (int cy = 0; cy < N; cy++)
        for (int cx = 0; cx < N; cx++)
        {
            const int k = cy * N + cx;
            cell[k] = 0;
            if (!unit[k])
                continue;
            /* Sharp local change, then the 3x3 neighbourhood, which sees
             * weaker change and slow drifts in brightness. */
            unsigned weight = hb_ramp(dev[k], unit[k], 24, 48);
            uint64_t sd = 0, su = 0;
            int m[4] = {0};
            for (int j = cy - 1; j <= cy + 1; j++)
                for (int i = cx - 1; i <= cx + 1; i++)
                {
                    if (i < 0 || j < 0 || i >= N || j >= N || !unit[j * N + i])
                        continue;
                    sd += dev[j * N + i];
                    su += unit[j * N + i];
                    for (unsigned c = 0; c < 4; c++) m[c] += mean[j * N + i][c];
                }
            unsigned near = hb_ramp(sd, su, 20, 32);
            if (near < weight) weight = near;
            /* su is the variance of each colour's summed difference, times 4. */
            uint64_t bias = 0;
            for (unsigned c = 0; c < 4; c++)
                bias += (uint64_t)((int64_t)m[c] * m[c]) >> 4;
            near = hb_ramp(bias, su, 16 * 6, 16 * 24);
            if (near < weight) weight = near;
            cell[k] = weight;
            cells++;
            cells_merged += weight;
        }
#ifdef _OPENMP
#pragma omp atomic
#endif
    b->cells += cells;
#ifdef _OPENMP
#pragma omp atomic
#endif
    b->cells_merged += cells_merged;
    uint32_t *sum = s->tile_sum + index * HB_TILE * HB_TILE;
    uint16_t *tw = s->tile_weight + index * HB_TILE * HB_TILE;
    for (int j = 0; j < HB_TILE; j++)
    {
        /* Bilinear between cell centres, so no block edges. */
        int fy = 2 * j + 1 - HB_CELL, c0 = fy < 0 ? 0 : fy / (2 * HB_CELL);
        int c1 = c0 + 1 < N ? c0 + 1 : N - 1, ry = fy < 0 ? 0 : fy % (2 * HB_CELL);
        for (int i = 0; i < HB_TILE; i++)
        {
            int fx = 2 * i + 1 - HB_CELL, e0 = fx < 0 ? 0 : fx / (2 * HB_CELL);
            int e1 = e0 + 1 < N ? e0 + 1 : N - 1, rx = fx < 0 ? 0 : fx % (2 * HB_CELL);
            const int o = j * HB_TILE + i;
            if (!unit[(j / HB_CELL) * N + i / HB_CELL])
                continue;
            unsigned p = (cell[c0 * N + e0] * (16 - rx) + cell[c0 * N + e1] * rx) * (16 - ry) +
                         (cell[c1 * N + e0] * (16 - rx) + cell[c1 * N + e1] * rx) * ry;
            p >>= 8;
            /* A clipped sample vetoes its whole Bayer quad. */
            const int e = (j & ~1) * HB_TILE + (i & ~1);
            if (!p || bad[e] || bad[e + 1] || bad[e + HB_TILE] || bad[e + HB_TILE + 1])
                continue;
            sum[o] += p * val[o];
            tw[o] += p;
        }
    }
}

static inline unsigned hb_window(int i)
{
    /* Raised cosine, 0..64. window(i) + window(i + 32) == 64. */
    static const uint8_t half[HB_STEP] = {
        0, 0, 1, 2, 3, 4, 6, 8, 10, 13, 16, 19, 22, 25, 28, 31,
        33, 36, 39, 42, 45, 48, 51, 54, 56, 58, 60, 61, 62, 63, 64, 64 };
    return i < HB_STEP ? half[i] : 64 - half[i - HB_STEP];
}

/* Frames must already carry thumbnails. work is hb_work_bytes, 4-aligned.
 * Returns the number of merged frames including the reference, 0 on error. */
static inline unsigned hb_merge(struct hb_burst *b, void *work)
{
    const int w = b->width, h = b->height;
    const unsigned across = hb_tiles_across(b);
    if (b->count < 2 || b->count > HB_MAX_FRAMES || (w % HB_STEP) || (h % HB_STEP) ||
        w < 640 || h < 480 || b->reference >= b->count || b->white <= b->black)
        return 0;
    struct hb_strip s;
    s.tile_sum = work;
    s.acc = s.tile_sum + across * HB_TILE * HB_TILE;
    s.donor = (uint16_t *)(s.acc + w * HB_TILE);
    s.ref = s.donor + w * HB_ROWS;
    s.tile_weight = s.ref + w * HB_TILE;
    s.out = s.tile_weight + across * HB_TILE * HB_TILE;
    unsigned merged = 1;
    for (unsigned f = 0; f < b->count; f++)
    {
        b->frame[f].used = 0;
        if (f == b->reference)
            continue;
        hb_align_global(b, f);
        int ok = hb_match_light(b, f, s.ref, s.donor);
        if (!ok) return 0;
        b->frame[f].used = ok > 0;
        merged += ok > 0;
    }
    b->cells = b->cells_merged = 0;
    memset(s.acc, 0, w * HB_TILE * 4);
    for (int y = -HB_STEP; y < h; y += HB_STEP)
    {
        const int r0 = y < 0 ? 0 : y, r1 = y + HB_TILE > h ? h : y + HB_TILE;
        if (!b->read(b->context, b->reference, r0, r1 - r0, s.ref + (r0 - y) * w))
            return 0;
        memset(s.tile_sum, 0, across * HB_TILE * HB_TILE * 4);
        memset(s.tile_weight, 0, across * HB_TILE * HB_TILE * 2);
        for (unsigned f = 0; f < b->count; f++)
        {
            const struct hb_frame *fr = &b->frame[f];
            if (!fr->used)
                continue;
            /* Choose on thumbnails first. Reuse one strip for all bands,
             * reading alternate rows only if a tile actually needs them. */
            struct hb_choice *pick = (struct hb_choice *)(s.out + w * HB_STEP);
            unsigned bands = 0;
#ifdef _OPENMP
#pragma omp parallel for reduction(|:bands) schedule(dynamic, 4)
#endif
            for (unsigned t = 0; t < across; t++)
            {
                hb_choose_tile(b, f, (int)t * HB_STEP - HB_STEP, y, pick + t);
                bands |= 1u << pick[t].band;
            }
            for (int k = 0; k < 3; k++)
            {
                if (!(bands & (1u << k))) continue;
                int shift = k == 0 ? fr->dy : k == 1 ? 0 : fr->alt_y * HB_THUMB;
                s.donor_y = y + shift - HB_REACH;
                int d0 = hb_clamp(s.donor_y, 0, h), d1 = hb_clamp(s.donor_y + HB_ROWS, 0, h);
                if (d1 <= d0) continue;
                if (!b->read(b->context, f, d0, d1 - d0, s.donor + (d0 - s.donor_y) * w))
                    return 0;
#ifdef _OPENMP
#pragma omp parallel for schedule(dynamic, 4)
#endif
                for (unsigned t = 0; t < across; t++)
                {
                    if (pick[t].band != k) continue;
                    const int x = (int)t * HB_STEP - HB_STEP;
                    int dx = pick[t].dx, dy = pick[t].dy;
                    hb_refine_tile(b, &s, x, y, &dx, &dy);
                    hb_merge_tile(b, &s, f, t, x, y, dx, dy);
                }
            }
        }
        /* Tiles overlap their neighbours only: even ones, then odd ones. */
        for (unsigned odd = 0; odd < 2; odd++)
#ifdef _OPENMP
#pragma omp parallel for
#endif
        for (unsigned t = odd; t < across; t += 2)
        {
            const int x = (int)t * HB_STEP - HB_STEP;
            const uint32_t *sum = s.tile_sum + t * HB_TILE * HB_TILE;
            const uint16_t *tw = s.tile_weight + t * HB_TILE * HB_TILE;
            for (int j = r0 - y; j < r1 - y; j++)
            {
                const unsigned wy = hb_window(j);
                for (int i = x < 0 ? -x : 0; i < HB_TILE && x + i < w; i++)
                {
                    const int o = j * HB_TILE + i;
                    const uint32_t ref = (uint32_t)s.ref[j * w + x + i] << HB_OUT_SHIFT;
                    const uint32_t n = tw[o] + 256u;
                    const uint32_t v = tw[o] ? (sum[o] + ref * 256u + n / 2) / n : ref;
                    s.acc[j * w + x + i] += v * wy * hb_window(i);
                }
            }
        }
        if (y >= 0)
        {
            for (int i = 0; i < w * HB_STEP; i++)
                s.out[i] = (s.acc[i] + 2048) >> 12;
            if (!b->write(b->context, y, HB_STEP, s.out))
                return 0;
        }
        memmove(s.acc, s.acc + w * HB_STEP, w * HB_STEP * 4);
        memset(s.acc + w * HB_STEP, 0, w * HB_STEP * 4);
    }
    return merged;
}

#endif
