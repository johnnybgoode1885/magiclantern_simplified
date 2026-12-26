/* The quick handheld merge: every shot is added to a running sum in memory.
 *
 * hdrplus_burst.h blends overlapping tiles with soft weights. This one moves
 * whole 64-pixel tiles and takes or leaves cells of 16 pixels, so the sum
 * passes through the processor once per shot. The rules for motion are the
 * same: a cell that differs by more than sensor noise is left out.
 *
 * Integer only. No file, camera or menu code in here. */
#ifndef HDRPLUS_FAST_H
#define HDRPLUS_FAST_H

#include "hdrplus_dsp.h"

enum
{
    /* The sum of up to 4 shots is whole, that of up to 8 is of halves. From
     * 8 on it stays at 4 times the mean, and each shot moves it a little. */
    HQ_WHOLE = 4,
    HQ_HALVES = 8,
    HQ_SHOTS = 100,
    HQ_SMALL = 4,           /* raw pixels per small pixel */
    HQ_TILE = 16,           /* small pixels that move together */
    HQ_PAD = 4,             /* and those around them that help to find the shift */
    HQ_CELL = 4,            /* small pixels taken or left together */
    HQ_COARSE = 4,          /* small pixels per coarse pixel */
    HQ_REACH = 12,          /* coarse pixels the whole picture may move */
    HQ_SPOTS = 192,         /* places where brightness is compared */
    HQ_SPOT = 32,           /* raw pixels */
    HQ_BLOCK = 128,         /* rows that one processor does at a time. No two
                             * blocks share a cache line of what they write */
};

/* Work on blocks, in any order and by more than one processor. crew does all
 * of them before it returns. NULL: one after the other. me is the processor,
 * 0 for the one that called. The others know no libraries: HQ_PART functions
 * call nothing from outside. */
typedef void hq_part_fn(void *work, unsigned block, unsigned me);
#define HQ_PART static __attribute__((noinline, optimize("no-tree-loop-distribute-patterns")))
struct hq_crew { void (*run)(void *context, hq_part_fn *part, const void *work, unsigned bytes, unsigned blocks); void *context; };
enum { HQ_WORK = 1536 };    /* bytes of work at most */

static inline void hq_run(const struct hq_crew *crew, hq_part_fn *part, void *work, unsigned bytes, unsigned blocks)
{
    if (crew)
        crew->run(crew->context, part, work, bytes, blocks);
    else
        for (unsigned i = 0; i < blocks; i++) part(work, i, 0);
}

/* A frame in memory, HQ_PIECE rows in one piece. pitch is a multiple of two
 * samples. */
enum { HQ_PIECE_BITS = 9, HQ_PIECE = 1 << HQ_PIECE_BITS, HQ_PIECES = 9 };
struct hq_frame { uint16_t *piece[HQ_PIECES]; unsigned pitch; };

static inline uint16_t *hq_line(const struct hq_frame *f, unsigned y)
{
    return f->piece[y >> HQ_PIECE_BITS] + (y & (HQ_PIECE - 1)) * f->pitch;
}

/* A shot as Canon's decoder leaves it, borders included. Wide: a halfword a
 * sample, 4 times its value. Else 14 bits a sample without gaps, first sample
 * highest, in little-endian halfwords. Rows are whole words, pitch counts them.
 * The active part begins at column left, even, and row top. */
struct hq_pack { const uint32_t *at; unsigned pitch, left, top; int wide; };

#ifndef HQ_RUN
#define HQ_RUN 1                /* tiles unpacked at once. 2 is fewer instructions, but a fuller cache */
#endif
#define HQ_WIDE (HQ_RUN * 64 + 32)      /* samples a row of them */
#define HQ_TEXT_OF(x) #x
#define HQ_TEXT(x) HQ_TEXT_OF(x)

#if HD_ARM
/* The inner loops. In hq_apart a is packed tightly, and for odd b it begins
 * with the first and the last sample. Then come the pairs from the second on. */
void hdrplus_unpack(const uint32_t *in, uint32_t *out, unsigned groups);
void hdrplus_narrow(const uint16_t *in, uint16_t *out, unsigned groups);
void hdrplus_shrink(const uint16_t *up, const uint16_t *down, uint16_t *out, uint16_t *sum, unsigned cells);
uint32_t hdrplus_coarse_row(const uint16_t *a, const uint16_t *b);
unsigned hdrplus_clipped(const uint16_t *q, unsigned pitch, uint32_t room);
void hdrplus_light(uint16_t *p, uint16_t *end, int gain, int offset);
void hdrplus_tile_12(const uint16_t *a, uint32_t *even, uint32_t *odd, unsigned past, unsigned rows);
void hdrplus_fetch(const uint16_t *q, uint16_t *out, unsigned wide);
void hdrplus_put(const uint16_t *in, uint16_t *a, unsigned pitch);
typedef uint32_t hq_apart_fn(const uint32_t *a, const uint16_t *b, unsigned pitch, unsigned rows, uint32_t most);
hq_apart_fn hdrplus_apart_10even, hdrplus_apart_10odd, hdrplus_apart_12even, hdrplus_apart_12odd;
#include "hdrplus_loops.h"
#endif

/* groups of 16 samples, 4 times their value */
static inline void hq_unpack(const uint32_t *in, unsigned groups, uint32_t *out)
{
#if HD_ARM
    hdrplus_unpack(in, out, groups);
#else
#define HQ_WORD(i) ({ const uint32_t t = in[i]; t >> 16 | t << 16; })
#define HQ_SPLIT(i, v) do { const uint32_t t = v; out[i] = (t >> 12 & 0xfffc) | (t & 0x3fff) << 18; } while (0)
    for (; groups; groups--, in += 7, out += 8)
    {
        uint32_t a = HQ_WORD(0), b = HQ_WORD(1);
        hd_ahead(in + 16);
        HQ_SPLIT(0, a >> 4);
        HQ_SPLIT(1, a << 24 | b >> 8);
        a = HQ_WORD(2);
        HQ_SPLIT(2, b << 20 | a >> 12);
        b = HQ_WORD(3);
        HQ_SPLIT(3, a << 16 | b >> 16);
        a = HQ_WORD(4);
        HQ_SPLIT(4, b << 12 | a >> 20);
        b = HQ_WORD(5);
        HQ_SPLIT(5, a << 8 | b >> 24);
        a = HQ_WORD(6);
        HQ_SPLIT(6, b << 4 | a >> 28);
        HQ_SPLIT(7, a);
    }
#undef HQ_WORD
#undef HQ_SPLIT
#endif
}

/* And their value */
static inline void hq_narrow(const uint16_t *in, uint16_t *out, unsigned groups)
{
#if HD_ARM
    hdrplus_narrow(in, out, groups);
#else
    for (unsigned i = 0; i < 16 * groups; i++) out[i] = in[i] >> 2;
#endif
}

/* 4 times n samples from (x, y) of the active part on, x even against left. If
 * they have to be unpacked, room is for n + 30 samples, word aligned. */
static inline const uint16_t *hq_part(const struct hq_pack *f, int x, int y, unsigned n, uint16_t *room)
{
    const unsigned col = f->left + x, skip = col & 15;
    const uint32_t *const row = f->at + (f->top + y) * f->pitch;
    if (f->wide) return (const uint16_t *)(const void *)row + col;
    hq_unpack(row + col / 16 * 7, (skip + n + 15) / 16, (uint32_t *)(void *)room);
    return room + skip;
}

