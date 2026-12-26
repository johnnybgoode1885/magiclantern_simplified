/* A burst of Canon CR2s to one merged DNG, in bounded memory.
 *
 * Each CR2 is decoded once, to memory where there is enough. If not, it goes
 * to a scratch file in Canon's slice order, which keeps the card writes
 * sequential, and the merger reads it back in rows through a small window per
 * frame. Thumbnails are made on the way. The caller supplies file access and
 * memory, so the camera and the host test run the same code. */
#ifndef HDRPLUS_SESSION_H
#define HDRPLUS_SESSION_H

#include "hdrplus_burst.h"
#include "hdrplus_dng.h"
#include "hdrplus_finish.h"

enum
{
    HS_WINDOW = 192,        /* rows held per frame, at least HB_ROWS */
    HS_WINDOW_MOST = 288,   /* rows per card read. Larger windows mean fewer moves. */
    HS_SAVE = 288,          /* rows per write of the result */
    HS_PIECE = 256,         /* rows of a frame in one block of memory */
    HS_PIECES = 33,
    HS_BORDER = 16,         /* skipped at the edges of the masked band */
    HS_MARGIN = 32,
};

struct hs_files
{
    /* Positioned read and append. Both return 0 on error or cancellation.
     * An append may go on with its data until the next call of either. */
    int (*read)(void *file, uint32_t offset, void *out, unsigned bytes);
    int (*append)(void *file, const void *data, unsigned bytes);
    /* Start a read, or none, and wait for it. out is off limits in between. Both may be missing. */
    void (*ahead)(void *file, uint32_t offset, void *out, unsigned bytes);
    int (*arrive)(void);
};

struct hs_frame
{
    uint16_t *piece[HS_PIECES];     /* the whole frame, HS_PIECE rows each, or none */
    void *spill;            /* else a scratch file, open for reading and writing */
    uint16_t *window;       /* width * window_rows samples */
    unsigned first, rows;   /* rows currently in the window */
    struct cr2_photo photo;
    unsigned black;
};

struct hs_session
{
    struct hb_burst burst;
    struct hs_frame frame[HB_MAX_FRAMES];
    const struct hs_files *files;
    unsigned window_rows;   /* HS_WINDOW or more */
    unsigned raw_height, full_slices, slice_width, last_slice;
    void *output;
    uint8_t *io, *io_next;  /* hs_io_bytes each, fit for card transfers, used in turn */
    struct hs_part { void *file; uint32_t at; unsigned bytes; } soon;    /* on its way to io_next */
    unsigned merged_first, merged_rows;     /* rows of the result in io */
    uint8_t *save, *save_next;      /* the same for merged rows: every write has a price */
    unsigned waiting;       /* bytes in it */
    unsigned filled;
    void *spill;
    /* masked pixels of the frame being decoded */
    const struct cr2_photo *photo;
    uint64_t total, square;
    unsigned masked;
    unsigned decoding;
    uint32_t *sum;          /* a line of its thumbnail across one slice */
    struct hb_spot *spot;
    struct hs_edge { uint32_t sum; struct hb_spot spot; } *edge;   /* per line, the spot cut by the right end of the last slice */
    uint64_t energy;
};

/* Thumbnail pixels a slice can touch. */
static inline unsigned hs_spots(const struct cr2_bayer *image)
{
    return (image->slice_width > image->last_slice ? image->slice_width : image->last_slice) / HB_THUMB + 2;
}

static inline unsigned hs_save_bytes(const struct cr2_bayer *image)
{
    return image->width * HS_SAVE * 2;
}

/* Memory for hs_decode. */
static inline unsigned hs_scratch_bytes(const struct cr2_bayer *image)
{
    return hs_spots(image) * (4 + sizeof(struct hb_spot)) + image->height / HB_THUMB * sizeof(struct hs_edge);
}

/* Memory for one frame's thumbnail, known before the frame is decoded. */
static inline unsigned hs_thumb_bytes(const struct cr2_bayer *image)
{
    return ((image->full_slices * image->slice_width + image->last_slice) / HB_THUMB) *
           (image->height / HB_THUMB) * 2;
}

