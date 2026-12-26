/* The quick merge from decoded shots to a full size DNG and, if wanted, a half
 * size JPEG. hdrplus_fast.h adds the shots up, hdrplus_finish.h makes the
 * picture, which takes as long again. The shots come whole from a decoder, in memory. No camera code in here. */
#ifndef HDRPLUS_QUICK_H
#define HDRPLUS_QUICK_H

#include "hdrplus_session.h"
#include "hdrplus_fast.h"

enum { HQ_ROWS = HQ_BLOCK };     /* of the result at a time */

struct hq_job
{
    unsigned count, reference;      /* up to HQ_SHOTS shots */
    struct cr2_photo photo;         /* of the reference */
    struct hq_sum s;                /* sum: memory for the active part */
    struct hq_pack shot;            /* where decode left the last shot */
    unsigned places;                /* how many decode uses in turn. 1: each takes the last one's. 2: the
                                     * reference stays while the first shot is added. 4: two shots stay */
    uint16_t *rows[2];              /* HQ_ROWS rows of the result, used in turn */
    struct hf_look *look;
    void *work;                     /* hq_work_bytes, 8-aligned, more for a JPEG */
    unsigned cells;                 /* taken from all others */
    int night;
    int early;                      /* write rows while the last shot is added. No JPEG then */
    const struct hq_out *out;       /* how, NULL: hq_job_full */
    unsigned written;               /* rows */
    int failed;                     /* to write */
    void *context;
    /* Decode a shot to its place. The cache must not know older data of it. */
    int (*decode)(void *context, unsigned shot);
    /* Append to the DNG. rows stay untouched until the call after next. */
    int (*write)(void *context, const uint16_t *rows, unsigned bytes);
    void (*stage)(void *context, unsigned n);       /* may be NULL */
};

static inline unsigned hq_job_bytes(unsigned w, unsigned h)
{
    /* The finish starts when the merge needs only its counts. */
    const unsigned finish = hf_work_bytes(w, h), merge = hq_work_bytes(w, h);
    return finish > merge ? finish : merge;
}

/* Black level and read noise from the covered columns left of the picture. */
static inline int hq_covered(const struct hq_job *q, unsigned *black, unsigned *read_var)
{
    enum { MOST = 256 };
    uint16_t room[MOST + 32] __attribute__((aligned(4)));
    const int from = HS_MARGIN - (int)q->photo.x + (q->photo.x & 1), end = -HS_BORDER;
    const unsigned count = end - from < MOST ? end - from : MOST;
    uint64_t total = 0, square = 0;
    unsigned n = 0;
    for (unsigned y = 0; y < q->photo.height; y += 5, n += count)       /* even and odd rows */
    {
        const uint16_t *p = hq_part(&q->shot, from, y, count, room);
        for (unsigned x = 0; x < count; x++)
        {
            const uint32_t v = p[x] >> 2;
            total += v;
            square += v * v;
        }
    }
    if (n < 4096) return 0;
    *black = (unsigned)((total + n / 2) / n);
    *read_var = (unsigned)((square * n - total * total) / n * 16 / n);
    if (!*read_var) *read_var = 1;
    return *black >= 64 && *black <= 4096 && *read_var <= 1u << 20;
}

/* The k-th shot to decode. The reference first, then the nearest in time. */
static inline unsigned hq_order(const struct hq_job *q, unsigned k)
{
    for (unsigned f = 0, n = 0; f < 2 * q->count; f++)
    {
        const int at = (int)q->reference + (f & 1 ? -(int)(f + 1) / 2 : (int)f / 2);
        if (at >= 0 && at < (int)q->count && n++ == k) return at;
    }
    return 0;
}

/* The rows of a block, in one piece of the sum. q->out can be another way. */
static inline void hq_job_full(void *context, unsigned block, unsigned me)
{
    struct hq_job *q = context;
    const unsigned y = hq_block_begin(&q->s, block), rows = hq_block_end(&q->s, block) - y;
    if (!q->failed && q->write(q->context, hq_line(&q->s.sum, y), rows * q->s.width * 2))
        q->written += rows;
    else
        q->failed = 1;
}