struct hq_sum
{
    unsigned width, height;                     /* multiples of 64 and 16 */
    unsigned black, white, read_var, shot_gain; /* as in hb_burst */
    struct hq_frame sum;    /* starts as the reference shot */
    uint8_t *shots;         /* how many of them are in each cell, shot_pitch a row: whole cache lines */
    unsigned shot_pitch;
    struct hq_level { uint32_t signal, noise; } *level;     /* of a cell of the reference: 256 times its mean less
                                                             * black, and 256 times the variance of a sample */
    uint16_t *small;        /* the reference, sums of 4x4 samples / 8, below 2^15 */
    uint16_t *other;        /* the same for the shot being added */
    uint16_t *others[2];    /* for two at once. other is one of them */
    uint16_t *coarse[2];    /* both once more, 4x4 small pixels / 8 */
    struct hq_pack fresh;   /* the reference, until the first pass takes it into sum */
    int spot[HQ_SPOTS][4];  /* the reference's brightness, per colour. -1: clipped */
    int dx, dy, light[4];   /* of the last shot, light 65536 = the same */
    struct hq_best { uint32_t cost; int dx, spare[6]; } *best;      /* for each dy, a cache line each */
    const struct hq_crew *crew;
};

/* Of an odd number the last one is halved, so that two processors end together. */
static inline unsigned hq_blocks(const struct hq_sum *s)
{
    const unsigned n = (s->height + HQ_BLOCK - 1) / HQ_BLOCK;
    return n + (n & 1 && !(s->height % HQ_BLOCK));
}
static inline unsigned hq_block_begin(const struct hq_sum *s, unsigned block)
{
    const unsigned at = block * HQ_BLOCK;
    return at < s->height ? at : at == s->height && block < hq_blocks(s) ? at - HQ_BLOCK / 2 : s->height;
}
static inline unsigned hq_block_end(const struct hq_sum *s, unsigned block) { return hq_block_begin(s, block + 1); }

static inline unsigned hq_work_bytes(unsigned w, unsigned h)
{
    return w / 4 * (h / 4) * 2 * 3 + w / 16 * (h / 16) * 2 * 2 + ((w / 16 + 31) & ~31u) * (h / 16) + w / 16 * (h / 16) * sizeof(struct hq_level) +
           (2 * HQ_REACH + 1) * sizeof(struct hq_best) + 64;
}

/* work is at a cache line */
static inline void hq_use(struct hq_sum *s, void *work)
{
    const unsigned w = s->width, h = s->height;
    s->small = work;
    s->other = s->small + w / 4 * (h / 4);
    s->others[0] = s->other;
    s->others[1] = s->other + w / 4 * (h / 4);
    s->coarse[0] = s->others[1] + w / 4 * (h / 4);
    s->coarse[1] = s->coarse[0] + w / 16 * (h / 16);
    s->shots = (uint8_t *)(((uintptr_t)(s->coarse[1] + w / 16 * (h / 16)) + 31) & ~(uintptr_t)31);
    s->shot_pitch = (w / 16 + 31) & ~31u;
    s->best = (struct hq_best *)(void *)(s->shots + s->shot_pitch * (h / 16));
    s->level = (struct hq_level *)(void *)(s->best + 2 * HQ_REACH + 1);
}

/* Sums of 4x4 samples / 8, and of 4x4 of those / 8. The upper two rows of
 * four stand for all: half the reading, and the shots are found as well. The
 * samples come 4 times as large. */
static inline void hq_shrink_rows(const uint16_t *up, const uint16_t *down, unsigned cells, uint16_t *out, uint16_t *sum)
{
#if HD_ARM
    hdrplus_shrink(up, down, out, sum, cells);
#else
    const hd_pair *a = hd_pairs(up), *b = hd_pairs(down);
    for (unsigned x = 0; x < cells; x++)
    {
        unsigned all = 0;
        for (unsigned i = 0; i < 4; i++, a += 2, b += 2)
        {
            const uint32_t p = (a[0] >> 2) + (b[0] >> 2), q = (a[1] >> 2) + (b[1] >> 2);
            const uint32_t t = ((p & 0xffff) + (p >> 16) + (q & 0xffff) + (q >> 16)) >> 2;
            *out++ = t;
            all += t;
        }
        *sum++ += all >> 3;     /* four rows of it stay below 65536 */
    }
#endif
}

/* The shot's small copies. With levels, for the reference. */
struct hq_shrink { const struct hq_sum *s; const struct hq_pack *shot; uint16_t *small, *coarse; int levels; };

HQ_PART void hq_shrink_part(void *work, unsigned block, unsigned me)
{
    enum { PART = 224 };
    const struct hq_shrink *k = work;
    const struct hq_sum *s = k->s;
    const unsigned w = s->width, end = hq_block_end(s, block), rows = 2;
    uint16_t room[2][PART + 32] __attribute__((aligned(32)));
    for (unsigned y = hq_block_begin(s, block); y < end; y += 4)
    {
        uint16_t *const small = k->small + y / 4 * (w / 4), *const coarse = k->coarse + y / 16 * (w / 16);
        for (unsigned x = 0; !(y & 15) && x < w / 16; x++) coarse[x] = 0;
        if (k->shot->wide)
        {
            const uint16_t *up = hq_part(k->shot, 0, y, w, NULL);
            hq_shrink_rows(up, up + 2 * k->shot->pitch, w / 16, small, coarse);
        }
        else for (unsigned x = 0; x < w; x += PART)
        {
            const unsigned n = w - x < PART ? w - x : PART;
            const uint16_t *row[2];
            for (unsigned j = 0; j < rows; j++)
            {
                row[j] = hq_part(k->shot, x, y + j, n, room[j]);
            }
            hq_shrink_rows(row[0], row[1], n / 16, small + x / 4, coarse + x / 16);
        }
        for (unsigned x = 0; k->levels && (y & 15) == 12 && x < w / 16; x++)
        {
            const uint16_t *near = small - 3 * (w / 4) + x * 4;
            int signal = -256 * (int)s->black;
            for (int j = 0; j < 4; j++, near += w / 4) signal += 8 * (near[0] + near[1] + near[2] + near[3]);
            if (signal < 0) signal = 0;
            s->level[y / 16 * (w / 16) + x] = (struct hq_level){ signal, 16 * s->read_var + (uint32_t)((uint64_t)signal * s->shot_gain >> 12) };
        }
    }
}