static inline unsigned hs_io_bytes(const struct cr2_bayer *image)
{
    unsigned slice = image->slice_width > image->last_slice ? image->slice_width : image->last_slice;
    return slice * HS_WINDOW_MOST * 2;
}

/* Append a buffer and go on with its twin. */
static inline int hs_append(struct hs_session *s, void *file, uint8_t **data, uint8_t **next, unsigned bytes)
{
    uint8_t *const full = *data;
    *data = *next;
    *next = full;
    return s->files->append(file, full, bytes);
}

static inline int hs_flush(struct hs_session *s)
{
    unsigned bytes = s->filled;
    s->filled = 0;
    return !bytes || hs_append(s, s->spill, &s->io, &s->io_next, bytes);
}

/* Memory for a piece of a frame, and how many it takes. */
static inline unsigned hs_piece_bytes(const struct cr2_bayer *image)
{
    return image->width * HS_PIECE * 2;
}

static inline unsigned hs_pieces(const struct cr2_bayer *image)
{
    return (image->height + HS_PIECE - 1) / HS_PIECE;
}

/* Part of a sensor row for the frame in memory and the thumbnail. Slices come one after another, so a
 * spot that lies across two of them waits in edge for its other half. */
static inline void hs_active_span(struct hs_session *s, unsigned x, unsigned y,
                                 const uint16_t *samples, unsigned count)
{
    const struct cr2_photo *p = &s->frame[s->decoding].photo;
    const unsigned w = s->burst.width / HB_THUMB * HB_THUMB, row = y - p->y, j = row % HB_THUMB;
    if (y < p->y || row >= s->burst.height / HB_THUMB * HB_THUMB)
        return;
    unsigned slice = s->full_slices ? x / s->slice_width : 0;
    if (slice > s->full_slices) slice = s->full_slices;
    const unsigned from = slice * s->slice_width;
    const unsigned to = from + (slice == s->full_slices ? s->last_slice : s->slice_width);
    const unsigned first = from > p->x ? from - p->x : 0, last = to > p->x + w ? w : to - p->x;
    const unsigned x0 = x > p->x ? x - p->x : 0, x1 = x + count > p->x + w ? w : x + count - p->x;
    if (to <= p->x || x + count <= p->x || x0 >= x1)
        return;
    uint16_t *const piece = s->frame[s->decoding].piece[row / HS_PIECE];
    if (piece)
        hd_copy(piece + row % HS_PIECE * s->burst.width + x0, samples + p->x + x0 - x, (x1 - x0) * 2);
    const unsigned base = first / HB_THUMB, whole = last / HB_THUMB - base;
    struct hs_edge *edge = &s->edge[row / HB_THUMB];
    if (!j && x0 == first)
    {
        memset(s->sum, 0, (whole + 1) * 4);
        if (first % HB_THUMB)
        {
            s->sum[0] = edge->sum;
            s->spot[0] = edge->spot;
        }
    }
    hb_spot_row(s->sum, s->spot, samples + p->x + x0 - x, x0 - base * HB_THUMB, j, x1 - x0);
    if (x1 != last || j != HB_THUMB - 1)
        return;
    edge->sum = s->sum[whole];
    edge->spot = s->spot[whole];
    s->energy += hb_spot_line(&s->burst, s->decoding, s->sum, s->spot, base, row / HB_THUMB, whole);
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
            s->total += v;
            s->square += v * v;
            s->masked++;
        }
    }
    hs_active_span(s, x, y, samples, count);
    if (s->frame[s->decoding].piece[0])
        return 1;
    const unsigned bytes = count * 2;
    const unsigned room = (s->slice_width > s->last_slice ? s->slice_width : s->last_slice) *
                          HS_WINDOW_MOST * 2;
    if (s->filled + bytes > room && !hs_flush(s))
        return 0;
    hd_copy(s->io + s->filled, samples, bytes);
    s->filled += bytes;
    return 1;
}

/* Decode frame f. scratch is hs_scratch_bytes, 4-aligned, and the frame's
 * thumb is set. The first call fixes geometry, exposure and noise model for
 * the burst. */
