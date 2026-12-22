/* Full-size CR2 burst metadata and a bounded two-frame Bayer merger. */
#ifndef HDRPLUS_CR2_PAIR_H
#define HDRPLUS_CR2_PAIR_H

#include "hdrplus_cr2.h"

struct cr2_photo
{
    uint32_t model, shutter_num, shutter_den, aperture_num, aperture_den, iso;
    unsigned x, y, width, height;
};

static inline int cr2_ifd_entry(const struct cr2_input *input, uint32_t ifd,
                                unsigned tag, unsigned type, unsigned min_count,
                                uint32_t *value)
{
    uint8_t entry[12];
    if (ifd < 16 || !cr2_read_at(input, ifd, entry, 2))
        return 0;
    unsigned count = cr2_u16(entry);
    if (count > 256 || count * 12u > input->size - ifd - 2)
        return 0;
    for (unsigned i = 0; i < count; i++)
    {
        if (!cr2_read_at(input, ifd + 2 + i * 12, entry, sizeof(entry)))
            return 0;
        uint32_t n = cr2_u32(entry + 4);
        if (cr2_u16(entry) == tag && cr2_u16(entry + 2) == type && n >= min_count)
        {
            *value = type == 3 && n == 1 ? cr2_u16(entry + 8) : cr2_u32(entry + 8);
            return 1;
        }
    }
    return 0;
}

static inline int cr2_photo_info(const struct cr2_bayer *image, struct cr2_photo *photo)
{
    const struct cr2_input *input = &image->input;
    uint8_t data[18];
    uint32_t exif, canon, offset;
    if (!cr2_read_at(input, 4, data, 4) ||
        !cr2_ifd_entry(input, cr2_u32(data), 0x8769, 4, 1, &exif) ||
        !cr2_ifd_entry(input, exif, 0x927c, 7, 4, &canon) ||
        !cr2_ifd_entry(input, canon, 0x10, 4, 1, &photo->model) ||
        !cr2_ifd_entry(input, exif, 0x829a, 5, 1, &offset) ||
        !cr2_read_at(input, offset, data, 8))
        return 0;
    photo->shutter_num = cr2_u32(data);
    photo->shutter_den = cr2_u32(data + 4);
    if (!cr2_ifd_entry(input, exif, 0x829d, 5, 1, &offset) ||
        !cr2_read_at(input, offset, data, 8))
        return 0;
    photo->aperture_num = cr2_u32(data);
    photo->aperture_den = cr2_u32(data + 4);
    if (!cr2_ifd_entry(input, exif, 0x8827, 3, 1, &photo->iso) ||
        !cr2_ifd_entry(input, canon, 0xe0, 3, 9, &offset) ||
        !cr2_read_at(input, offset, data, sizeof(data)) ||
        cr2_u16(data + 2) != image->width || cr2_u16(data + 4) != image->height)
        return 0;
    photo->x = cr2_u16(data + 10);
    photo->y = cr2_u16(data + 12);
    unsigned right = cr2_u16(data + 14), bottom = cr2_u16(data + 16);
    if (right < photo->x || bottom < photo->y || right >= image->width || bottom >= image->height)
        return 0;
    photo->width = right - photo->x + 1;
    photo->height = bottom - photo->y + 1;
    return photo->shutter_num && photo->shutter_den && photo->aperture_num &&
           photo->aperture_den && photo->iso;
}

static inline int cr2_same_exposure(const struct cr2_photo *a, const struct cr2_photo *b)
{
    return a->model == b->model && a->iso == b->iso &&
           a->x == b->x && a->y == b->y && a->width == b->width && a->height == b->height &&
           (uint64_t)a->shutter_num * b->shutter_den == (uint64_t)b->shutter_num * a->shutter_den &&
           (uint64_t)a->aperture_num * b->aperture_den == (uint64_t)b->aperture_num * a->aperture_den;
}

static inline unsigned cr2_raw_difference(unsigned a, unsigned b)
{
    return a >= b ? a - b : b - a;
}