/* Brightness of each spot and colour, black taken off. */
static inline int hq_spot(const struct hq_sum *s, const struct hq_pack *shot, unsigned k, int dx, int dy, int sum[4])
{
    const int w = s->width, h = s->height;
    const int x = ((w - HQ_SPOT) * (int)(k % 16 + 1) / 17 & ~1) + dx, y = ((h - HQ_SPOT) * (int)(k / 16 + 1) / 13 & ~1) + dy;
    uint32_t bright = 0;
    sum[0] = sum[1] = sum[2] = sum[3] = -(int)s->black * (HQ_SPOT * HQ_SPOT / 4);
    if (x < 0 || y < 0 || x + HQ_SPOT > w || y + HQ_SPOT > h)
        return 0;
    for (int j = 0; j < HQ_SPOT; j++)
    {
        uint16_t room[HQ_SPOT + 32] __attribute__((aligned(4)));
        const hd_pair *p = hd_pairs(shot ? hq_part(shot, x, y + j, HQ_SPOT, room) : hq_line(&s->sum, y + j) + x);
        const int by = shot ? 2 : 0;
        int even = 0, odd = 0;
        for (int i = 0; i < HQ_SPOT / 2; i++)
        {
            const uint32_t v = p[i] >> by;
            bright |= v + (0x8000 - s->white) * 0x10001u;
            even += v & 0xffff;
            odd += v >> 16;
        }
        sum[(j & 1) * 2] += even;
        sum[(j & 1) * 2 + 1] += odd;
    }
    return !(bright & 0x80008000u);
}

static inline int hq_abs(int v) { return v < 0 ? -v : v; }

static inline unsigned hq_root(uint32_t v)
{
    unsigned r = 0;
    for (uint32_t bit = 1u << 15; bit; bit >>= 1)
        if ((r + bit) * (r + bit) <= v) r += bit;
    return r;
}

/* With the reference. */
static inline void hq_begin(struct hq_sum *s, const struct hq_pack *shot)
{
    memset(s->shots, 1, s->shot_pitch * (s->height / 16));
    s->fresh = *shot;
    struct hq_shrink work = { s, shot, s->small, s->coarse[0], 1 };
    hq_run(s->crew, hq_shrink_part, &work, sizeof(work), hq_blocks(s));
    for (unsigned k = 0; k < HQ_SPOTS; k++)
        if (!hq_spot(s, shot, k, 0, 0, s->spot[k]))
            s->spot[k][0] = -1;
}

/* How the shot differs if it is moved by so many coarse pixels, at least most if it is more */
static inline uint32_t hq_apart(const struct hq_sum *s, int dx, int dy, uint32_t most)
{
    const int w = s->width / 16, h = s->height / 16, n = (w - 2 * HQ_REACH) / 2 & ~1;
    uint32_t cost = 0;
    for (int y = HQ_REACH; y < h - HQ_REACH && cost < most; y += 3)
    {
        const uint16_t *a = s->coarse[0] + y * w + HQ_REACH, *b = s->coarse[1] + (y + dy) * w + HQ_REACH + dx;
        for (int i = 0; i < n * 2; i += 2) cost += hq_abs(a[i] - b[i]);
    }
    return cost;
}

struct hq_find { const struct hq_sum *s; uint32_t most; };

/* Coarse samples can exceed 32767. Use full-width differences here. */
static inline uint32_t hq_coarse_row(const uint16_t *a, const uint16_t *b, int n)
{
#if HD_ARM
    if (n == 198) return hdrplus_coarse_row(a, b);
#endif
    uint32_t sum = 0;
    for (int i = 0; i < n * 2; i += 2) sum += hq_abs(a[i] - b[i]);
    return sum;
}

HQ_PART void hq_find_part(void *work, unsigned block, unsigned me)
{
    const struct hq_find *k = work;
    const struct hq_sum *s = k->s;
    const int w = s->width / 16, h = s->height / 16, dy = (int)block - HQ_REACH;
    const int n = (w - 2 * HQ_REACH) / 2 & ~1;
    enum { SHIFTS = 2 * HQ_REACH + 1 };
    uint32_t cost[SHIFTS];
    int active[SHIFTS], count = SHIFTS;
    for (int i = 0; i < SHIFTS; i++) cost[i] = 0, active[i] = i;
    /* Keep both rows hot across all horizontal shifts. Partial SADs
     * cannot decrease. Keep the original dx order for equal costs. */
    for (int y = HQ_REACH; count && k->most && y < h - HQ_REACH; y += 3)
    {
        const uint16_t *a = s->coarse[0] + y * w + HQ_REACH;
        const uint16_t *b = s->coarse[1] + (y + dy) * w;
        int left = 0;
        for (int j = 0; j < count; j++)
        {
            const int i = active[j];
            cost[i] += hq_coarse_row(a, b + i, n);
            if (cost[i] < k->most) active[left++] = i;
        }
        count = left;
    }
    struct hq_best best;
    best.cost = k->most;
    best.dx = 0;
    for (int i = 0; i < SHIFTS; i++)
    {
        if (cost[i] >= best.cost) continue;
        best.cost = cost[i];
        best.dx = i - HQ_REACH;
    }
    k->s->best[block].cost = best.cost;
    k->s->best[block].dx = best.dx;
}

/* The shift of the whole picture, in small pixels. */
static inline void hq_find(struct hq_sum *s)
{
    /* No shift, and that of the shot before: they are often near, and end the
     * others early. */
    const uint32_t none = hq_apart(s, 0, 0, UINT32_MAX), last = hq_apart(s, s->dx / HQ_COARSE, s->dy / HQ_COARSE, none);
    struct hq_find k = { s, last < none ? last + 1 : none };
    hq_run(s->crew, hq_find_part, &k, sizeof(k), 2 * HQ_REACH + 1);
    uint32_t best = none;
    s->dx = s->dy = 0;
    for (int i = 0; i <= 2 * HQ_REACH; i++)
    {
        if (s->best[i].cost >= k.most || s->best[i].cost >= best) continue;
        best = s->best[i].cost;
        s->dx = s->best[i].dx * HQ_COARSE;
        s->dy = (i - HQ_REACH) * HQ_COARSE;
    }
}

/* Lamps flicker. Match each colour by the median of the spots. Returns 0 if
 * this is another exposure. */
static inline int hq_match(struct hq_sum *s, const struct hq_pack *f)
{
    uint32_t ratio[4][HQ_SPOTS];
    unsigned n = 0;
    for (unsigned k = 0; k < HQ_SPOTS; k++)
    {
        int sum[4], good = s->spot[k][0] >= 0 && hq_spot(s, f, k, s->dx * HQ_SMALL, s->dy * HQ_SMALL, sum);
        for (int c = 0; good && c < 4; c++) good = s->spot[k][c] > 32 * 256 && sum[c] > 32 * 256;
        for (int c = 0; good && c < 4; c++) ratio[c][n] = (uint32_t)(((uint64_t)s->spot[k][c] << 16) / (unsigned)sum[c]);
        n += good;
    }
    for (int c = 0; c < 4; c++)
    {
        uint32_t lo = 0, hi = 1u << 18;
        s->light[c] = 65536;
        if (n < 12) continue;
        while (lo < hi)
        {
            const uint32_t mid = (lo + hi) / 2;
            unsigned below = 0;
            for (unsigned i = 0; i < n; i++) below += ratio[c][i] <= mid;
            if (below > n / 2) hi = mid; else lo = mid + 1;
        }
        if (lo < 49152 || lo > 87381) return 0;     /* more than 1/3 stop */
        if (hq_abs((int)lo - 65536) > 96) s->light[c] = lo;     /* steady light needs no rounding */
    }
    return 1;
}

/* A tile of the reference and its surroundings, every other row, in the two
 * orders that a shot's pairs come in. */
enum { HQ_AREA = (HQ_TILE + 2 * HQ_PAD) / 2 };
struct hq_tile { uint32_t even[HQ_AREA * HQ_AREA], odd[HQ_AREA * HQ_AREA]; };

