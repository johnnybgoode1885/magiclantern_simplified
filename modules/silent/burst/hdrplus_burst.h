/* Handheld burst merge for full-size Bayer frames (HDR+ and Night Sight).
 *
 * Equal-exposure frames are aligned to one reference in 64-pixel tiles and
 * averaged where they agree with it to within sensor noise. Everything that
 * disagrees keeps the reference, so moving subjects stay single-exposure.
 *
 * Integer only and streaming. The caller supplies row access to decoded
 * frames and two work buffers. No file, camera or menu code in here.
 *
 * On the camera nearly all time goes into finding shifts, comparing tiles and
 * waiting for memory. So the picture is handled in 32-pixel blocks. The four
 * tiles over a block share its comparison, and its average too wherever they
 * agree on the shifts and merge everything, which is nearly everywhere. */
#ifndef HDRPLUS_BURST_H
#define HDRPLUS_BURST_H

#include <stdint.h>
#include <string.h>
#include "hdrplus_dsp.h"

enum
{
    HB_MAX_FRAMES = 16,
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
/* The same rows without a copy. They stay valid until the next call for this
 * frame. Returns 0 on error. */
typedef const uint16_t *(*hb_borrow_rows)(void *context, unsigned frame, unsigned y,
                                          unsigned count);
typedef int (*hb_write_rows)(void *context, unsigned y, unsigned count,
                             const uint16_t *rows);

struct hb_frame
{
    uint16_t *thumb;        /* (width / 8) * (height / 8) samples */
    uint32_t sharpness;
    int dx, dy;             /* global shift, raw pixels, even */
    unsigned gain[4];       /* 4096 = same light as the reference */
    unsigned used;
};

struct hb_burst
{
    unsigned width, height, count, reference;
    unsigned black, white;  /* raw levels; white is the clipping test */
    unsigned read_var;      /* read noise variance, DN^2 * 16 */
    unsigned shot_gain;     /* photon variance per DN of signal, * 4096 */
    void *context;
    hb_read_rows read;
    hb_borrow_rows borrow;
    hb_write_rows write;
    struct hb_frame frame[HB_MAX_FRAMES];
    uint32_t cells, cells_merged;   /* weight sum / 256, for the report */
};

/* A test build may time the parts of the merge. */
#ifndef HB_TIME
#define HB_TIME(part)
#endif

static inline unsigned hb_abs(int v) { return v < 0 ? -v : v; }
static inline int hb_min(int a, int b) { return a < b ? a : b; }
static inline int hb_clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static inline unsigned hb_tiles_across(const struct hb_burst *b)
{
    return b->width / HB_STEP + 1;
}

enum
{
    HB_LOOK = 4,                                    /* thumbnail search radius */
    HB_LOOKS = (2 * HB_LOOK + 1) * (2 * HB_LOOK + 1),
    HB_BLOCK = 4,                                   /* thumbnail pixels per block sum */
    HB_BLOCKS = 4,                                  /* blocks per search window */
};

static inline unsigned hb_blocks_across(const struct hb_burst *b)
{
    return b->width / HB_THUMB / HB_BLOCK;
}

/* One donor's block sums, kept from one line of tiles to the next. */
static inline unsigned hb_looks_bytes(const struct hb_burst *b)
{
    return HB_LOOKS * HB_BLOCKS * hb_blocks_across(b) * 4;
}

/* What a line of tiles needs to know about the reference, per 8x8 cell. */
struct hb_cell { int colour[4]; uint32_t clipped; };

enum
{
    HB_SIDE = HB_STEP / HB_CELL,                    /* cells across a block */
    HB_QUAD_ROWS = HB_ROWS / 2 + HB_STEP,           /* kept per donor */
};

/* One donor moved onto a 32x32 block of the reference, and how they differ. */
struct hb_block
{
    uint16_t val[HB_STEP * HB_STEP] __attribute__((aligned(4)));   /* DN * 4 */
    uint32_t dev[HB_SIDE * HB_SIDE];
    uint32_t unit[HB_SIDE * HB_SIDE];       /* 0 marks a cell outside the picture */
    int mean[HB_SIDE * HB_SIDE][4];
    uint8_t clipped[HB_SIDE * HB_SIDE];
    int dx, dy, row;                        /* what is in here */
};

/* A quarter of a tile covers a block. Here is what it averages. */
struct hb_part
{
    uint32_t mask;          /* donors merged in full, by slot */
    uint32_t kind;
};
enum { HB_NONE, HB_EVEN, HB_MIXED };

/* The lower half of a block's average, put off until the next line of tiles
 * shows whether it agrees. */
struct hb_wait { uint32_t mask, waits; int16_t dx[HB_MAX_FRAMES], dy[HB_MAX_FRAMES]; };

/* Everything hb_merge needs. Also serves the light match and the thumbnails,
 * before the merge. */
static inline unsigned hb_work_bytes(const struct hb_burst *b, unsigned count)
{
    const unsigned w = b->width, blocks = w / HB_STEP, donors = count - 1;
    const unsigned bytes = donors * (2 * blocks * sizeof(struct hb_block) + hb_looks_bytes(b) +
                                     hb_tiles_across(b) * 4 + HB_QUAD_ROWS * (w + blocks)) +
                           hb_tiles_across(b) * 4 + blocks * sizeof(struct hb_wait) +
                           w * HB_STEP * 6 + w * (HB_TILE / 4) +
                           w / HB_CELL * HB_CELLS * sizeof(struct hb_cell) + 64;
    return bytes > w * HB_TILE * 2 ? bytes : w * HB_TILE * 2;
}

/* The samples a thumbnail pixel's sharpness needs: 0, 2 and 4 of its first
 * row, 0 and 2 of its fifth. */
struct hb_spot { uint16_t p0, p2, p4, q0, q2; };

/* Add part of row y of a line of spots, from column x on. */
static inline void hb_spot_row(uint32_t *sum, struct hb_spot *spot, const uint16_t *in,
                               unsigned x, unsigned y, unsigned n)
{
    spot += x / HB_THUMB;
    sum += x / HB_THUMB;
    x %= HB_THUMB;
    while (n)
    {
        const unsigned end = n < HB_THUMB - x ? x + n : HB_THUMB;
        if (x || end < HB_THUMB || (uintptr_t)in & 2)
        {
            for (unsigned i = x; i < end; i++) *sum += in[i - x];
        }
        else
        {
            /* Four samples below 16384 fit 16 bits. */
            const hd_pair *p = hd_pairs(in);
            const uint32_t four = p[0] + p[1] + p[2] + p[3];
            *sum += (four & 0xffff) + (four >> 16);
        }
        if (!(y & 3))
        {
            if (!x) *(y ? &spot->q0 : &spot->p0) = in[0];
            if (x <= 2 && end > 2) *(y ? &spot->q2 : &spot->p2) = in[2 - x];
            if (!y && x <= 4 && end > 4) spot->p4 = in[4 - x];
        }
        in += end - x;
        n -= end - x;
        x = 0;
        sum++;
        spot++;
    }
}

/* n finished spots to the thumbnail from (tx, ty) on, and their part of the
 * sharpness score. */
static inline uint64_t hb_spot_line(const struct hb_burst *b, unsigned f, const uint32_t *sum,
                                    const struct hb_spot *spot, unsigned tx, unsigned ty, unsigned n)
{
    const unsigned tw = b->width / HB_THUMB;
    uint16_t *thumb = b->frame[f].thumb + ty * tw + tx;
    uint64_t energy = 0;
    for (; n; n--, spot++)
    {
        *thumb++ = *sum++ >> 4;      /* mean * 4 */
        if (++tx == tw)
            break;
        /* Same-colour gradients two and four pixels apart. Their noise is
         * equal, so the difference responds to detail only. */
        int a = spot->p0 - spot->p4;
        const int d = spot->p0 + spot->p2 - spot->q0 - spot->q2;
        energy += a * a + ((d * d) >> 1);
        a = spot->p0 - 2 * spot->p2 + spot->p4;
        energy += (uint64_t)(a * a) * 2;
    }
    return energy;
}

static inline void hb_set_sharpness(struct hb_frame *fr, uint64_t energy)
{
    energy >>= 12;
    fr->sharpness = energy > UINT32_MAX ? UINT32_MAX : energy;
}

/* Sharpest of the first three, as in HDR+: later frames add shutter lag. */
static inline void hb_pick_reference(struct hb_burst *b)
{
    b->reference = 0;
    for (unsigned f = 1; f < b->count && f < 3; f++)
        if (b->frame[f].sharpness > b->frame[b->reference].sharpness)
            b->reference = f;
}

/* Gives up with UINT32_MAX once the answer cannot be below limit. */
static inline uint32_t hb_thumb_cost(const uint16_t *a, const uint16_t *d,
                                     int w, int h, int dx, int dy, int step,
                                     int x0, int y0, int x1, int y1, int offset, uint32_t limit)
{
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > w) x1 = w;
    if (y1 > h) y1 = h;
    if (x0 + dx < 0) x0 = -dx;
    if (y0 + dy < 0) y0 = -dy;
    if (x1 + dx > w) x1 = w - dx;
    if (y1 + dy > h) y1 = h - dy;
    if (x1 <= x0 || y1 <= y0)
        return UINT32_MAX;
    const unsigned n = (unsigned)((x1 - x0 + step - 1) / step) * ((y1 - y0 + step - 1) / step);
    if (n < 16)
        return UINT32_MAX;
    const uint64_t enough = (uint64_t)limit * n;
    uint64_t sum = 0;
    for (int y = y0; y < y1; y += step)
    {
        const uint16_t *p = a + y * w + x0, *end = a + y * w + x1;
        const uint16_t *q = d + (y + dy) * w + x0 + dx;
        uint32_t row = 0;
        for (; p < end; p += step, q += step)
            row += hb_abs((int)*p - (int)*q - offset);
        sum += row;
        if (sum * 64 >= enough)
            return UINT32_MAX;
    }
    return (uint32_t)((sum * 64) / n);
}