/* Returns how many shots are in the sum, 0 if that failed. */
static inline unsigned hq_merge(struct hq_job *q)
{
    struct hq_sum *s = &q->s;
    unsigned used = 1;
#define HQ_STAGE(n) do { if (q->stage) q->stage(q->context, n); } while (0)
    s->width = q->photo.width;
    s->height = q->photo.height;
    s->white = q->photo.white;
    s->shot_gain = q->photo.iso * 9626u / 1000u;    /* as in hs_decode */
    if ((s->width | s->height) & 63 || q->photo.x < HS_MARGIN + HS_BORDER + 16 || q->photo.iso > 102400)
        return 0;
    q->cells = q->written = q->failed = 0;
    HQ_STAGE(0);
    if (!q->decode(q->context, q->reference) || !hq_covered(q, &s->black, &s->read_var))
        return 0;
    HQ_STAGE(1);
    hq_use(s, q->work);
    hq_begin(s, &q->shot);
    struct hq_add add;
    if (q->places == 1)     /* the next shot takes the reference's place */
    {
        add.count = 0;
        hq_add(s, &add, NULL);
    }
    /* The first alone, while two more are decoded. Then two at a time: each
     * cell of the sum passes through the processor once for both. */
    for (unsigned k = 1; k < q->count;)
    {
        const unsigned end = q->places > 2 && q->shot.wide && k > 1 && k + 1 < q->count ? k + 2 : k + 1;
        int last = 0;
        add.count = 0;
        for (; k < end; k++)
        {
            const unsigned shot = hq_order(q, k);
            unsigned black, var;
            HQ_STAGE(0);
            if (!q->decode(q->context, shot) || !hq_covered(q, &black, &var))
                return 0;
            HQ_STAGE(1);
            last = 0;
            if (hq_abs((int)black - (int)s->black) > 8)
                continue;
            last = hq_ready(s, &q->shot, &add);
            used += last;
        }
        const struct hq_out plain = { hq_job_full, q }, *out = q->out ? q->out : &plain;
        /* The reference's place is needed after the first pass, so it goes to the sum anyway. */
        if (add.count || s->fresh.at) hq_add(s, &add, last && q->early && k == q->count ? out : NULL);
    }
    for (unsigned y = 0; y < s->height / 16; y++)
        for (unsigned x = 0; x < s->width / 16; x++) q->cells += s->shots[y * s->shot_pitch + x] - 1;
    if (q->failed) return 0;
    HQ_STAGE(2);
    return used;
}

/* The mean without what hf_analyse writes over. */
static inline int hq_job_rows(void *context, unsigned y, unsigned count, uint16_t *out)
{
    hq_mean(&((struct hq_job *)context)->s, y, count, out);
    return 1;
}

/* header is written by the caller over the blank one, last. With jpeg, work is
 * hq_job_bytes and shots has room for the counts, a byte per cell. */
static inline int hq_finish(struct hq_job *q, uint8_t *shots, uint8_t header[HDRPLUS_DNG_DATA], struct hj_writer *jpeg)
{
    struct hq_sum *s = &q->s;
    const unsigned w = s->width, h = s->height, cells = w / 16 * (h / 16);
    if (!hdrplus_dng_header(header, &q->photo, s->black * 4, s->white * 4,
                            q->night ? hs_lift_of(s->coarse[0], cells, s->black, s->white) : 0))
        return 0;
    struct hf_half half;
    const struct cr2_photo *p = &q->photo;
    struct hf_photo f = {
        .width = w, .height = h, .black = s->black * 4, .white = s->white * 4,
        .balance = { p->balance[0], p->balance[1], p->balance[2] },
        .read_var = s->read_var << 4, .shot_gain = s->shot_gain << 2,
        .shots = 2 * (1 + (q->cells + cells / 2) / cells),      /* two greens in every pixel */
        .max_lift = q->night ? 1280 : 1024, .context = q, .read = hq_job_rows, .quick = 1 };
    memcpy(f.colour, hs_colour, sizeof(hs_colour));
    if (jpeg)
    {
        /* The analysis writes over the merge's work. */
        for (unsigned y = 0; y < h / 16; y++) memmove(shots + y * (w / 16), s->shots + y * s->shot_pitch, w / 16);
        s->shots = shots;
        s->shot_pitch = w / 16;
        if (!hf_analyse(q->look, &f, q->work))
            return 0;
        hf_half_begin(&half, q->look, &f, jpeg);
        hj_begin(jpeg, w / 2, h / 2, 94, p);
    }
    HQ_STAGE(3);
    for (unsigned y = q->written; y < h; y += HQ_ROWS)
    {
        uint16_t *const rows = q->rows[y / HQ_ROWS & 1];
        hq_mean(s, y, HQ_ROWS, rows);
        if (!q->write(q->context, rows, HQ_ROWS * w * 2) || (jpeg && !hf_half_add(&half, rows)))
            return 0;
    }
    const int ok = !jpeg || (hf_half_add(&half, NULL) && hj_end(jpeg));
    HQ_STAGE(4);
    return ok;
#undef HQ_STAGE
}

#endif