static inline void hq_tile(struct hq_tile *t, const uint16_t *a, unsigned w, unsigned pairs, unsigned rows)
{
    uint32_t *even = t->even, *odd = t->odd;
#if HD_ARM
    if (pairs == 12)
    {
        hdrplus_tile_12(a, even, odd, 4 * w - 48, rows);
        return;
    }
#endif
    for (; rows; rows--, a += 2 * w)
    {
        const hd_pair *p = hd_pairs(a);
        uint32_t v = *p++;
        *even++ = v;
        *odd++ = hd_pack(v, p[pairs - 2] >> 16);
        for (unsigned i = 1; i < pairs; i++)
        {
            const uint32_t before = v;
            *even++ = v = *p++;
            *odd++ = before >> 16 | v << 16;
        }
    }
}

/* Its difference to b, pairs even. Above most it may stop early. */
static inline uint32_t hq_cost(const struct hq_tile *t, const uint16_t *b, unsigned w, unsigned pairs, unsigned rows, uint32_t most)
{
    const int odd = (uintptr_t)b >> 1 & 1;
    const uint32_t *a = odd ? t->odd : t->even;
#if HD_ARM
    if (pairs == 12) return (odd ? hdrplus_apart_12odd : hdrplus_apart_12even)(a, b, 4 * w, rows, most);
    if (pairs == 10) return (odd ? hdrplus_apart_10odd : hdrplus_apart_10even)(a, b, 4 * w, rows, most);
#endif
    uint32_t sum = 0;
    for (; rows && sum <= most; rows--, b += 2 * w)
    {
        const hd_pair *q = hd_pairs(b + odd);
        if (odd) sum = hd_sad(sum, *a++, hd_pack(b[0], b[2 * pairs - 1]));
        for (unsigned i = odd; i < pairs; i++) sum = hd_sad(sum, *a++, *q++);
    }
    return sum;
}

/* What adding needs to know of a shot */
struct hq_one
{
    struct hq_pack f;
    const uint16_t *other;
    int dx, dy, light[2][4], lit, mean;
    uint32_t offset[2][2][4], order[2][16], rows[8];
};

/* The shift of one tile in raw pixels, even. It starts from the tiles before
 * and walks downhill. Without detail it stays with the whole picture. */
static inline void hq_track(const struct hq_sum *s, const struct hq_one *o, int tx, int ty, const int16_t left[2], const int16_t (*above)[2],
                            int16_t found[2], int raw[2])
{
    const int w = s->width / 4, h = s->height / 4, across = s->width / 64;
    int x0 = tx * HQ_TILE - HQ_PAD, x1 = (tx + 1) * HQ_TILE + HQ_PAD, y0 = ty * HQ_TILE - HQ_PAD, y1 = (ty + 1) * HQ_TILE + HQ_PAD;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > w) x1 = w;
    if (y1 > h) y1 = h;
    const uint16_t *b = o->other + y0 * w + x0;
    struct hq_tile tile;
    hq_tile(&tile, s->small + y0 * w + x0, w, (x1 - x0) / 2, (y1 - y0) / 2);
    /* What each step away from the whole picture's shift must gain: half of
     * what noise does to the cost. */
    const int level = s->coarse[0][(ty * 4 + 2) * (w / 4) + tx * 4 + 2] / 4 - (int)s->black;
    const uint32_t var = s->read_var / 16 + (level > 0 ? (uint32_t)((uint64_t)level * s->shot_gain >> 12) : 0);
    const int rein = 7 * hq_root(4 * var) / 4 + 1;
    uint32_t best = UINT32_MAX, plain = UINT32_MAX, near[4] = { UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX };
    int bx = o->dx, by = o->dy;
#define HQ_TRY(x, y, most) (x0 + (x) < 0 || y0 + (y) < 0 || x1 + (x) > w || y1 + (y) > h ? UINT32_MAX : \
                        hq_cost(&tile, b + (y) * w + (x), w, (x1 - x0) / 2, (y1 - y0) / 2, most))
    struct { int16_t x, y; uint32_t cost; } known[64];
    unsigned n = 0;
#define HQ_REIN(x, y) (rein * (unsigned)(hq_abs((x) - o->dx) + hq_abs((y) - o->dy)))
    const int16_t whole[2] = { o->dx, o->dy };
    const int16_t *from[4] = { whole, left, above[tx], above[tx + 1 < across ? tx + 1 : tx] };
    for (int k = 0; k < 4; k++)
    {
        int seen = 0;
        for (int i = 0; i < k; i++) seen |= from[i][0] == from[k][0] && from[i][1] == from[k][1];
        if (seen) continue;
        const uint32_t c = HQ_TRY(from[k][0], from[k][1], best);
        if (c <= best && n < 64)
        {
            known[n].x = from[k][0];
            known[n].y = from[k][1];
            known[n++].cost = c;
        }
        if (c != UINT32_MAX && c + HQ_REIN(from[k][0], from[k][1]) < best)
        {
            plain = c;
            best = c + HQ_REIN(from[k][0], from[k][1]);
            bx = from[k][0];
            by = from[k][1];
        }
    }
    int settled = 0;
    for (int step = 0; best != UINT32_MAX && !settled && step < 12; step++)
    {
        const int cx = bx, cy = by;
        settled = 1;
        for (int k = 0; k < 4; k++)
        {
            const int dx = cx + (k == 1) - (k == 0), dy = cy + (k == 3) - (k == 2);
            unsigned i = 0;
            while (i < n && (known[i].x != dx || known[i].y != dy)) i++;
            if (i == n)
            {
                if (n == 64) i = --n;
                known[n].x = dx;
                known[n].y = dy;
                known[n++].cost = HQ_TRY(dx, dy, UINT32_MAX);
            }
            near[k] = known[i].cost;
            if (near[k] != UINT32_MAX && near[k] + HQ_REIN(dx, dy) < best)
            {
                best = near[k] + HQ_REIN(dx, dy);
                plain = near[k];
                settled = 0;
                bx = dx;
                by = dy;
            }
        }
    }
    found[0] = bx;
    found[1] = by;
    raw[0] = bx * HQ_SMALL;
    raw[1] = by * HQ_SMALL;
    /* Half a small pixel further if the cost rises half as much that way. */
    for (int k = 0; settled && k < 2; k++)
    {
        const uint32_t p = near[2 * k], q = near[2 * k + 1];
        if (p == UINT32_MAX || q == UINT32_MAX) continue;
        const int lo = (int)((p < q ? p : q) - plain), hi = (int)((p < q ? q : p) - plain);
        if (hi > 4 * rein && lo * 2 <= hi) raw[k] += p < q ? -2 : 2;
    }
}

#if !HD_ARM
/* One row of a cell: 16 samples in the reference's light to val, and how they
 * differ from the n shots before: the sum less n times the sample, half of it
 * from 3 on. gain and offset halve the sample while the sum is of halves. */