/* Global shift from the thumbnails: +-40 thumbnail pixels = +-320 raw. */
static inline void hb_align_global(struct hb_burst *b, unsigned f)
{
    const struct hb_frame *ref = &b->frame[b->reference];
    struct hb_frame *fr = &b->frame[f];
    const int w = b->width / HB_THUMB, h = b->height / HB_THUMB;
    int64_t light = 0;
    for (int i = 0; i < w * h; i++)
        light += (int)ref->thumb[i] - (int)fr->thumb[i];
    const int offset = (int)(light / (w * h));
    int bx = 0, by = 0;
    uint32_t best = hb_thumb_cost(ref->thumb, fr->thumb, w, h, 0, 0, 4, 0, 0, w, h, offset, UINT32_MAX);
    for (int dy = -40; dy <= 40; dy += 2)
        for (int dx = -40; dx <= 40; dx += 2)
        {
            uint32_t c = hb_thumb_cost(ref->thumb, fr->thumb, w, h, dx, dy, 4, 0, 0, w, h, offset, best);
            if (c < best) { best = c; bx = dx; by = dy; }
        }
    const int cx = bx, cy = by;
    best = UINT32_MAX;
    for (int dy = cy - 2; dy <= cy + 2; dy++)
        for (int dx = cx - 2; dx <= cx + 2; dx++)
        {
            uint32_t c = hb_thumb_cost(ref->thumb, fr->thumb, w, h, dx, dy, 2, 0, 0, w, h, offset, best);
            if (c < best) { best = c; bx = dx; by = dy; }
        }
    fr->dx = bx * HB_THUMB;
    fr->dy = by * HB_THUMB;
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

struct hb_donor
{
    const uint16_t *rows;   /* row y of the frame, for the current line of tiles */
    unsigned frame;
    int y;
    /* 2x2 sums of every row pair, and whether HB_STEP columns of it clip */
    uint16_t *quads;
    uint8_t *clipped;
    int top, end;           /* frame row of quads[0], and the first not yet there */
    uint32_t *place;        /* coarse shift per tile */
    uint32_t *looks;        /* hb_looks_bytes */
    int look_row[HB_BLOCKS];
    struct hb_block *block; /* two lines of blocks, by odd and even line */
    int dx, dy;             /* the current tile's */
    int plain;              /* samples from half black to white need no limits */
};

struct hb_strip
{
    const uint16_t *ref;    /* row y of the reference */
    int y;
    uint16_t *ref_quads;    /* 2x2 sums, every fourth row of ref */
    struct hb_cell *cells;
    uint32_t *best;         /* per tile: cost of the coarse shift */
    uint32_t *carry;        /* lower half of the last line of tiles, weighted */
    uint16_t *out;
    struct hb_wait *wait;   /* per block */
    uint32_t tile[2][HB_TILE / 4][HD_EXCESS];   /* hb_open_tile */
    uint32_t tile_sum[HB_TILE / 4];
    const uint32_t *inverse;    /* 2^40 / (256 + n), rounded up */
    unsigned donors;
    struct hb_donor donor[HB_MAX_FRAMES];
};

enum { HB_CLIPS = 1, HB_LOW = 2 };

/* 2x2 sums of one row pair. flags, if any, tell where a sample clips and
 * where one is far below black. */
static inline void hb_quad_row(const uint16_t *row, unsigned w, unsigned white, unsigned black,
                               uint16_t *out, uint8_t *flags)
{
    const hd_pair *p = hd_pairs(row), *q = p + w / 2;
    const uint32_t top = (white - 1) * 0x10001u | 0x80008000u, low = black / 2 * 0x10001u;
    for (unsigned x = 0; x < w; x += HB_STEP)
    {
        uint32_t clear = 0x80008000u, high = 0x80008000u;
        for (unsigned i = 0; i < HB_STEP / 2; i++)
        {
            /* Samples stay below 16384, so the halves never disturb each
             * other. One at white or above clears its half's top bit. */
            const uint32_t a = *p++, b = *q++, sum = a + b;
            clear &= (top - a) & (top - b);
            high &= ((a | 0x80008000u) - low) & ((b | 0x80008000u) - low);
            *out++ = sum + (sum >> 16);
        }
        if (flags)
            *flags++ = (clear & 0x80008000u) != 0x80008000u ? HB_CLIPS | HB_LOW :
                       (high & 0x80008000u) != 0x80008000u ? HB_LOW : 0;
    }
}

/* Coarse shifts for a whole line of tiles. Every tile tries the same shifts,
 * and the windows of neighbouring tiles overlap by 4 to 1, so differences are
 * summed once per 4x4 block. Tiles whose window or search leaves the picture
 * are done one by one. The incumbent wins ties within 3%, or flat tiles would
 * chase noise. place is the number of the shift, HB_LOOKS for the global one. */
static inline void hb_look_strip(const struct hb_burst *b, struct hb_strip *s, struct hb_donor *o, int y)
{
    const struct hb_frame *fr = &b->frame[o->frame], *rf = &b->frame[b->reference];
    const int tw = b->width / HB_THUMB, th = b->height / HB_THUMB;
    const int gx = fr->dx / HB_THUMB, gy = fr->dy / HB_THUMB, ty = y / HB_THUMB;
    const int across = hb_tiles_across(b), blocks = hb_blocks_across(b);
    const int first_row = ty / HB_BLOCK - 1;
    uint32_t *looks = o->looks;
    /* Tiles t0..t1 have every window inside the picture. */
    int t0 = across, t1 = -1;
    if (ty - HB_BLOCK >= 0 && ty - HB_BLOCK + gy - HB_LOOK >= 0 &&
        ty + 12 <= th && ty + 12 + gy + HB_LOOK <= th)
        for (int t = 0; t < across; t++)
        {
            const int x0 = (t - 1) * (HB_STEP / HB_THUMB) - HB_BLOCK;
            if (x0 >= 0 && x0 + gx - HB_LOOK >= 0 && x0 + 16 <= tw && x0 + 16 + gx + HB_LOOK <= tw)
            {
                if (t < t0) t0 = t;
                t1 = t;
            }
        }
    if (t1 >= t0)
    {
        const int c0 = t0 - 2, c1 = t1 + 1;         /* first and last block column */
        for (int r = first_row; r < first_row + HB_BLOCKS; r++)
        {
            if (o->look_row[r & (HB_BLOCKS - 1)] == r)
                continue;
            o->look_row[r & (HB_BLOCKS - 1)] = r;
            for (int n = 0; n < HB_LOOKS; n++)
            {
                const int dx = gx - HB_LOOK + n % (2 * HB_LOOK + 1), dy = gy - HB_LOOK + n / (2 * HB_LOOK + 1);
                uint32_t *sums = looks + (n * HB_BLOCKS + (r & (HB_BLOCKS - 1))) * blocks;
                const uint16_t *a = rf->thumb + r * HB_BLOCK * tw + c0 * HB_BLOCK;
                const uint16_t *d = fr->thumb + (r * HB_BLOCK + dy) * tw + c0 * HB_BLOCK + dx;
                hd_sad_blocks(a, d, tw, c1 - c0 + 1, sums + c0);
            }
        }
        for (int t = t0; t <= t1; t++)
            s->best[t] = 0;
        for (int n = -1; n < HB_LOOKS; n++)
        {
            /* The global shift first, with its bonus, then all in order. */
            const int look = n < 0 ? HB_LOOKS / 2 : n;
            const uint32_t *l0 = looks + look * HB_BLOCKS * blocks + c0;
            const uint32_t *l1 = l0 + blocks, *l2 = l1 + blocks, *l3 = l2 + blocks;
            uint32_t v0 = l0[0] + l1[0] + l2[0] + l3[0], v1 = l0[1] + l1[1] + l2[1] + l3[1];
            uint32_t v2 = l0[2] + l1[2] + l2[2] + l3[2];
            for (int t = t0; t <= t1; t++)
            {
                const int i = t - t0 + 3;
                const uint32_t v3 = l0[i] + l1[i] + l2[i] + l3[i];
                const uint32_t cost = (v0 + v1 + v2 + v3) >> 2;     /* * 64 / 256 */
                if (n < 0)
                {
                    s->best[t] = cost - (cost >> 5);
                    o->place[t] = HB_LOOKS;
                }
                else if (cost < s->best[t])
                {
                    s->best[t] = cost;
                    o->place[t] = n;
                }
                v0 = v1; v1 = v2; v2 = v3;
            }
        }
    }
    for (int t = 0; t < across; t++)
    {
        if (t >= t0 && t <= t1)
            continue;
        const int tx = (t - 1) * (HB_STEP / HB_THUMB);
        uint32_t best = hb_thumb_cost(rf->thumb, fr->thumb, tw, th, gx, gy, 1, tx - 4, ty - 4,
                                      tx + 12, ty + 12, 0, UINT32_MAX);
        best -= best >> 5;
        o->place[t] = HB_LOOKS;
        for (int n = 0; n < HB_LOOKS; n++)
        {
            const uint32_t c = hb_thumb_cost(rf->thumb, fr->thumb, tw, th,
                                             gx - HB_LOOK + n % (2 * HB_LOOK + 1),
                                             gy - HB_LOOK + n / (2 * HB_LOOK + 1), 1, tx - 4, ty - 4,
                                             tx + 12, ty + 12, 0, best);
            if (c < best) { best = c; o->place[t] = n; }
        }
    }
}

/* The current tile's 2x2 sums, to compare with donors that start on either
 * half of a word. Sums of whole rows tell most of a difference beforehand. */
static inline void hb_open_tile(const struct hb_burst *b, struct hb_strip *s, int x)
{
    const uint16_t *a = s->ref_quads + x / 2;
    for (int r = 0; r < HB_TILE / 4; r++, a += b->width / 2)
    {
        uint32_t *even = s->tile[0][r], *odd = s->tile[1][r], sum = 0, before = 0xffff;
        for (int i = 0; i < HB_TILE / 4; i++)
        {
            const uint32_t v = hd_pairs(a)[i];
            even[i] = v;
            odd[i] = before | v << 16;
            before = v >> 16;
            sum += (v & 0xffff) + (v >> 16);
        }
        even[HB_TILE / 4] = UINT32_MAX;             /* nothing goes above */
        odd[HB_TILE / 4] = before | 0xffff0000u;
        s->tile_sum[r] = sum;
    }
}

/* A search over up to 5x5 shifts. */
struct hb_search
{
    const uint16_t *quads;      /* 2x2 sums at the first shift */
    int step;                   /* of the shifts, in quads */
    int first, last;            /* shifts across that stay in the picture */
    uint64_t ready;             /* rows done */
    unsigned lines;             /* shifts down with all their rows done */
    uint32_t sum[HB_TILE / 2 + 8][5];
};

/* Sums of the rows under all tiles at shift j down. */
static inline void hb_sum_rows(struct hb_search *q, unsigned across, int j)
{
    q->lines |= 1u << j;
    for (int y = j * q->step; y < j * q->step + HB_TILE / 2; y += 2)
    {
        if (q->ready >> y & 1)
            continue;
        q->ready |= 1ull << y;
        const uint16_t *d = q->quads + y * (int)across + q->first * q->step;
        uint32_t all = 0;
        for (int k = 0; k < HB_TILE / 2; k += 4) all += d[k] + d[k + 1] + d[k + 2] + d[k + 3];
        q->sum[y][q->first] = all;
        for (int k = q->first + 1; k <= q->last; k++)
        {
            for (int n = 0; n < q->step; n++, d++) all += d[HB_TILE / 2] - d[0];
            q->sum[y][k] = all;
        }
    }
}

/* Difference of the 2x2 sums over the tile at shift (i, j) of the search.
 * |a - d| is a - d + 2 * max(d - a, 0). Stops above limit. */
static inline uint32_t hb_quad_cost(const struct hb_strip *s, struct hb_search *q, unsigned across,
                                    int i, int j, uint32_t limit)
{
    int less[HB_TILE / 4];
    uint32_t sum = 0;
    if (!(q->lines >> j & 1))
        hb_sum_rows(q, across, j);
    const uint32_t *row = &q->sum[j * q->step][i];
    for (int r = 0; r < HB_TILE / 4; r++, row += 2 * 5)
    {
        const int d = (int)(s->tile_sum[r] - *row);
        less[r] = d < 0 ? d : 0;
        sum += hb_abs(d);
    }
    const uint16_t *d = q->quads + j * q->step * (int)across + i * q->step;
    const unsigned odd = (uintptr_t)d >> 1 & 1;
    d -= odd;
    for (int r = 0; r < HB_TILE / 4 && sum <= limit; r++, d += 2 * across)
        sum += 2 * (hd_excess_row(s->tile[odd][r], hd_pairs(d)) + less[r]);
    return sum;
}

/* Local shift of one tile, in raw pixels, even, from its coarse shift. */
static inline void hb_align_tile(const struct hb_burst *b, const struct hb_strip *s,
                                 const struct hb_donor *o, unsigned t, int x, int y, int *dx, int *dy)
{
    const struct hb_frame *fr = &b->frame[o->frame];
    const int w = b->width, h = b->height, n = o->place[t];
    const uint16_t *quads = o->quads + (o->y - o->top) / 2 * (w / 2);
    *dx = fr->dx + (n == HB_LOOKS ? 0 : (n % (2 * HB_LOOK + 1) - HB_LOOK) * HB_THUMB);
    *dy = fr->dy + (n == HB_LOOKS ? 0 : (n / (2 * HB_LOOK + 1) - HB_LOOK) * HB_THUMB);
    if (x < 0 || y < 0 || x + HB_TILE > w || y + HB_TILE > h)
        return;
    uint32_t best = UINT32_MAX;
    int done = 0, done_x = 0, done_y = 0;
    uint32_t done_cost = 0;
    for (int range = 8; range; range = range == 8 ? 2 : 0)
    {
        const int cx = *dx, cy = *dy, step = range == 8 ? 4 : 2;
        /* The middle is the likely winner, so it sets the limit for all, but
         * equal costs still go to the first in reading order. */
        uint32_t middle = UINT32_MAX;
        struct hb_search q;
        q.quads = quads + (y + cy - range - o->y) / 2 * (w / 2) + (x + cx - range) / 2;
        q.step = step / 2;
        q.ready = 0;
        q.lines = 0;
        q.first = 4;
        q.last = 0;
        for (int i = 0; i <= 2 * range / step; i++)
        {
            const int u = x + cx - range + i * step;
            if (u < 0 || u + HB_TILE > w) continue;
            if (i < q.first) q.first = i;
            q.last = i;
        }
        for (int k = -1; k < 25; k++)
        {
            const int across = 2 * range / step + 1;
            if (k >= across * across) break;
            const int i = k < 0 ? cx : cx - range + k % across * step;
            const int j = k < 0 ? cy : cy - range + k / across * step;
            const int u = x + i, v = y + j - o->y;
            if (u < 0 || u + HB_TILE > w || v < 0 || v + HB_TILE > HB_ROWS ||
                y + j < 0 || y + j + HB_TILE > h)
                continue;
            uint32_t c;
            if (i == cx && j == cy)
            {
                if (k < 0)
                {
                    middle = done && done_x == i && done_y == j ? done_cost :
                             hb_quad_cost(s, &q, w / 2, range / step, range / step, UINT32_MAX);
                    middle -= middle >> 5;
                    continue;
                }
                c = middle;
            }
            else
                c = hb_quad_cost(s, &q, w / 2, k % across, k / across, best < middle ? best : middle);
            if (c < best)
            {
                best = c;
                *dx = i;
                *dy = j;
                done = i != cx || j != cy;
                done_x = i;
                done_y = j;
                done_cost = c;
            }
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

/* Brightness sums of the reference and whether it clips, for each cell of a
 * line of blocks. The tiles overlap and every donor needs them. */
static inline void hb_scan_reference(const struct hb_burst *b, struct hb_strip *s, int row)
{
    const int w = b->width, across = w / HB_CELL;
    const uint32_t black = b->black * (HB_CELL * HB_CELL / 4), top = (b->white - 1) * 0x10001u | 0x80008000u;
    for (int cy = 0; cy < HB_SIDE; cy++)
    {
        struct hb_cell *cell = s->cells + ((row & 1) * HB_SIDE + cy) * across;
        for (int cx = 0; cx < across; cx++, cell++)
        {
            const hd_pair *p = hd_pairs(s->ref + (row * HB_STEP - s->y + cy * HB_CELL) * w + cx * HB_CELL);
            uint32_t clear = 0x80008000u, sum[2][2] = {{0, 0}, {0, 0}};
            for (int j = 0; j < HB_CELL; j++, p += w / 2)
            {
                const uint32_t l = p[0] + p[1], r = p[2] + p[3];
                clear &= (top - p[0]) & (top - p[1]) & (top - p[2]) & (top - p[3]);
                sum[j & 1][0] += (l & 0xffff) + (r & 0xffff);
                sum[j & 1][1] += (l >> 16) + (r >> 16);
            }
            for (unsigned c = 0; c < 4; c++)
                cell->colour[c] = (int)(sum[c >> 1][c & 1] - black);
            cell->clipped = clear != 0x80008000u;
        }
    }
}

/* Donor samples of one cell in reference light, * 4, and the sum of squared
 * differences to the reference. light holds two colours' gains and offsets
 * for even, then odd rows. total gets the sums of the donor samples. */
static inline uint32_t hb_scan_cell(const uint16_t *ref, const uint16_t *donor, unsigned w,
                                    const int light[2][3], uint16_t *val, int total[4])
{
    uint32_t square = 0, odd = 0;
    for (unsigned half = 0; half < 2; half++)
    {
        const uint32_t gain = light[half][0];
        const int k0 = light[half][1], k1 = light[half][2];
        int t0 = 0, t1 = 0;
        const uint16_t *pr = ref + half * w, *qr = donor + half * w;
        uint16_t *vr = val + half * HB_STEP;
        for (unsigned j = 0; j < HB_CELL / 2; j++, pr += 2 * w, qr += 2 * w, vr += 2 * HB_STEP)
        {
            const hd_pair *p = hd_pairs(pr), *q = hd_pairs(qr);
            hd_pair *v = (hd_pair *)(void *)vr;
            for (unsigned i = 0; i < HB_CELL / 2; i++)
            {
                const uint32_t pp = p[i], qq = q[i];
                const int d0 = hd_mla_lo(qq, gain, k0) >> 10, d1 = hd_mla_hi(qq, gain, k1) >> 10;
                t0 += d0;
                t1 += d1;
                const int e0 = d0 - (int)(pp & 0xffff) * 4, e1 = d1 - (int)(pp >> 16) * 4;
                const uint32_t x = hd_pack(hd_half13(e0), hd_half13(e1));
                square = hd_squares(square, x);
                odd += x & 0x00010001;
                v[i] = hd_pack(hd_u16(d0), hd_u16(d1));
            }
        }
        total[2 * half] = t0;
        total[2 * half + 1] = t1;
    }
    /* The sum of x * x / 4, each rounded down. */
    return (square - (odd & 0xffff) - (odd >> 16)) >> 2;
}

/* Compare one donor with a block of the reference. The four tiles over the
 * block nearly always agree on the shift, so it is done once. */
static inline void hb_scan_block(const struct hb_burst *b, const struct hb_strip *s,
                                 const struct hb_donor *o, struct hb_block *g, int col, int row)
{
    const struct hb_frame *fr = &b->frame[o->frame];
    const int w = b->width, h = b->height, black = b->black, dx = o->dx, dy = o->dy;
    if (g->row == row && g->dx == dx && g->dy == dy)
        return;
    int light[2][3];        /* two gains, and an offset for each */
    for (unsigned r = 0; r < 2; r++)
    {
        light[r][0] = (int)hd_pack(fr->gain[2 * r], fr->gain[2 * r + 1]);
        for (unsigned c = 0; c < 2; c++)        /* ((q - black) * gain + 512 >> 10) + black * 4 */
            light[r][1 + c] = 512 + black * 4096 - black * (int)fr->gain[2 * r + c];
    }
    g->row = row;
    g->dx = dx;
    g->dy = dy;
    for (int k = 0; k < HB_SIDE * HB_SIDE; k++)
    {
        const int cx = k % HB_SIDE, cy = k / HB_SIDE;
        const int x0 = col * HB_STEP + cx * HB_CELL, y0 = row * HB_STEP + cy * HB_CELL;
        const int v0 = y0 + dy - o->y;
        if (x0 + dx < 0 || x0 + dx + HB_CELL > w || y0 + dy < 0 || y0 + dy + HB_CELL > h ||
            v0 < 0 || v0 + HB_CELL > HB_ROWS)
        {
            g->dev[k] = 0;
            g->unit[k] = 0;
            g->clipped[k] = 0;
            memset(g->mean[k], 0, sizeof(g->mean[k]));
            continue;
        }
        const struct hb_cell *rc = &s->cells[((row & 1) * HB_SIDE + cy) * (w / HB_CELL) + x0 / HB_CELL];
        int *total = g->mean[k];
        unsigned clip = rc->clipped;
        const uint8_t *flags = o->clipped + (y0 + dy - o->top) / 2 * (w / HB_STEP);
        for (int i = 0; i < HB_CELL / 2; i++, flags += w / HB_STEP)
            clip |= flags[(x0 + dx) / HB_STEP] | flags[(x0 + dx + HB_CELL - 1) / HB_STEP];
        const uint16_t *pr = s->ref + (y0 - s->y) * w + x0, *qr = o->rows + v0 * w + x0 + dx;
        uint16_t *val = g->val + (cy * HB_STEP + cx) * HB_CELL;
        uint32_t sq = clip & HB_LOW || !o->plain ? hb_scan_cell(pr, qr, w, light, val, total)
                                                 : hd_scan_cell(pr, qr, w, light, val, HB_STEP, total);
        g->clipped[k] = clip & HB_CLIPS;
        /* Lamps drift unevenly across a scene. A brightness step under 3%
         * is not visible, so it does not count as change. */
        int signal = 0;
        for (unsigned c = 0; c < 4; c++)
        {
            const int colour = rc->colour[c];
            /* sum of donor - reference, both * 4 and with black in */
            const int mean = total[c] - 4 * (colour + black * (HB_CELL * HB_CELL / 4));
            const int allow = colour > 0 ? colour >> 3 : 0;     /* DN * 4 / 32 */
            const int even = hb_clamp(mean, -allow, allow);
            /* sum(d^2) - sum((d - e/n)^2), n = 16, d in DN * 4 */
            const int64_t less = (int64_t)even * (2 * mean - even) >> 8;
            sq = (int64_t)sq > less ? sq - (uint32_t)less : 0;
            total[c] = mean - even;
            signal += colour;
        }
        if (signal < 0) signal = 0;
        /* Variance of a difference summed over the cell. The limit lets nine
         * of them fit 32 bits, and is far above any real photo's. */
        const uint64_t unit = 2 * ((uint64_t)b->read_var * HB_CELL * HB_CELL / 16 +
                                   ((uint64_t)signal * b->shot_gain >> 12)) + 1;
        g->dev[k] = sq;
        g->unit[k] = unit > UINT32_MAX / 9 ? UINT32_MAX / 9 : unit;
    }
}

/* One line of blocks outside the picture: no cells. */
static const struct hb_block hb_outside;

/* How far each cell of a tile may be merged, 0..256. block holds the tile's
 * quarters: top left, top right, bottom left, bottom right. */
static inline void hb_weigh_tile(struct hb_burst *b, const struct hb_block *const block[4],
                                 uint16_t cell[HB_CELLS * HB_CELLS])
{
    enum { N = HB_CELLS };
    /* Sums of three cells down. Cells outside the picture hold zeros, and
     * nine cells of dev or unit fit 32 bits. */
    struct { uint32_t dev, unit; int mean[4]; } sum[N + 2];
    memset(sum, 0, sizeof(sum));
    for (int cy = 0; cy < N; cy++)
    {
        const int r0 = cy ? cy - 1 : 0, r1 = cy + 1 < N ? cy + 1 : cy;
        for (int cx = 0; cx < N; cx++)
        {
            uint32_t dev = 0, unit = 0;
            int m0 = 0, m1 = 0, m2 = 0, m3 = 0;
            for (int r = r0; r <= r1; r++)
            {
                const struct hb_block *g = block[r / HB_SIDE * 2 + cx / HB_SIDE];
                const int k = r % HB_SIDE * HB_SIDE + cx % HB_SIDE;
                dev += g->dev[k];
                unit += g->unit[k];
                m0 += g->mean[k][0]; m1 += g->mean[k][1];
                m2 += g->mean[k][2]; m3 += g->mean[k][3];
            }
            sum[cx + 1].dev = dev;
            sum[cx + 1].unit = unit;
            sum[cx + 1].mean[0] = m0; sum[cx + 1].mean[1] = m1;
            sum[cx + 1].mean[2] = m2; sum[cx + 1].mean[3] = m3;
        }
        for (int cx = 0; cx < N; cx++)
        {
            const struct hb_block *g = block[cy / HB_SIDE * 2 + cx / HB_SIDE];
            const int k = cy % HB_SIDE * HB_SIDE + cx % HB_SIDE;
            *cell = 0;
            cell++;
            if (!g->unit[k])
                continue;
            /* Sharp local change, then the 3x3 neighbourhood, which sees
             * weaker change and slow drifts in brightness. */
            unsigned weight = hb_ramp(g->dev[k], g->unit[k], 24, 48);
            const uint32_t sd = sum[cx].dev + sum[cx + 1].dev + sum[cx + 2].dev;
            const uint32_t su = sum[cx].unit + sum[cx + 1].unit + sum[cx + 2].unit;
            unsigned near = hb_ramp(sd, su, 20, 32);
            if (near < weight) weight = near;
            /* su is the variance of each colour's summed difference, times 4. */
            uint64_t bias = 0;
            for (unsigned c = 0; c < 4; c++)
            {
                const int m = sum[cx].mean[c] + sum[cx + 1].mean[c] + sum[cx + 2].mean[c];
                bias += (uint64_t)((int64_t)m * m) >> 4;
            }
            near = hb_ramp(bias, su, 16 * 6, 16 * 24);
            if (near < weight) weight = near;
            cell[-1] = weight;
            b->cells++;
            b->cells_merged += weight;
        }
    }
}

/* Raised cosine, 0..64. The two halves add up to 64. */
static const uint8_t hb_window[HB_TILE] = {
    0, 0, 1, 2, 3, 4, 6, 8, 10, 13, 16, 19, 22, 25, 28, 31,
    33, 36, 39, 42, 45, 48, 51, 54, 56, 58, 60, 61, 62, 63, 64, 64,
    64, 64, 63, 62, 61, 60, 58, 56, 54, 51, 48, 45, 42, 39, 36, 33,
    31, 28, 25, 22, 19, 16, 13, 10, 8, 6, 4, 3, 2, 1, 0, 0 };

/* Rounded up inverse of n. v * hb_inverse(n) >> 32 is v / n for v < 2^24. */
static inline uint32_t hb_inverse(unsigned n)
{
    static const uint32_t inverse[HB_MAX_FRAMES + 1] = {
#define UP(k) (uint32_t)((UINT64_C(0x100000000) + (k) - 1) / (k))
        0, 0, UP(2), UP(3), UP(4), UP(5), UP(6), UP(7), UP(8), UP(9), UP(10), UP(11),
        UP(12), UP(13), UP(14), UP(15), UP(16) };
#undef UP
    return inverse[n];
}

/* A donor in part of a block. */
struct hb_share
{
    const uint16_t *val;        /* the block's samples */
    int a, c, d, f;             /* cell weights above, above right, below, below right */
    int p, by;                  /* weight * 256 along the current row */
    const struct hb_block *g;
    const uint16_t *own;        /* the donor's own samples under the block, if one clips */
};

/* n pixels of a row, at from the block's start, for up to three donors. */
static inline __attribute__((always_inline)) void hb_share_row(const uint32_t *inverse,
    const struct hb_share *share, unsigned count, unsigned at, const uint16_t *ref, unsigned n, uint16_t *out)
{
    int p0 = share[0].p, p1 = count > 1 ? share[1].p : 0, p2 = count > 2 ? share[2].p : 0;
    const int by0 = share[0].by, by1 = count > 1 ? share[1].by : 0, by2 = count > 2 ? share[2].by : 0;
    const uint16_t *v0 = share[0].val + at, *v1 = count > 1 ? share[1].val + at : 0;
    const uint16_t *v2 = count > 2 ? share[2].val + at : 0;
    for (; n; n--)
    {
        uint32_t w = (uint32_t)p0 >> 8, all = 256 + w, sum = *v0++ * w + ((uint32_t)*ref++ << (HB_OUT_SHIFT + 8));
        p0 += by0;
        if (count > 1) { w = (uint32_t)p1 >> 8; all += w; sum += *v1++ * w; p1 += by1; }
        if (count > 2) { w = (uint32_t)p2 >> 8; all += w; sum += *v2++ * w; p2 += by2; }
        *out++ = (uint32_t)((uint64_t)(sum + all / 2) * inverse[all - 256] >> 32) >> 8;
    }
}

/* The same for any number, with clipped samples and cells outside the
 * picture. ref is the block's start and w its row length. */
static __attribute__((noinline)) void hb_share_row_slow(const uint32_t *inverse, const struct hb_share *share,
    unsigned count, int x, int y, const uint16_t *ref, unsigned w, unsigned white, unsigned n, uint16_t *out)
{
    uint32_t sum[HB_CELL], all[HB_CELL];
    for (unsigned i = 0; i < n; i++)
    {
        all[i] = 256;
        sum[i] = (uint32_t)ref[y * w + x + i] << (HB_OUT_SHIFT + 8);
    }
    for (; count; count--, share++)
        for (unsigned i = 0; i < n; i++)
        {
            const int at = x + i, own = y / HB_CELL * HB_SIDE + at / HB_CELL;
            const uint32_t p = (uint32_t)(share->p + share->by * (int)i) >> 8;
            if (!p || !share->g->unit[own])
                continue;
            /* A clipped sample vetoes its whole Bayer quad. */
            if (share->g->clipped[own])
            {
                const uint16_t *k = ref + (y & ~1) * w + (at & ~1), *q = share->own + (y & ~1) * w + (at & ~1);
                if (k[0] >= white || k[1] >= white || k[w] >= white || k[w + 1] >= white ||
                    q[0] >= white || q[1] >= white || q[w] >= white || q[w + 1] >= white)
                    continue;
            }
            all[i] += p;
            sum[i] += p * share->val[y * HB_STEP + at];
        }
    for (unsigned i = 0; i < n; i++)
        out[i] = (uint32_t)((uint64_t)(sum[i] + all[i] / 2) * inverse[all[i] - 256] >> 32) >> 8;
}

static __attribute__((noinline)) void hb_average_part(const uint16_t *ref, unsigned w, const uint16_t *const *val,
                                                      unsigned n, uint16_t *out, unsigned side, unsigned rows)
{
    hd_average(ref, w, val, n, hb_inverse(n + 1), out, HB_STEP, side, rows);
}

/* The part of a tile over one block, v down and u across, where some donor
 * is merged in part. Weights are bilinear between cell centres, so there are
 * no block edges. */
static inline void hb_average_mixed(const struct hb_burst *b, const struct hb_strip *s,
                                    int x, int v, int u,
                                    const uint16_t cells[][HB_CELLS * HB_CELLS], uint16_t *out)
{
    enum { N = HB_CELLS, HALF = HB_CELL / 2, S = HB_STEP };
    const int w = b->width, col = x / S + u, row = (s->y + S) / S - 1 + v;
    const uint16_t *ref = s->ref + v * S * w + col * S;
    /* Between the same four cell centres. j and i count from the start of the
     * tile, r and e number the cells below and to the right. */
    for (int r = v * N / 2; r <= N / 2 + v * N / 2; r++)
    {
        const int j0 = r > v * N / 2 ? r * HB_CELL - HALF : r * HB_CELL;
        const int j1 = r < N / 2 + v * N / 2 ? r * HB_CELL + HALF : r * HB_CELL;
        const int c0 = r ? r - 1 : 0, c1 = r < N ? r : N - 1;
        for (int e = u * N / 2; e <= N / 2 + u * N / 2; e++)
        {
            const int i0 = e > u * N / 2 ? e * HB_CELL - HALF : e * HB_CELL;
            const int i1 = e < N / 2 + u * N / 2 ? e * HB_CELL + HALF : e * HB_CELL;
            const int e0 = e ? e - 1 : 0, e1 = e < N ? e : N - 1;
            /* The cells of the block in here: one, two or four. */
            const int k0 = (j0 - v * S) / HB_CELL * HB_SIDE + (i0 - u * S) / HB_CELL;
            const int k1 = k0 + ((j1 - 1) / HB_CELL - j0 / HB_CELL) * HB_SIDE;
            const int across = (i1 - 1) / HB_CELL - i0 / HB_CELL;
            struct hb_share share[HB_MAX_FRAMES];
            unsigned count = 0, slow = 0, all = ~0u;
            for (unsigned n = 0; n < s->donors; n++)
            {
                const struct hb_donor *o = &s->donor[n];
                if (!o->rows)
                    continue;
                const uint16_t *cell = cells[n];
                struct hb_share *h = &share[count];
                h->a = cell[c0 * N + e0]; h->c = cell[c0 * N + e1];
                h->d = cell[c1 * N + e0]; h->f = cell[c1 * N + e1];
                if (!(h->a | h->c | h->d | h->f))
                    continue;
                all &= h->a & h->c & h->d & h->f;       /* 256 means in full */
                const struct hb_block *g = h->g = o->block + (row & 1) * (w / S) + col;
                h->val = g->val;
                h->own = o->rows + (row * S + g->dy - o->y) * w + col * S + g->dx;
                if (!g->unit[k0] || !g->unit[k0 + across] || !g->unit[k1] || !g->unit[k1 + across] ||
                    g->clipped[k0] || g->clipped[k0 + across] || g->clipped[k1] || g->clipped[k1 + across])
                    slow = 1;
                count++;
            }
            const int at = i0 - u * S, fx = 2 * i0 + 1 - HB_CELL, rx = fx < 0 ? 0 : fx & (2 * HB_CELL - 1);
            if (all & 256 && !slow)
            {
                const uint16_t *val[HB_MAX_FRAMES];
                const int first = (j0 - v * S) * S + at;
                for (unsigned n = 0; n < count; n++) val[n] = share[n].val + first;
                hb_average_part(ref + (j0 - v * S) * w + at, w, val, count, out + first, i1 - i0, j1 - j0);
                continue;
            }
            for (int j = j0; j < j1; j++)
            {
                const int y = j - v * S, fy = 2 * j + 1 - HB_CELL, ry = fy < 0 ? 0 : fy & (2 * HB_CELL - 1);
                const uint16_t *in = ref + y * w + at;
                uint16_t *to = out + y * S + at;
                for (unsigned n = 0; n < count; n++)
                {
                    struct hb_share *h = &share[n];
                    const int left = h->a * (16 - ry) + h->d * ry, step = h->c * (16 - ry) + h->f * ry - left;
                    h->p = left * 16 + step * rx;
                    h->by = 2 * step;           /* 0 left of the first centre */
                }
                if (slow || count > 3)
                    hb_share_row_slow(s->inverse, share, count, at, y, ref, w, b->white, i1 - i0, to);
                else if (count == 1) hb_share_row(s->inverse, share, 1, y * S + at, in, i1 - i0, to);
                else if (count == 2) hb_share_row(s->inverse, share, 2, y * S + at, in, i1 - i0, to);
                else hb_share_row(s->inverse, share, 3, y * S + at, in, i1 - i0, to);
            }
        }
    }
}

/* Plain average of a block over the reference and the donors in mask. */
static inline void hb_average(const struct hb_burst *b, const struct hb_strip *s, int col, int row,
                              uint32_t mask, uint16_t *out, unsigned stride)
{
    const unsigned w = b->width;
    const uint16_t *val[HB_MAX_FRAMES];
    unsigned n = 0;
    for (; mask; mask &= mask - 1)
        val[n++] = s->donor[__builtin_ctz(mask)].block[(row & 1) * (w / HB_STEP) + col].val;
    hd_average(s->ref + (row * HB_STEP - s->y) * w + col * HB_STEP, w, val, n, hb_inverse(n + 1),
               out, stride, HB_STEP, HB_STEP);
}

/* The lower half of a tile's window, and the rounding of the output. */
static inline void hb_settle(const struct hb_burst *b, struct hb_strip *s, int col, int row)
{
    static uint16_t average[HB_STEP * HB_STEP] __attribute__((aligned(4)));
    struct hb_wait *wait = s->wait + col;
    if (!wait->waits)
        return;
    wait->waits = 0;
    hb_average(b, s, col, row, wait->mask, average, HB_STEP);
    for (int j = 0; j < HB_STEP; j++)
        hd_scale_row(average + j * HB_STEP, hb_window[HB_STEP + j] * HB_TILE,
                     s->carry + j * b->width + col * HB_STEP);
}

/* What one tile leaves for the next: its shifts and its right half. */
struct hb_right
{
    struct hb_part part[2];
    int ready[2];
    int16_t dx[HB_MAX_FRAMES], dy[HB_MAX_FRAMES];
    uint16_t average[2][HB_STEP * HB_STEP] __attribute__((aligned(4)));
};

/* Whether a donor in mask has another shift now. */
static inline int hb_moved(const struct hb_strip *s, uint32_t mask, const int16_t *dx, const int16_t *dy)
{
    for (; mask; mask &= mask - 1)
    {
        const unsigned n = __builtin_ctz(mask);
        if (s->donor[n].dx != dx[n] || s->donor[n].dy != dy[n])
            return 1;
    }
    return 0;
}

/* Blend the tile that ends over this block with the one that starts there, for
 * the upper (v = 0) or lower half of the line of tiles. */
static inline void hb_blend(const struct hb_burst *b, struct hb_strip *s, int col, int row, int v,
                            struct hb_right *last, const struct hb_part *part, const uint16_t *mixed)
{
    static uint16_t own[HB_STEP * HB_STEP] __attribute__((aligned(4)));
    const unsigned w = b->width;
    struct hb_wait *wait = s->wait + col;
    const struct hb_part *before = &last->part[v];
    uint16_t *out = s->out + col * HB_STEP;
    uint32_t *carry = s->carry + col * HB_STEP;
    const int same = before->kind == HB_EVEN && part->kind == HB_EVEN && before->mask == part->mask &&
                     !hb_moved(s, part->mask, last->dx, last->dy);
    if (!v)
    {
        if (same && wait->waits && wait->mask == part->mask)
        {
            /* All four tiles agree. Their windows add up to one. */
            wait->waits = 0;
            hb_average(b, s, col, row, part->mask, out, w);
            return;
        }
        hb_settle(b, s, col, row);
    }
    else if (same)
    {
        wait->waits = 1;
        wait->mask = part->mask;
        for (unsigned n = 0; n < s->donors; n++)
        {
            wait->dx[n] = s->donor[n].dx;
            wait->dy[n] = s->donor[n].dy;
        }
        return;
    }
    if (!last->ready[v])
        hb_average(b, s, col, row, before->mask, last->average[v], HB_STEP);
    if (part->kind == HB_EVEN && !same)
    {
        hb_average(b, s, col, row, part->mask, own, HB_STEP);
        mixed = own;
    }
    if (same)
        mixed = last->average[v];
    for (int j = 0; j < HB_STEP; j++)
    {
        const uint16_t *p = last->average[v] + j * HB_STEP, *q = mixed + j * HB_STEP;
        const unsigned wy = hb_window[v * HB_STEP + j];
        if (v)
            hd_blend_store(p, q, hb_window, wy, carry + j * w);
        else
            hd_blend_finish(p, q, hb_window, wy, carry + j * w, out + j * w);
    }
}

/* Get a donor's rows and 2x2 sums for a line of tiles. 0 on error. */
static inline int hb_open_donor(struct hb_burst *b, struct hb_donor *o, int y)
{
    const int w = b->width, h = b->height;
    o->y = y + b->frame[o->frame].dy - HB_REACH;
    const int d0 = hb_clamp(o->y, 0, h), d1 = hb_clamp(o->y + HB_ROWS, 0, h);
    o->rows = 0;
    if (d1 <= d0)
        return 1;
    const uint16_t *rows = b->borrow(b->context, o->frame, d0, d1 - d0);
    if (!rows)
        return 0;
    HB_TIME(1);
    o->rows = rows - (d0 - o->y) * w;
    if (o->top + 2 * HB_QUAD_ROWS < d1)
    {
        const int from = (d0 - o->top) / 2, to = (d0 - o->y) / 2, kept = (o->end - d0) / 2;
        if (kept > 0)
        {
            hd_copy(o->quads + to * (w / 2), o->quads + from * (w / 2), kept * w);
            hd_copy(o->clipped + to * (w / HB_STEP), o->clipped + from * (w / HB_STEP), kept * (w / HB_STEP));
        }
        o->top = o->y;
    }
    if (o->end < d0) o->end = d0;
    for (; o->end < d1; o->end += 2)
        hb_quad_row(o->rows + (o->end - o->y) * w, w, b->white, b->black, o->quads + (o->end - o->top) / 2 * (w / 2),
                    o->clipped + (o->end - o->top) / 2 * (w / HB_STEP));
    HB_TIME(2);
    return 1;
}

/* Frames must already carry thumbnails. work is hb_work_bytes, 8-aligned.
 * Returns the number of merged frames including the reference, 0 on error. */
static inline unsigned hb_merge(struct hb_burst *b, void *work)
{
    enum { N = HB_CELLS };
    const int w = b->width, h = b->height, blocks = w / HB_STEP;
    const int across = hb_tiles_across(b);
    if (b->count < 2 || b->count > HB_MAX_FRAMES || (w % HB_STEP) || (h % HB_STEP) ||
        w < 640 || h < 480 || b->reference >= b->count || b->white <= b->black || b->white > 16384)
        return 0;
    static struct hb_strip strip;
    static struct hb_right last;
    static uint16_t cells[HB_MAX_FRAMES][N * N];
    static uint16_t mixed[2][HB_STEP * HB_STEP] __attribute__((aligned(4)));
    struct hb_strip *const s = &strip;
    memset(s, 0, sizeof(*s));
    for (unsigned f = 0; f < b->count; f++)
    {
        b->frame[f].used = 0;
        if (f == b->reference)
            continue;
        hb_align_global(b, f);
        const int ok = hb_match_light(b, f, work, (uint16_t *)work + w * 32);
        if (!ok) return 0;
        b->frame[f].used = ok > 0;
        if (ok > 0)
        {
            struct hb_donor *o = &s->donor[s->donors++];
            o->frame = f;
            o->plain = 1;
            for (unsigned c = 0; c < 4; c++)
                if (b->frame[f].gain[c] >= 8192 || (uint64_t)(b->white - b->black) * b->frame[f].gain[c] +
                                                   (uint64_t)b->black * 4096 + 512 >= 1u << 26)
                    o->plain = 0;
        }
    }
    HB_TIME(0);
    /* Lay out the work memory, most aligned first. */
    uint8_t *at = work;
#define TAKE(p, bytes) (p) = (void *)at; at += (bytes)
    for (unsigned n = 0; n < s->donors; n++)
    {
        struct hb_donor *o = &s->donor[n];
        TAKE(o->block, 2 * blocks * sizeof(struct hb_block));
        for (int k = 0; k < 2 * blocks; k++) o->block[k].row = -9;
    }
    TAKE(s->cells, w / HB_CELL * HB_CELLS * sizeof(struct hb_cell));
    TAKE(s->wait, blocks * sizeof(struct hb_wait));
    TAKE(s->best, across * 4);
    TAKE(s->carry, w * HB_STEP * 4);
    TAKE(s->out, w * HB_STEP * 2);
    TAKE(s->ref_quads, w * (HB_TILE / 4));
    for (unsigned n = 0; n < s->donors; n++)
    {
        struct hb_donor *o = &s->donor[n];
        TAKE(o->looks, hb_looks_bytes(b));
        TAKE(o->place, across * 4);
        TAKE(o->quads, HB_QUAD_ROWS * w);
        memset(o->look_row, 0x80, sizeof(o->look_row));
        o->top = b->frame[o->frame].dy - HB_REACH - HB_STEP;
    }
    for (unsigned n = 0; n < s->donors; n++)
    {
        TAKE(s->donor[n].clipped, HB_QUAD_ROWS * blocks);
    }
    static uint32_t inverse[(HB_MAX_FRAMES - 1) * 256 + 1];
    for (unsigned n = 0; n <= s->donors * 256; n++)
        inverse[n] = n ? ((1ull << 40) + 255 + n) / (256 + n) : UINT32_MAX;
    s->inverse = inverse;
#undef TAKE
    b->cells = b->cells_merged = 0;
    memset(s->carry, 0, w * HB_STEP * 4);
    for (int c = 0; c < blocks; c++) s->wait[c].waits = 0;
    for (int y = -HB_STEP; y < h; y += HB_STEP)
    {
        const int r0 = y < 0 ? 0 : y, r1 = y + HB_TILE > h ? h : y + HB_TILE;
        const int row = (y + HB_STEP) / HB_STEP - 1;
        s->y = y;
        s->ref = b->borrow(b->context, b->reference, r0, r1 - r0);
        if (!s->ref)
            return 0;
        s->ref -= (r0 - y) * w;
        HB_TIME(1);
        hd_copy(s->ref_quads, s->ref_quads + w / 2 * (HB_STEP / 4), w * (HB_STEP / 4));
        if (r1 == y + HB_TILE)
        {
            for (int j = HB_STEP; j < HB_TILE; j += 4)
                hb_quad_row(s->ref + j * w, w, b->white, b->black, s->ref_quads + j / 4 * (w / 2), 0);
            hb_scan_reference(b, s, row + 1);
        }
        HB_TIME(2);
        for (unsigned n = 0; n < s->donors; n++)
        {
            struct hb_donor *o = &s->donor[n];
            if (!hb_open_donor(b, o, y))
                return 0;
            if (o->rows)
                hb_look_strip(b, s, o, y);
            HB_TIME(3);
        }
        for (int t = 0; t < across; t++)
        {
            const int x = t * HB_STEP - HB_STEP, col = t - 1;
            if (x >= 0 && x + HB_TILE <= w && y >= 0 && y + HB_TILE <= h)
                hb_open_tile(b, s, x);
            for (unsigned n = 0; n < s->donors; n++)
                if (s->donor[n].rows)
                    hb_align_tile(b, s, &s->donor[n], t, x, y, &s->donor[n].dx, &s->donor[n].dy);
            HB_TIME(4);
            /* Averages put off are due before their blocks change. */
            for (int v = 0; t && v < 2; v++)
                if (row + v >= 0 && row + v < h / HB_STEP && !last.ready[v] &&
                    hb_moved(s, last.part[v].mask, last.dx, last.dy))
                {
                    hb_average(b, s, col, row + v, last.part[v].mask, last.average[v], HB_STEP);
                    last.ready[v] = 1;
                }
            for (int c = col < 0 ? 0 : col; c <= t && c < blocks; c++)
                if (s->wait[c].waits && hb_moved(s, s->wait[c].mask, s->wait[c].dx, s->wait[c].dy))
                    hb_settle(b, s, c, row);
            HB_TIME(7);
            struct hb_part part[2][2] = {{{0, HB_EVEN}, {0, HB_EVEN}}, {{0, HB_EVEN}, {0, HB_EVEN}}};
            for (unsigned n = 0; n < s->donors; n++)
            {
                struct hb_donor *o = &s->donor[n];
                if (!o->rows)
                    continue;
                const struct hb_block *four[4];
                for (int k = 0; k < 4; k++)
                {
                    const int c = col + (k & 1), r = row + (k >> 1);
                    four[k] = &hb_outside;
                    if (c < 0 || c >= blocks || r < 0 || r >= h / HB_STEP)
                        continue;
                    struct hb_block *g = o->block + (r & 1) * blocks + c;
                    hb_scan_block(b, s, o, g, c, r);
                    four[k] = g;
                }
                HB_TIME(5);
                uint16_t *cell = cells[n];
                hb_weigh_tile(b, four, cell);
                /* A quarter sees the cells of its block and one further. */
                for (int k = 0; k < 4; k++)
                {
                    unsigned all = 256, any = 0, clip = 0;
                    for (int j = k / 2 * 3; j < k / 2 * 3 + 5; j++)
                        for (int i = k % 2 * 3; i < k % 2 * 3 + 5; i++)
                        {
                            const unsigned p = cell[j * N + i];
                            all &= p;
                            any |= p;
                            clip |= four[j / HB_SIDE * 2 + i / HB_SIDE]->clipped[j % HB_SIDE * HB_SIDE + i % HB_SIDE];
                        }
                    if (!any)
                        continue;
                    if (all && !clip) part[k / 2][k % 2].mask |= 1u << n;
                    else part[k / 2][k % 2].kind = HB_MIXED;
                }
                HB_TIME(6);
            }
            for (int v = 0; v < 2; v++)
            {
                if (row + v < 0 || row + v >= h / HB_STEP)
                    continue;
                if (col >= 0)
                {
                    if (part[v][0].kind == HB_MIXED)
                        hb_average_mixed(b, s, x, v, 0, (const uint16_t (*)[N * N])cells, mixed[v]);
                    HB_TIME(8);
                    hb_blend(b, s, col, row + v, v, &last, &part[v][0], mixed[v]);
                    HB_TIME(7);
                }
                last.part[v] = part[v][1];
                last.ready[v] = 0;
                if (col + 1 < blocks && part[v][1].kind == HB_MIXED)
                {
                    hb_average_mixed(b, s, x, v, 1, (const uint16_t (*)[N * N])cells, last.average[v]);
                    last.ready[v] = 1;
                    HB_TIME(8);
                }
            }
            for (unsigned n = 0; n < s->donors; n++)
            {
                last.dx[n] = s->donor[n].dx;
                last.dy[n] = s->donor[n].dy;
            }
        }
        if (y >= 0)
        {
            if (!b->write(b->context, y, HB_STEP, s->out))
                return 0;
            HB_TIME(9);
        }
    }
    return s->donors + 1;
}

#endif
