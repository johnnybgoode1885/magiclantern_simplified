/* A burst of Canon CR2s to one merged DNG, in bounded memory.
 *
 * Each CR2 is decoded once to a scratch file in Canon's slice order, which
 * keeps the card writes sequential. The merger then reads it back in rows
 * through a small window per frame. The caller supplies file access and
 * memory, so the camera and the host test run the same code. */
#ifndef HDRPLUS_SESSION_H
#define HDRPLUS_SESSION_H

#include "hdrplus_burst.h"
#include "hdrplus_dng.h"
#include "hdrplus_finish.h"

enum
{
    HS_WINDOW = 192,        /* rows held per frame, at least HB_ROWS */
    HS_BORDER = 16,         /* skipped at the edges of the masked band */
    HS_MARGIN = 32,
};

struct hs_files
{
    /* Positioned read and append. Both return 0 on error or cancellation. */
    int (*read)(void *file, uint32_t offset, void *out, unsigned bytes);
    int (*append)(void *file, const void *data, unsigned bytes);
};

struct hs_frame
{
    void *spill;            /* scratch file, open for reading and writing */
    uint16_t *window;       /* width * HS_WINDOW samples */
    unsigned first, rows;   /* rows currently in the window */
    struct cr2_photo photo;
    unsigned black;
};

struct hs_session
{
    struct hb_burst burst;
    struct hs_frame frame[HB_MAX_FRAMES];
    const struct hs_files *files;
    unsigned raw_height, full_slices, slice_width, last_slice;
    void *output;
    uint8_t *io;            /* hs_io_bytes, fit for card transfers */
    unsigned filled;
    void *spill;
    /* masked pixels of the frame being decoded */
    const struct cr2_photo *photo;
    uint64_t sum, square;
    unsigned masked;
};

static inline unsigned hs_io_bytes(const struct cr2_bayer *image)
{
    unsigned slice = image->slice_width > image->last_slice ? image->slice_width : image->last_slice;
    return slice * HS_WINDOW * 2;
}

static inline int hs_flush(struct hs_session *s)
{
    unsigned bytes = s->filled;
    s->filled = 0;
    return !bytes || s->files->append(s->spill, s->io, bytes);
}

static inline int hs_span(void *context, unsigned x, unsigned y,
                          const uint16_t *samples, unsigned count)
{
    struct hs_session *s = context;
    const struct cr2_photo *p = s->photo;
    if (y >= p->y && y - p->y < p->height && x < p->x - HS_BORDER)
    {
        unsigned end = x + count < p->x - HS_BORDER ? x + count : p->x - HS_BORDER;
        for (unsigned i = x > HS_MARGIN ? x : HS_MARGIN; i < end; i++)
        {
            const unsigned v = samples[i - x];
            s->sum += v;
            s->square += v * v;
            s->masked++;
        }
    }
    const unsigned bytes = count * 2;
    const unsigned room = (s->slice_width > s->last_slice ? s->slice_width : s->last_slice) *
                          HS_WINDOW * 2;
    if (s->filled + bytes > room && !hs_flush(s))
        return 0;
    memcpy(s->io + s->filled, samples, bytes);
    s->filled += bytes;
    return 1;
}

/* Decode frame f. scratch holds image->scan_width samples. The first call
 * fixes geometry, exposure and noise model for the burst. */
static inline int hs_decode(struct hs_session *s, unsigned f, struct cr2_bayer *image,
                            uint16_t *scratch)
{
    struct hs_frame *fr = &s->frame[f];
    struct cr2_photo *p = &fr->photo;
    if (!cr2_photo_info(image, p) || p->x < HS_MARGIN + HS_BORDER + 16)
        return 0;
    if (!f)
    {
        s->raw_height = image->height;
        s->full_slices = image->full_slices;
        s->slice_width = image->slice_width;
        s->last_slice = image->last_slice;
    }
    else if (s->raw_height != image->height || s->full_slices != image->full_slices ||
             s->slice_width != image->slice_width || s->last_slice != image->last_slice ||
             !cr2_same_exposure(&s->frame[0].photo, p))
        return 0;
    s->photo = p;
    s->spill = fr->spill;
    s->sum = s->square = s->filled = s->masked = 0;
    fr->rows = 0;
    if (!cr2_decode_bayer(image, scratch, image->scan_width, hs_span, s) || !hs_flush(s))
        return 0;
    if (s->masked < 4096)
        return 0;
    fr->black = (unsigned)((s->sum + s->masked / 2) / s->masked);
    if (fr->black < 64 || fr->black > 4096)
        return 0;
    if (!f)
    {
        struct hb_burst *b = &s->burst;
        const uint64_t n = s->masked;
        b->width = p->width;
        b->height = p->height;
        b->black = fr->black;
        b->white = p->white;
        b->read_var = (unsigned)((s->square * n - s->sum * s->sum) / n * 16 / n);
        /* 0.229, 0.462 and 1.889 DN per electron measured at ISO 100, 200
         * and 800, so 0.00235 * ISO. */
        b->shot_gain = p->iso * 9626u / 1000u;
        if (b->read_var > 1u << 20 || p->iso > 102400)
            return 0;
        if (!b->read_var)
            b->read_var = 1;
    }
    return hb_abs((int)fr->black - (int)s->burst.black) <= 8;
}