static inline void hq_row(const uint16_t *a, const uint16_t *q, uint16_t *val, unsigned n, const int gain[2],
                          uint32_t offset, uint32_t room, uint32_t *dev, uint32_t *bright, int bias[2])
{
    uint32_t square = *dev, clip = *bright, row = 0;
    for (unsigned i = 0; i < 8; i++)
    {
        const uint32_t p = hd_pairs(a)[i], d = hd_pairs(q)[i];
        clip |= hd_add2(d, room);
        const int lo = hd_saturate((int16_t)(((int64_t)gain[0] * (int16_t)d >> 16) + (int16_t)offset), 0, 16383);
        const int hi = hd_saturate((int16_t)(((int64_t)gain[1] * (int16_t)(d >> 16) >> 16) + (int16_t)(offset >> 16)), 0, 16383);
        ((hd_pair *)(void *)val)[i] = hd_pack(lo, hi);
        const int times = n < HQ_HALVES ? n : 4, less = n > 2;
        const int e0 = hd_saturate(((int)(p & 0xffff) - times * lo) >> less, -2048, 2047);
        const int e1 = hd_saturate(((int)(p >> 16) - times * hi) >> less, -2048, 2047);
        square += e0 * e0 + e1 * e1;
        row = hd_add2(row, hd_pack(e0, e1));
    }
    *dev = square;
    *bright = clip;
    bias[0] += (int16_t)row;
    bias[1] += (int16_t)(row >> 16);
}
#endif

/* A cell of 4 times the mean of 8 shots or more, or of the sum of 4, against one
 * more shot. val gets half of what is above 4 times the sample. Or, with half,
 * the first shot too many is added on the way: from now on the sum is of halves,
 * with every other pair of rows rounded up, and val gets what was there before.
 * Stops when dev passes limit and returns the rows done. The assembler knows
 * the order of these. */
struct hq_look
{
    uint16_t *a;
    const uint16_t *q;          /* the sum or mean, and 4 times the shot */
    uint32_t *val;              /* 8 words a row */
    uint32_t pitch;             /* of the mean, in bytes */
    uint32_t limit;
    const uint32_t *offset;     /* 8, by rows */
    uint32_t room;
    int far;                    /* bytes from row 14 to the top of the next cell */
    int gain[2][2];             /* even and odd rows, 65536 = 1 */
    int bias[4];
    uint32_t dev, bright;       /* out. bright: all of q or-ed, with clip samples plus room */
    uint32_t wide;              /* of q, in bytes */
    int past;                   /* as far, for q */
};

#if HD_ARM
_Static_assert(__builtin_offsetof(struct hq_look, far) == 28 && __builtin_offsetof(struct hq_look, past) == 76, "");
typedef unsigned hq_look_fn(struct hq_look *);
hq_look_fn hdrplus_look_00, hdrplus_look_01, hdrplus_look_10, hdrplus_look_11,
           hdrplus_halve_00, hdrplus_halve_01, hdrplus_halve_10, hdrplus_halve_11;
uint32_t hdrplus_move(uint16_t *a, const uint32_t *val, unsigned pitch, int part, uint32_t random);
#endif

static inline unsigned hq_look(struct hq_look *t, int half, int lit, int clip)
{
#if HD_ARM
    if (half) return lit ? clip ? hdrplus_halve_11(t) : hdrplus_halve_10(t) : clip ? hdrplus_halve_01(t) : hdrplus_halve_00(t);
    return lit ? clip ? hdrplus_look_11(t) : hdrplus_look_10(t) : clip ? hdrplus_look_01(t) : hdrplus_look_00(t);
#else
    unsigned j;
    t->dev = t->bright = 0;
    for (j = 0; j < 16 && t->dev <= t->limit; j++)
    {
        hd_pair *const p = (hd_pair *)(void *)((uint8_t *)t->a + j * t->pitch);
        const hd_pair *const q = (const hd_pair *)(const void *)((const uint8_t *)t->q + j * t->wide);
        const int *const gain = t->gain[j & 1];
        const uint32_t offset = t->offset[j & 7];
        for (unsigned i = 0; i < 8; i++)
        {
            t->bright |= clip ? hd_add2(q[i] >> 2, t->room) : q[i];
            int e[2], less[2], v[2];
            for (int c = 0; c < 2; c++)
            {
                const int d = q[i] >> (16 * c + 2) & 0x3fff, m = p[i] >> 16 * c & 0xffff;
                v[c] = lit ? hd_saturate((int16_t)(((int64_t)gain[c] * d >> 16) + (int16_t)(offset >> 16 * c)), 0, 16383) : d;
                less[c] = (m - 4 * v[c]) >> 1;
                e[c] = hd_saturate(less[c], -2048, 2047);
                t->dev += e[c] * e[c];
                t->bias[(j & 1) * 2 + c] += e[c];
            }
            t->val[j * 8 + i] = half ? p[i] : hd_pack(less[0], less[1]);
            if (half) p[i] = hd_mean2(p[i], hd_pack(v[0], v[1]) + (j & 2 ? 0x00010001 : 0));
        }
    }
    return j;
#endif
}

/* Move the mean of n shots towards the one looked at, by part = 131072 / (n + 1).
 * Rounding is random, or small steps would never count. */
static inline void hq_put_mean(uint16_t *a, const uint32_t *val, unsigned pitch, int part, uint32_t *random)
{
#if HD_ARM
    *random = hdrplus_move(a, val, 2 * pitch, part, *random);
#else
    uint32_t seed = *random;
    for (unsigned j = 0; j < 16; j++, a += pitch, val += 8)
    {
        hd_pair *p = (hd_pair *)(void *)a;
        for (unsigned i = 0; i < 8; i++)
        {
            seed = seed * 1664525 + 1013904223;
            const int lo = hd_mla_lo(val[i], part, seed >> 16), hi = hd_mla_hi(val[i], (uint32_t)part << 16, seed & 0xffff);
            p[i] = hd_sub2(p[i], hd_pack(lo >> 16, hi >> 16));
        }
    }
    *random = seed;
#endif
}

/* A cell at once, for sums that grow by plain adding: compare and add in one
 * go, two rows of the same colours at a time, in the order 0 2 1 3 4 6 5 7 ..
 * It stops when dev passes limit. A cell that is turned down after all is
 * taken back by a second call. */
struct hq_step
{
    uint16_t *a;                /* the sum */
    const uint16_t *q;          /* 4 times the shot */
    uint32_t pitch;             /* of the sum, in bytes */
    uint32_t limit;
    const uint32_t *offset;     /* 16, in the order of the rows */
    int gain[2][2];             /* even and odd rows, 65536 = 1 */
    int bias[4];                /* out: as in hq_row */
    uint32_t bright, dev;       /* out. bright: all of q, or-ed */
    uint32_t pairs;             /* of rows to do, 8 for all */
    const uint16_t *next_q;     /* what comes after this cell, to be loaded ahead */
    const uint16_t *next;
    uint32_t wide;              /* of q, in bytes */
};

#if HD_ARM
#define HQ_STEPS(X) \
    X(5, 0, 0) X(5, 0, 1) X(6, 0, 0) X(6, 0, 1) X(7, 0, 0) X(7, 0, 1) \
    X(1, 0, 0) X(1, 0, 1) X(1, 1, 0) X(1, 1, 1) X(2, 0, 0) X(2, 0, 1) X(2, 1, 0) X(2, 1, 1) \
    X(3, 0, 0) X(3, 0, 1) X(3, 1, 0) X(3, 1, 1) X(5, 1, 0) X(5, 1, 1) X(6, 1, 0) X(6, 1, 1) \
    X(7, 1, 0) X(7, 1, 1) X(0, 0, 0) X(0, 1, 0)