/* On a stationary shot, a single incompatible sample vetoes the whole
 * quad. This keeps CFA colors coherent and preserves the short reference
 * wherever either frame clips or the scene changes. */
static inline void cr2_pair_quad(uint16_t *t, uint16_t *b, const uint16_t *u,
                                 const uint16_t *v, unsigned white, unsigned tolerance)
{
    if (t[0] >= white || t[1] >= white || b[0] >= white || b[1] >= white ||
        u[0] >= white || u[1] >= white || v[0] >= white || v[1] >= white ||
        cr2_raw_difference(t[0], u[0]) > tolerance ||
        cr2_raw_difference(t[1], u[1]) > tolerance ||
        cr2_raw_difference(b[0], v[0]) > tolerance ||
        cr2_raw_difference(b[1], v[1]) > tolerance)
        return;
    t[0] = (t[0] + u[0] + 1u) >> 1;
    t[1] = (t[1] + u[1] + 1u) >> 1;
    b[0] = (b[0] + v[0] + 1u) >> 1;
    b[1] = (b[1] + v[1] + 1u) >> 1;
}

static inline int cr2_line(struct cr2_bayer *image, uint16_t *scan, unsigned *cursor,
                           uint16_t *result, unsigned length)
{
    while (length)
    {
        if (*cursor == image->scan_width)
        {
            if (!cr2_scan_row(image, scan)) return 0;
            *cursor = 0;
        }
        unsigned left = image->scan_width - *cursor;
        unsigned copy = length < left ? length : left;
        memcpy(result, scan + *cursor, copy * sizeof(*result));
        result += copy;
        length -= copy;
        *cursor += copy;
    }
    return 1;
}

/* Four reusable slice lines and two decoder rows. Geometry and fixed
 * exposure metadata must match. A sink publishes only after a successful
 * return, because invalid entropy may be detected at the end of a burst. */
static inline int cr2_merge_pair(struct cr2_bayer *a, struct cr2_bayer *b,
                                  uint16_t *scratch, unsigned capacity,
                                  unsigned white, unsigned tolerance,
                                  cr2_span_sink sink, void *context)
{
    if (!a->components || !b->components || !scratch || !sink ||
        a->width != b->width || a->height != b->height ||
        a->full_slices != b->full_slices || a->slice_width != b->slice_width ||
        a->last_slice != b->last_slice || (a->height & 1) || (a->width & 1) ||
        white > 16383 || !white || !tolerance)
        return 0;
    unsigned span = a->slice_width > a->last_slice ? a->slice_width : a->last_slice;
    if (capacity < a->scan_width + b->scan_width + 4 * span)
        return 0;
    struct cr2_photo pa, pb;
    if (!cr2_photo_info(a, &pa) || !cr2_photo_info(b, &pb) || !cr2_same_exposure(&pa, &pb))
        return 0;
    uint16_t *a_scan = scratch, *b_scan = a_scan + a->scan_width;
    uint16_t *at = b_scan + b->scan_width, *ab = at + span;
    uint16_t *bt = ab + span, *bb = bt + span;
    unsigned ca = a->scan_width, cb = b->scan_width, x = 0;
    for (unsigned slice = 0; slice <= a->full_slices; slice++)
    {
        unsigned line = slice == a->full_slices ? a->last_slice : a->slice_width;
        for (unsigned y = 0; y < a->height; y += 2)
        {
            if (!cr2_line(a, a_scan, &ca, at, line) || !cr2_line(a, a_scan, &ca, ab, line) ||
                !cr2_line(b, b_scan, &cb, bt, line) || !cr2_line(b, b_scan, &cb, bb, line))
                return 0;
            for (unsigned i = 0; i < line; i += 2)
                cr2_pair_quad(at + i, ab + i, bt + i, bb + i, white, tolerance);
            if (!sink(context, x, y, at, line) || !sink(context, x, y + 1, ab, line))
                return 0;
        }
        x += line;
    }
    return ca == a->scan_width && cb == b->scan_width && cr2_end_scan(a) && cr2_end_scan(b);
}

#endif