/* Fetch active rows y..y+count into out, slice by slice. */
static inline int hs_fetch(struct hs_session *s, unsigned f, unsigned y, unsigned count,
                           uint16_t *out)
{
    const struct cr2_photo *p = &s->frame[f].photo;
    unsigned x = 0;
    for (unsigned slice = 0; slice <= s->full_slices; slice++)
    {
        const unsigned line = slice == s->full_slices ? s->last_slice : s->slice_width;
        const unsigned left = x > p->x ? x : p->x;
        const unsigned end = x + line < p->x + p->width ? x + line : p->x + p->width;
        if (left < end)
        {
            const uint32_t at = (x * s->raw_height + (p->y + y) * line) * 2;
            if (!s->files->read(s->frame[f].spill, at, s->io, count * line * 2))
                return 0;
            for (unsigned j = 0; j < count; j++)
                memcpy(out + j * p->width + left - p->x,
                       s->io + (j * line + left - x) * 2, (end - left) * 2);
        }
        x += line;
    }
    return 1;
}

static inline int hs_rows(void *context, unsigned f, unsigned y, unsigned count, uint16_t *out)
{
    struct hs_session *s = context;
    struct hs_frame *fr = &s->frame[f];
    const unsigned w = s->burst.width, h = s->burst.height;
    if (count > HS_WINDOW || y > h || count > h - y)
        return 0;
    if (y < fr->first || y + count > fr->first + fr->rows)
    {
        unsigned keep = 0;
        if (y >= fr->first && y < fr->first + fr->rows)
        {
            keep = fr->first + fr->rows - y;
            memmove(fr->window, fr->window + (y - fr->first) * w, keep * w * 2);
        }
        const unsigned rows = h - y < HS_WINDOW ? h - y : HS_WINDOW;
        fr->first = y;
        fr->rows = 0;
        if (!hs_fetch(s, f, y + keep, rows - keep, fr->window + keep * w))
            return 0;
        fr->rows = rows;
    }
    memcpy(out, fr->window + (y - fr->first) * w, count * w * 2);
    return 1;
}

static inline int hs_put(void *context, unsigned y, unsigned count, const uint16_t *rows)
{
    struct hs_session *s = context;
    const unsigned bytes = s->burst.width * 2;
    (void)y;
    for (unsigned j = 0; j < count; j++)
        memcpy(s->io + j * bytes, rows + j * s->burst.width, bytes);
    return s->files->append(s->output, s->io, count * bytes);
}

/* A dark scene asks the RAW converter for up to three stops more, bringing
 * the median to about 10% of white while the brightest 1% keeps headroom.
 * Returns 1/100 EV. */
static inline int hs_lift(const struct hb_burst *b)
{
    const uint16_t *t = b->frame[b->reference].thumb;
    const unsigned n = (b->width / HB_THUMB) * (b->height / HB_THUMB);
    unsigned level[2] = {0, 0};
    const unsigned rank[2] = {n / 2, n - n / 100};
    for (unsigned k = 0; k < 2; k++)
    {
        unsigned lo = 0, hi = 65535;
        while (lo < hi)
        {
            const unsigned mid = (lo + hi) / 2;
            unsigned count = 0;
            for (unsigned i = 0; i < n; i++) count += t[i] <= mid;
            if (count >= rank[k]) hi = mid; else lo = mid + 1;
        }
        level[k] = lo > b->black * 4 ? lo - b->black * 4 : 1;
    }
    const unsigned range = (b->white - b->black) * 4;
    int lift = 0;
    while (lift < 300)
    {
        /* 25/100 EV steps: * 2^(1/4) = 4871/4096 */
        level[0] = level[0] * 4871u / 4096u + 1;
        level[1] = level[1] * 4871u / 4096u + 1;
        if (level[0] > range / 10 || level[1] > range * 2)
            break;
        lift += 25;
    }
    return lift;
}