#define HQ_STEP_NAME(n, lit, clip) unsigned hdrplus_step_##n##lit##clip(struct hq_step *);  /* pairs of rows done */
HQ_STEPS(HQ_STEP_NAME)

/* n 0 to take back */
static inline unsigned hq_step(struct hq_step *t, unsigned n, int lit, int clip)
{
#define HQ_STEP_CASE(n, lit, clip) case n * 4 + lit * 2 + clip: return hdrplus_step_##n##lit##clip(t);
    switch (n * 4 + lit * 2 + clip) { HQ_STEPS(HQ_STEP_CASE) }
#undef HQ_STEP_CASE
    return 0;
}
#undef HQ_STEP_NAME
#undef HQ_STEPS
#else
static inline unsigned hq_step(struct hq_step *t, unsigned n, int lit, int clip)
{
    unsigned k = 0;
    t->dev = t->bright = 0;
    do
        for (unsigned i = 0; i < 2; i++)
        {
            const unsigned j = k / 2 * 4 + k % 2 + 2 * i;
            uint16_t val[16], plain[16];
            hq_narrow((const uint16_t *)(const void *)((const uint8_t *)t->q + j * t->wide), plain, 1);
            uint32_t dev = 0, bright = 0;
            int bias[2] = { 0 };
            hd_pair *a = (hd_pair *)(void *)((uint8_t *)t->a + j * t->pitch);
            hq_row((uint16_t *)(void *)a, plain, val, n, t->gain[k & 1], t->offset[2 * k + i], 0, &dev, &bright, bias);
            for (unsigned x = 0; x < 8; x++) a[x] = n ? hd_add2(a[x], hd_pairs(val)[x]) : hd_sub2(a[x], hd_pairs(val)[x]);
            if (!n) continue;
            t->dev += dev;
            if (clip) t->bright |= bright << 2;
            t->bias[(k & 1) * 2] += bias[0];
            t->bias[(k & 1) * 2 + 1] += bias[1];
        }
    while (++k < t->pairs && t->dev <= t->limit);
    return k;
}
#endif

/* rows of 16 samples of the mean of n shots, times 4. Pitches in samples. */
static inline void hq_mean_cell(const uint16_t *a, unsigned pitch, unsigned n, uint16_t *out, unsigned wide, unsigned rows)
{
    static const uint32_t part[8] = { 0, 0, 0, 87381, 0, 104857, 87381, 74898 };
    for (; rows; rows--, a += pitch, out += wide)
    {
        const hd_pair *p = hd_pairs(a);
        hd_pair *to = (hd_pair *)(void *)out;
        switch (n)
        {
        case 1: for (unsigned i = 0; i < 8; i++) to[i] = p[i] << 2; break;
        case 2: for (unsigned i = 0; i < 8; i++) to[i] = p[i] << 1; break;
        case 3: case 5: case 6: case 7:
            /* 4 / n, or 8 / n for halves. The products just fit. */
            for (unsigned i = 0; i < 8; i++)
            {
                const uint32_t lo = (p[i] & 0xffff) * part[n], hi = (p[i] >> 16) * part[n];
#if HD_ARM
                uint32_t both;
                asm ("pkhtb %0, %1, %2, asr #16" : "=r" (both) : "r" (hi), "r" (lo));
                to[i] = both;
#else
                to[i] = hd_pack(lo >> 16, hi >> 16);
#endif
            }
            break;
        default: hd_lines(to, p, 1);    /* 4, and 8 on */
        }
    }
}

/* Rows y..y+count of the mean, times 4. */
static inline void hq_mean(const struct hq_sum *s, unsigned y, unsigned count, uint16_t *out)
{
    const unsigned w = s->width;
    for (unsigned j = y; j < y + count; j++, out += w)
    {
        const uint16_t *line = hq_line(&s->sum, j);
        const uint8_t *shots = s->shots + j / 16 * s->shot_pitch;
        for (unsigned x = 0; x < w; x += 16)
        {
            hd_ahead(line + x + 32);
            hq_mean_cell(line + x, 0, *shots++, out + x, 0, 1);
        }
    }
}

/* While the last shot is added, the sum becomes 4 times the mean. Told when a
 * block of it is done. */
struct hq_out { void (*full)(void *context, unsigned block, unsigned me); void *context; };

struct hq_add
{
    struct hq_sum *s;
    const struct hq_out *out;
    uint32_t room;
    unsigned count;
    struct hq_one one[2];   /* added in this order, cell by cell, as if one after the other */
    int way[HQ_SHOTS];      /* 131072 / (n + 1): how far one more shot moves a mean of n */
};

_Static_assert(sizeof(struct hq_add) <= HQ_WORK, "");

/* The small copy in the reference's light */
HQ_PART void hq_light_part(void *work, unsigned block, unsigned me)
{
    const struct hq_light { const struct hq_sum *s; int mean; } *k = work;
    const struct hq_sum *s = k->s;
    const unsigned row = s->width / 4;
    uint16_t *p = s->other + hq_block_begin(s, block) / 4 * row, *const end = s->other + hq_block_end(s, block) / 4 * row;
    const int offset = (int)(2 * s->black * (65536 - k->mean) + 32768) >> 16;
#if HD_ARM
    hdrplus_light(p, end, k->mean, offset);
#else
    for (; p < end; p++) *p = hd_saturate((*p * (int64_t)k->mean >> 16) + offset, 0, 32767);
#endif
}

/* q is a multiple of four in both lanes. For white <= 0x8000 each
 * lane adds at most 0x3fff + 0x8000, so a single ADD suffices. */
static inline int hq_clipped(const uint16_t *q, unsigned wide, uint32_t room)
{
#if HD_ARM
    return hdrplus_clipped(q, 2 * wide, room) != 0;
#else
    for (unsigned j = 0; j < 16; j++)
    {
        const hd_pair *p = hd_pairs(q + j * wide);
        uint32_t bits = 0;
        for (unsigned i = 0; i < 8; i++) bits |= room + (p[i] >> 2);
        if (bits & 0x80008000u) return 1;
    }
    return 0;
#endif
}

/* One shot in hq_add_part */
struct hq_each
{
    struct hq_step steps[2];
    struct hq_look look;
    const uint16_t *from;       /* its cells of this tile */
    unsigned wide;              /* samples a row */
    uint32_t random;
    int run, first, end, lit;   /* cells of this tile that the shot has whole */
};

/* What all cells need. Counting shots writes bytes, which may be anything to
 * the compiler: it would load all of this again from s for every cell. */
struct hq_same { uint32_t sure, glare, room; int dim; unsigned pitch; const int *way; };