static inline int hs_decode(struct hs_session *s, unsigned f, struct cr2_bayer *image, void *scratch)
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
        s->burst.width = p->width;
        s->burst.height = p->height;
    }
    else if (s->raw_height != image->height || s->full_slices != image->full_slices ||
             s->slice_width != image->slice_width || s->last_slice != image->last_slice ||
             !cr2_same_exposure(&s->frame[0].photo, p))
        return 0;
    s->photo = p;
    s->spill = fr->spill;
    s->total = s->square = s->filled = s->masked = 0;
    s->energy = 0;
    s->decoding = f;
    s->sum = scratch;
    s->edge = (struct hs_edge *)(s->sum + hs_spots(image));
    s->spot = (struct hb_spot *)(s->edge + image->height / HB_THUMB);
    fr->rows = 0;
    if (!cr2_decode_bayer(image, hs_span, s) || !hs_flush(s))
        return 0;
    hb_set_sharpness(&s->burst.frame[f], s->energy);
    if (s->masked < 4096)
        return 0;
    fr->black = (unsigned)((s->total + s->masked / 2) / s->masked);
    if (fr->black < 64 || fr->black > 4096)
        return 0;
    if (!f)
    {
        struct hb_burst *b = &s->burst;
        const uint64_t n = s->masked;
        b->black = fr->black;
        b->white = p->white;
        b->read_var = (unsigned)((s->square * n - s->total * s->total) / n * 16 / n);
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

/* Wait for a read nobody needs any more. */
static inline void hs_settle(struct hs_session *s)
{
    if (s->soon.bytes) s->files->arrive();
    s->soon.bytes = 0;
}

/* Read a part into io, then start on the one that comes after it, if any. */
static inline int hs_load(struct hs_session *s, struct hs_part now, struct hs_part then)
{
    const struct hs_part soon = s->soon;
    const int ok = !soon.bytes || s->files->arrive();
    s->soon.bytes = 0;
    if (soon.bytes == now.bytes && soon.file == now.file && soon.at == now.at)
    {
        uint8_t *const swap = s->io;
        if (!ok) return 0;
        s->io = s->io_next;
        s->io_next = swap;
    }
    else if (!s->files->read(now.file, now.at, s->io, now.bytes))
        return 0;
    if (then.bytes && s->files->ahead)
    {
        s->files->ahead(then.file, then.at, s->io_next, then.bytes);
        s->soon = then;
    }
    return 1;
}

/* Fetch active rows y..y+count into out, slice by slice. The next more rows
 * will be asked for right after. */
static inline int hs_fetch(struct hs_session *s, unsigned f, unsigned y, unsigned count,
                           unsigned more, uint16_t *out)
{
    const struct cr2_photo *p = &s->frame[f].photo;
    uint16_t *const *piece = s->frame[f].piece;
    unsigned x = 0;
    if (piece[0])
    {
        for (; count; count--, y++, out += p->width)
            hd_copy(out, piece[y / HS_PIECE] + y % HS_PIECE * p->width, p->width * 2);
        return 1;
    }
    for (unsigned slice = 0; slice <= s->full_slices; slice++)
    {
        const unsigned line = slice == s->full_slices ? s->last_slice : s->slice_width;
        const unsigned left = x > p->x ? x : p->x;
        const unsigned end = x + line < p->x + p->width ? x + line : p->x + p->width;
        if (left < end)
        {
            void *const file = s->frame[f].spill;
            const struct hs_part now = { file, (x * s->raw_height + (p->y + y) * line) * 2, count * line * 2 };
            struct hs_part then = { file, 0, 0 };
            if (slice < s->full_slices)
            {
                const unsigned wide = slice + 1 == s->full_slices ? s->last_slice : s->slice_width;
                then.at = ((x + line) * s->raw_height + (p->y + y) * wide) * 2;
                then.bytes = count * wide * 2;
            }
            else if (more)
            {
                const unsigned wide = s->full_slices ? s->slice_width : s->last_slice;
                then.at = (p->y + y + count) * wide * 2;
                then.bytes = more * wide * 2;
            }
            if (!hs_load(s, now, then))
                return 0;
            for (unsigned j = 0; j < count; j++)
                hd_copy(out + j * p->width + left - p->x,
                       s->io + (j * line + left - x) * 2, (end - left) * 2);
        }
        x += line;
    }
    return 1;
}

/* Straight from memory if possible. Rows in a row fill the whole window. A
 * jump reads only what is asked. */
static inline const uint16_t *hs_borrow(void *context, unsigned f, unsigned y, unsigned count)
{
    struct hs_session *s = context;
    struct hs_frame *fr = &s->frame[f];
    const unsigned w = s->burst.width, h = s->burst.height, held = fr->first + fr->rows;
    if (count > s->window_rows || y > h || count > h - y)
        return 0;
    if (fr->piece[0] && count && y / HS_PIECE == (y + count - 1) / HS_PIECE)
        return fr->piece[y / HS_PIECE] + y % HS_PIECE * w;
    if (y < fr->first || y + count > held)
    {
        unsigned keep = 0, rows = h - y < s->window_rows ? h - y : s->window_rows;
        if (y >= fr->first && y < held)
        {
            keep = held - y;
            hd_copy(fr->window, fr->window + (y - fr->first) * w, keep * w * 2);
        }
        else if (y != held)
            rows = count;
        if (fr->piece[0])
            rows = keep > count ? keep : count;     /* only where two pieces meet */
        fr->first = y;
        fr->rows = 0;
        for (unsigned n; keep < rows; keep += n)
        {
            n = rows - keep < HS_WINDOW_MOST ? rows - keep : HS_WINDOW_MOST;
            const unsigned more = rows - keep - n < HS_WINDOW_MOST ? rows - keep - n : HS_WINDOW_MOST;
            if (!hs_fetch(s, f, y + keep, n, more, fr->window + keep * w))
                return 0;
        }
        fr->rows = rows;
    }
    return fr->window + (y - fr->first) * w;
}

static inline int hs_rows(void *context, unsigned f, unsigned y, unsigned count, uint16_t *out)
{
    const struct hs_session *s = context;
    const uint16_t *rows = hs_borrow(context, f, y, count);
    if (!rows)
        return 0;
    hd_copy(out, rows, count * s->burst.width * 2);
    return 1;
}

static inline int hs_put(void *context, unsigned y, unsigned count, const uint16_t *rows)
{
    struct hs_session *s = context;
    const unsigned line = s->burst.width * 2, bytes = count * line;
    hd_copy(s->save + s->waiting, rows, bytes);
    s->waiting += bytes;
    const unsigned done = s->waiting;
    if (y + count < s->burst.height && done + bytes <= HS_SAVE * line)
        return 1;
    s->waiting = 0;
    return hs_append(s, s->output, &s->save, &s->save_next, done);
}

/* A dark scene asks the RAW converter for up to three stops more, bringing
 * the median to about 10% of white while the brightest 1% keeps headroom.
 * Returns 1/100 EV. */
static inline int hs_lift_of(const uint16_t *t, unsigned n, unsigned black, unsigned white)
{
    unsigned level[2] = {0, 0};
    const unsigned rank[2] = {n / 2, n - n / 100};
    for (unsigned k = 0; k < 2; k++)
    {
        /* The upper half of the value first, then the lower one */
        unsigned count = 0, v = 0;
        for (int low = 0; low < 2; low++)
        {
            uint32_t bin[256] = {0};
            for (unsigned i = 0; i < n; i++)
                if (!low || t[i] >> 8 == v) bin[low ? t[i] & 255 : t[i] >> 8]++;
            unsigned at = 0;
            while (at < 255 && count + bin[at] < rank[k]) count += bin[at++];
            v = v << 8 | at;
        }
        level[k] = v > black * 4 ? v - black * 4 : 1;
    }
    const unsigned range = (white - black) * 4;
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

static inline int hs_lift(const struct hb_burst *b)
{
    return hs_lift_of(b->frame[b->reference].thumb, (b->width / HB_THUMB) * (b->height / HB_THUMB), b->black, b->white);
}

/* Writes a blank header, then pixels. The caller writes the finished header
 * over it last, so an interrupted file is never mistaken for a photo. */
static inline unsigned hs_merge(struct hs_session *s, unsigned count, void *work,
                                int brighten, uint8_t header[HDRPLUS_DNG_DATA])
{
    struct hb_burst *b = &s->burst;
    b->count = count;
    b->context = s;
    b->read = hs_rows;
    b->borrow = hs_borrow;
    b->write = hs_put;
    hb_pick_reference(b);
    s->waiting = 0;
    memset(s->save, 0, HDRPLUS_DNG_DATA);
    if (!hs_append(s, s->output, &s->save, &s->save_next, HDRPLUS_DNG_DATA))
        return 0;
    const unsigned merged = hb_merge(b, work);
    hs_settle(s);
    if (merged < 2 ||
        !hdrplus_dng_header(header, &s->frame[b->reference].photo, b->black << HB_OUT_SHIFT,
                            b->white << HB_OUT_SHIFT, brighten ? hs_lift(b) : 0))
        return 0;
    return merged;
}

static inline struct hs_part hs_merged_part(const struct hs_session *s, unsigned y, unsigned most)
{
    const unsigned line = s->burst.width * 2, left = y < s->burst.height ? s->burst.height - y : 0;
    const struct hs_part part = { s->output, HDRPLUS_DNG_DATA + y * line, (left < most ? left : most) * line };
    return part;
}

/* Rows of the merged DNG in s->output, for the finisher. It takes them mostly
 * in order, and some of the last ones again. */
static inline int hs_merged_rows(void *context, unsigned y, unsigned count, uint16_t *out)
{
    struct hs_session *s = context;
    const unsigned w = s->burst.width;
    const unsigned most = (s->slice_width > s->last_slice ? s->slice_width : s->last_slice) * HS_WINDOW_MOST / w;
    if (!most || y > s->burst.height || count > s->burst.height - y)
        return 0;
    while (count)
    {
        if (y < s->merged_first || y >= s->merged_first + s->merged_rows)
        {
            const struct hs_part now = hs_merged_part(s, y, most);
            s->merged_rows = 0;
            if (!hs_load(s, now, hs_merged_part(s, y + most, most)))
                return 0;
            s->merged_first = y;
            s->merged_rows = now.bytes / (w * 2);
        }
        const unsigned at = y - s->merged_first, held = s->merged_rows - at, n = count < held ? count : held;
        hd_copy(out, s->io + at * w * 2, n * w * 2);
        out += n * w;
        y += n;
        count -= n;
    }
    return 1;
}

/* Balanced camera RGB to linear sRGB, from the matrix in the DNG. */
static const int16_t hs_colour[9] = { 8391, -5209, 914, -908, 7279, -2275, -32, -2427, 6555 };

/* Finished JPEG of the merged photo. s->output is the DNG, open for reading.
 * work is hf_work_bytes, 8-aligned. The writer's context, write and out are
 * set. Night Sight may lift a dark scene by five stops, HDR+ by four. */
static inline int hs_finish(struct hs_session *s, unsigned merged, int night,
                            struct hf_look *look, void *work, struct hj_writer *jpeg)
{
    const struct hb_burst *b = &s->burst;
    const struct cr2_photo *p = &s->frame[b->reference].photo;
    struct hf_photo f = {
        .width = b->width, .height = b->height,
        .black = b->black << HB_OUT_SHIFT, .white = b->white << HB_OUT_SHIFT,
        .balance = { p->balance[0], p->balance[1], p->balance[2] },
        .read_var = b->read_var << (2 * HB_OUT_SHIFT), .shot_gain = b->shot_gain << HB_OUT_SHIFT,
        .shots = 1 + (b->cells ? (unsigned)((uint64_t)(merged - 1) * b->cells_merged / 256 / b->cells) : 0),
        .max_lift = night ? 1280 : 1024, .context = s, .read = hs_merged_rows };
    memcpy(f.colour, hs_colour, sizeof(hs_colour));
    s->merged_rows = 0;
    int ok = hf_analyse(look, &f, work);
    if (ok)
    {
        hj_begin(jpeg, f.width, f.height, 94, p);
        ok = hf_render(look, &f, jpeg) && hj_end(jpeg);
    }
    hs_settle(s);
    return ok;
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