/* Writes a blank header, then pixels. The caller writes the finished header
 * over it last, so an interrupted file is never mistaken for a photo. */
static inline unsigned hs_merge(struct hs_session *s, unsigned count, uint16_t *thumbs,
                                void *work, int brighten, uint8_t header[HDRPLUS_DNG_DATA])
{
    struct hb_burst *b = &s->burst;
    b->count = count;
    b->context = s;
    b->read = hs_rows;
    b->write = hs_put;
    for (unsigned f = 0; f < count; f++)
    {
        b->frame[f].thumb = thumbs + f * (hb_thumb_bytes(b) / 2);
        if (!hb_scan_frame(b, f, work))
            return 0;
    }
    hb_pick_reference(b);
    memset(s->io, 0, HDRPLUS_DNG_DATA);
    if (!s->files->append(s->output, s->io, HDRPLUS_DNG_DATA))
        return 0;
    const unsigned merged = hb_merge(b, work);
    if (merged < 2 ||
        !hdrplus_dng_header(header, &s->frame[b->reference].photo, b->black << HB_OUT_SHIFT,
                            b->white << HB_OUT_SHIFT, brighten ? hs_lift(b) : 0))
        return 0;
    return merged;
}

/* Rows of the merged DNG in s->output, for the finisher. */
static inline int hs_merged_rows(void *context, unsigned y, unsigned count, uint16_t *out)
{
    struct hs_session *s = context;
    const unsigned line = s->burst.width * 2;
    const unsigned most = (s->slice_width > s->last_slice ? s->slice_width : s->last_slice) *
                          HS_WINDOW * 2 / line;
    while (count)
    {
        const unsigned n = count < most ? count : most;
        if (!n || !s->files->read(s->output, HDRPLUS_DNG_DATA + y * line, s->io, n * line))
            return 0;
        memcpy(out, s->io, n * line);
        out += n * s->burst.width;
        y += n;
        count -= n;
    }
    return 1;
}

/* Finished JPEG of the merged photo. s->output is the DNG, open for reading.
 * work is hf_work_bytes, 8-aligned. The writer's context, write and out are
 * set. Night Sight may lift a dark scene by five stops, HDR+ by four. */
static inline int hs_finish(struct hs_session *s, unsigned merged, int night,
                            struct hf_look *look, void *work, struct hj_writer *jpeg)
{
    /* Balanced camera RGB to linear sRGB, from the matrix in the DNG. */
    static const int16_t colour[9] = { 8391, -5209, 914, -908, 7279, -2275, -32, -2427, 6555 };
    const struct hb_burst *b = &s->burst;
    const struct cr2_photo *p = &s->frame[b->reference].photo;
    struct hf_photo f = {
        .width = b->width, .height = b->height,
        .black = b->black << HB_OUT_SHIFT, .white = b->white << HB_OUT_SHIFT,
        .balance = { p->balance[0], p->balance[1], p->balance[2] },
        .read_var = b->read_var << (2 * HB_OUT_SHIFT), .shot_gain = b->shot_gain << HB_OUT_SHIFT,
        .shots = 1 + (b->cells ? (unsigned)((uint64_t)(merged - 1) * b->cells_merged / 256 / b->cells) : 0),
        .max_lift = night ? 1280 : 1024, .context = s, .read = hs_merged_rows };
    memcpy(f.colour, colour, sizeof(colour));
    if (!hf_analyse(look, &f, work))
        return 0;
    hj_begin(jpeg, f.width, f.height, 94, p);
    return hf_render(look, &f, jpeg) && hj_end(jpeg);
}

/* Two CR2s belong to one burst if the exposure matches and the later one
 * began within about two seconds of the earlier one ending. */
static inline int hs_same_burst(const struct cr2_photo *early, const struct cr2_photo *late)
{
    const uint32_t gap = (late->seconds + 86400u - early->seconds) % 86400u;
    return cr2_same_exposure(early, late) &&
           gap <= 2 + early->shutter_num / early->shutter_den + 1;
}

#endif