/* A cell of the sum and one shot. next and next_q come after this one. */
static inline __attribute__((always_inline)) void hq_cell(const struct hq_same *k, struct hq_each *e, uint8_t *count,
    const struct hq_level *level, uint16_t *a, const uint16_t *q, const uint16_t *next, const uint16_t *next_q)
{
    const unsigned n = *count;
    if (n >= HQ_SHOTS)
        return;
    /* noise: 256 times the variance of what hq_row sums up */
    const uint32_t signal = level->signal, base = level->noise;
    const int half = n > HQ_WHOLE && n < HQ_HALVES, less = half + (n > 2);
    /* Light may drift by 3% unnoticed. */
    const uint32_t drift = (n < HQ_HALVES ? n : 4) * signal >> (13 + less);
    uint64_t noise;
    uint32_t limit;
    if (base < 1u << 25 && drift < 1024)        /* 32 bits are enough */
    {
        const uint32_t v = (n < HQ_HALVES ? base * (n * (n + 1)) : base * 16 + (uint32_t)((uint64_t)base * k->way[n - 1] >> 13)) >> 2 * less;
        limit = 2 * (v + 256 * drift * drift);
        noise = v;
    }
    else
    {
        noise = (n < HQ_HALVES ? (uint64_t)base * (n * (n + 1)) : (uint64_t)base * 16 + ((uint64_t)base * k->way[n - 1] >> 13)) >> 2 * less;
        const uint64_t most = 2 * (noise + 256ull * drift * drift);
        limit = most > 0x30000000 ? 0x30000000 : most;
    }
    if (limit > 0x30000000) limit = 0x30000000;
    uint32_t dev;
    const int *bias;
    const int plain = n != HQ_WHOLE && n < HQ_HALVES;
    struct hq_step *const step = &e->steps[half];
    unsigned pairs = 0, rows = 0;
    int check, bad;             /* no sample is clipped while they all lack the highest bit */
    if (plain)
    {
        /* In the dark a single clipped sample is more than the limit. */
        const int clip = limit >= 2047 * 2047 || signal > k->sure;
        step->a = a;
        step->q = q;
        step->limit = limit;
        step->pairs = 8;
        step->next = next;
        step->next_q = next_q;
        step->bias[0] = step->bias[1] = step->bias[2] = step->bias[3] = 0;
        pairs = hq_step(step, n, e->lit, clip);     /* steady light, 5 to 7: exactly 1/2 */
        dev = step->dev;
        check = step->bright & 0x80008000u || k->dim;
        bias = step->bias;
        bad = dev > limit;
    }
    else
    {
        /* Bright cells compare each sample with white on the way, others
         * only if one has the highest bit. */
        const int clip = signal > k->glare || k->dim;
        e->look.a = a;
        e->look.q = q;
        e->look.limit = limit;
        e->look.past = (int)(next_q - q - 14 * (int)e->wide) * 2;
        e->look.bias[0] = e->look.bias[1] = e->look.bias[2] = e->look.bias[3] = 0;
        rows = hq_look(&e->look, n == HQ_WHOLE, e->lit, clip);
        dev = e->look.dev;
        const int high = (e->look.bright & 0x80008000u) != 0;
        check = !clip && high;
        bias = e->look.bias;
        bad = dev > limit || (clip && high);
    }
    if (!bad)
    {
        /* Halving rounds down, by a quarter on average. */
        const int down = n > 2 ? 16 : 0, free = 64 * (int)drift;
        uint64_t drifts = 0;
        for (int i = 0; i < 4; i++)
        {
            const int over = hq_abs(bias[i] + down) - free;
            if (over > 0) drifts += (uint64_t)over * over;
        }
        /* Pure noise gives noise in all four together. */
        bad = drifts > 12 * noise || (check && hq_clipped(q, e->wide, k->room));
    }
    if (bad)
    {
        step->pairs = pairs;
        if (plain) hq_step(step, 0, e->lit || half, 0);
        else if (n == HQ_WHOLE)
            for (unsigned j = 0; j < rows; j++) hd_lines(a + j * k->pitch, e->look.val + j * 8, 1);
        return;
    }
    if (n >= HQ_HALVES) hq_put_mean(a, e->look.val, k->pitch, k->way[n], &e->random);
    *count = n + 1;
}

/* The reference's cell from q to a cell in one piece, and such a cell to the sum */
static inline void hq_fetch(const uint16_t *q, unsigned wide, uint16_t *out)
{
#if HD_ARM
    hdrplus_fetch(q, out, 2 * wide);
#else
    for (int j = 0; j < 16; j++) hq_narrow(q + j * wide, out + j * 16, 1);
#endif
}

static inline void hq_put(const uint16_t *in, uint16_t *a, unsigned pitch)
{
#if HD_ARM
    hdrplus_put(in, a, 2 * pitch);
#else
    for (int j = 0; j < 16; j++) hd_lines(a + j * pitch, in + j * 16, 1);
#endif
}

HQ_PART void hq_add_part(void *work, unsigned block, unsigned me)
{
    enum { WIDE = HQ_WIDE, ACROSS = 128 };
    const struct hq_add *k = work;
    struct hq_sum *const s = k->s;
    const int w = s->width, h = s->height, across = w / 64;
    uint16_t val[256] __attribute__((aligned(32))), whole[256] __attribute__((aligned(32))), few[48] __attribute__((aligned(32))), area[16 * WIDE] __attribute__((aligned(32)));    /* area: unpacked, for one shot */
    int16_t above[2][ACROSS][2];
    int raws[2][ACROSS][2];
    const unsigned pitch = s->sum.pitch * 2, count = k->count;
    const struct hq_pack *const fresh = s->fresh.at ? &s->fresh : 0;
    const uint8_t *const first = &s->shots[hq_block_begin(s, block) / 16 * s->shot_pitch];
    const struct hq_same same = { (s->white - s->black) * 16, s->black > 0x1c00 ? 0 : (0x1c00 - s->black) * 256, k->room,
                                  s->white <= 0x2000, s->sum.pitch, k->way };
    uint8_t *const shots = s->shots;
    const struct hq_level *const level = s->level;
    const unsigned shot_pitch = s->shot_pitch;
    struct hq_each each[2];     /* no initializer, that would be a call of memset */
    for (unsigned p = 0; p < count; p++)
    {
        struct hq_each *const e = &each[p];
        const struct hq_one *const o = &k->one[p];
        e->wide = o->f.wide ? o->f.pitch * 2 : WIDE;
        e->lit = o->lit;
        e->look.val = (uint32_t *)(void *)val;
        e->look.pitch = pitch;
        e->look.offset = o->rows;
        e->look.room = k->room;
        e->look.far = 32 - 14 * (int)pitch;
        e->look.wide = e->wide * 2;
        for (int i = 0; i < 4; i++)
        {
            e->look.gain[i >> 1][i & 1] = e->steps[0].gain[i >> 1][i & 1] = o->light[0][i];
            e->steps[1].gain[i >> 1][i & 1] = o->light[1][i];
        }
        for (int i = 0; i < 2; i++)
        {
            e->steps[i].pitch = fresh ? 32 : pitch;     /* then the cells are added up in one piece */
            e->steps[i].offset = o->order[i];
            e->steps[i].wide = e->wide * 2;
        }
        for (int t = 0; t < across; t++)
        {
            above[p][t][0] = o->dx;
            above[p][t][1] = o->dy;
        }
    }
    int seeded = 0;
    for (int ty = hq_block_begin(s, block) / 64; ty < (int)hq_block_end(s, block) / 64; ty++)
    {
        for (unsigned p = 0; p < count; p++)
        {
            int16_t left[2] = { above[p][0][0], above[p][0][1] };
            for (int tx = 0; tx < across; tx++)
            {
                int16_t found[2];
                hq_track(s, &k->one[p], tx, ty, left, (const int16_t (*)[2])above[p], found, raws[p][tx]);
                above[p][tx][0] = left[0] = found[0];
                above[p][tx][1] = left[1] = found[1];
            }
            each[p].run = 0;
            each[p].from = area;
        }
        /* A row of cells at a time over the whole width, so that memory is
         * read in long runs. */
        for (int t = 0, line = 0, tx = 0; t < 4 * across; t++, ++tx == across ? tx = 0, line++ : 0)
        {
            const int y = ty * 64 + line * 16;
            const uint16_t *later[2];
            for (unsigned p = 0; p < count; p++)
            {
                struct hq_each *const e = &each[p];
                const struct hq_pack *const f = &k->one[p].f;
                const int *const raw = raws[p][tx], v0 = y + raw[1], u = tx * 64 + raw[0];
                const int inside = v0 >= 0 && v0 + 16 <= h && u + 64 > 0 && u < w;
                e->first = u < 0 ? (15 - u) >> 4 : 0;
                e->end = !inside ? 0 : u + 64 > w ? (w - u) >> 4 : 4;
                if (t) e->from += 64;
                if (e->run) e->run--;
                else if (inside)
                {
                    /* As far as the shot has it, and tiles that move alike at once. */
                    while (e->run < HQ_RUN - 1 && tx + e->run + 1 < across && raws[p][tx + e->run + 1][0] == raw[0] && raws[p][tx + e->run + 1][1] == raw[1]) e->run++;
                    const int last = u + 64 * (e->run + 1), u0 = u < 0 ? 0 : u, u1 = last > w ? w : last;
                    if (f->wide) e->from = hq_part(f, u0, v0, 0, area) - (u0 - u);
                    else for (int j = 0; j < 16; j++)
                        e->from = hq_part(f, u0, v0 + j, u1 - u0, area + j * WIDE) - j * WIDE - (u0 - u);
                }
                /* Where the next tile begins, to load it ahead */
                const int u1 = tx * 64 + 64 + (tx + 1 < across ? raws[p][tx + 1][0] : 0), v1 = tx + 1 < across ? y + raws[p][tx + 1][1] : -1;
                later[p] = f->wide && u1 >= 0 && u1 < w && v1 >= 0 && v1 + 16 <= h ? hq_part(f, u1, v1, 0, area) : e->from;
            }
            uint8_t *const counts = shots + y / 16 * shot_pitch + tx * 4;
            const struct hq_level *const levels = level + y / 16 * (w / 16) + tx * 4;
            uint16_t *const line_a = hq_line(&s->sum, y) + tx * 64;
            for (int c = 0; c < 4; c++)
            {
                uint16_t *const a = line_a + c * 16;
                /* The reference comes from its own place. Its first shot is added
                 * before it goes to the sum: written there, it may not stay in
                 * the cache. */
                if (fresh)
                {
                    if (fresh->wide) hq_fetch(hq_part(fresh, tx * 64 + c * 16, y, 0, area), fresh->pitch * 2, whole);
                    else for (int j = 0; j < 16; j++)
                        hq_narrow(hq_part(fresh, tx * 64 + c * 16, y + j, 16, few), whole + j * 16, 1);
                }
                for (unsigned p = 0; p < count; p++)
                {
                    struct hq_each *const e = &each[p];
                    /* The second one begins with the count that the first one left. */
                    if (!seeded) e->random = block * 0x9e3779b9u + *first;
                    if (c < e->first || c >= e->end) continue;
                    const uint16_t *const own = c < 3 ? e->from + (c + 1) * 16 : later[p], *next_q = own;
                    /* With two, the other one's cell comes next, and this cell of the sum is needed again. */
                    if (count > 1 && !p && each[1].end) next_q = each[1].from + c * 16;
                    if (p && each[0].end) next_q = c < 3 ? each[0].from + (c + 1) * 16 : later[0];
                    hq_cell(&same, e, counts + c, levels + c, fresh ? whole : a, e->from + c * 16,
                            fresh ? whole : p + 1 < count ? a : a + 16, next_q);
                }
                seeded = 1;
                if (fresh) hq_put(whole, a, pitch / 2);
            }
            /* The sum becomes the mean while it is still in the cache. Most cells
             * of 4 shots and all from 8 on have it already. */
            for (int c = 0; k->out && c < 4; c++)
            {
                const unsigned n = counts[c];
                uint16_t *const a = line_a + c * 16;
                if (n != HQ_WHOLE && n < HQ_HALVES) hq_mean_cell(a, pitch / 2, n, a, pitch / 2, 16);
            }
        }
    }
    if (k->out) k->out->full(k->out->context, block, me);
}

/* Finds the shift and light of a shot, for hq_add. Returns 0 if it has
 * another exposure and is left out. */
static inline int hq_ready(struct hq_sum *s, const struct hq_pack *f, struct hq_add *k)
{
    const int black = s->black;
    struct hq_one *const o = &k->one[k->count];
    s->other = s->others[k->count];
    struct hq_shrink small = { s, f, s->other, s->coarse[1], 0 };
    hq_run(s->crew, hq_shrink_part, &small, sizeof(small), hq_blocks(s));
    hq_find(s);
    if (!hq_match(s, f) || s->width / 64 > 128)
        return 0;
    *o = (struct hq_one){ .f = *f, .other = s->other, .dx = s->dx, .dy = s->dy };
    o->mean = (s->light[0] + s->light[1] + s->light[2] + s->light[3]) / 4;
    struct hq_light { const struct hq_sum *s; int mean; } light = { s, o->mean };
    if (hq_abs(o->mean - 65536) > 64)
        hq_run(s->crew, hq_light_part, &light, sizeof(light), hq_blocks(s));
    /* Offsets take back what rounding down loses, in quarters over four pairs
     * of rows. The second set is for halves. */
    for (int c = 0; c < 4; c++)
    {
        o->light[0][c] = s->light[c];
        o->light[1][c] = s->light[c] / 2;
        o->lit |= s->light[c] != 65536;
    }
    for (int i = 0; i < 16; i++)
    {
        const int half = i >> 3, r = i >> 2 & 1, up = (i & 3) * 16384;
        int part[2];
        for (int c = 0; c < 2; c++)
        {
            const int gain = s->light[2 * r + c];
            part[c] = gain == 65536 ? half * (16384 + up) >> 16 : ((black * (65536 - gain) >> half) + 40960 + up) >> 16;
        }
        o->offset[half][r][i & 3] = hd_pack(part[0], part[1]);
    }
    for (int i = 0; i < 32; i++)
        o->order[i >> 4][i & 15] = o->offset[i >> 4][i >> 1 & 1][(i >> 1 & 2) + (i & 1)];
    for (int i = 0; i < 8; i++) o->rows[i] = o->offset[0][i & 1][i >> 1];
    k->count++;
    return 1;
}

/* Adds one or two shots. With out the sum is then 4 times the mean. */
static inline void hq_add(struct hq_sum *s, struct hq_add *k, const struct hq_out *out)
{
    k->s = s;
    k->out = out;
    k->room = (0x8000 - s->white) * 0x10001u;
    for (int n = 0; n < HQ_SHOTS; n++) k->way[n] = 131072 / (n + 1);
    hq_run(s->crew, hq_add_part, k, sizeof(*k), hq_blocks(s));
    s->fresh.at = NULL;
}

#endif
