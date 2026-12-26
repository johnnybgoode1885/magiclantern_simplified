/* Streaming reader for full-size lossless Bayer strips in Canon CR2.
 * Offsets are absolute. The caller owns file I/O, scratch and the sink.
 * No camera state, metadata inference or output file writes here. */
#ifndef HDRPLUS_CR2_H
#define HDRPLUS_CR2_H

#include <stdint.h>
#include <string.h>
#include "hdrplus_dsp.h"

struct cr2_input
{
    void *context;
    uint32_t size;
    int (*read)(void *context, uint32_t offset, void *dest, unsigned count);
};

enum { CR2_QUICK = 10, CR2_SPAN = 512 };

struct cr2_codes
{
    unsigned first[17], offset[17], count[17];
    uint8_t values[256];
    unsigned present;
    uint32_t quick[1 << CR2_QUICK];     /* by the next bits, see cr2_dc_tables */
};

struct cr2_bayer
{
    struct cr2_input input;
    uint32_t position, end;
    uint32_t start;                     /* of the strip, which ends at end */
    unsigned width, height, scan_width, scan_height, components;
    unsigned full_slices, slice_width, last_slice;
    uint8_t component[4], table[4];
    struct cr2_codes dc[4];
    uint8_t buffer[1024];
    unsigned next, available;
    uint32_t bits;                      /* unread bits from the top, then zeros */
    unsigned held;                      /* how many */
    unsigned marker;                    /* the scan data ended at this marker */
    unsigned rows_read;
    int first[4];
};

/* A sink sees each decoded span in raster coordinates. Span visits are in
 * Canon slice order, so it must not presume monotonically increasing y. */
typedef int (*cr2_span_sink)(void *context, unsigned x, unsigned y,
                             const uint16_t *samples, unsigned count);

static inline unsigned cr2_u16(const uint8_t *p)
{
    return p[0] | (unsigned)p[1] << 8;
}

static inline uint32_t cr2_u32(const uint8_t *p)
{
    return cr2_u16(p) | (uint32_t)cr2_u16(p + 2) << 16;
}

static inline int cr2_read_at(const struct cr2_input *input, uint32_t offset,
                              void *dest, unsigned count)
{
    return offset <= input->size && count <= input->size - offset &&
           input->read(input->context, offset, dest, count);
}

/* Canon's header records the RAW IFD directly. Follow neither the
 * preview chain nor arbitrary maker-note offsets. */
static inline int cr2_strip(struct cr2_bayer *image)
{
    uint8_t header[16], entry[12];
    const struct cr2_input *input = &image->input;
    if (!cr2_read_at(input, 0, header, sizeof(header)) ||
        memcmp(header, "II\x2a\x00", 4) || memcmp(header + 8, "CR\x02\x00", 4))
        return 0;
    uint32_t ifd = cr2_u32(header + 12);
    if (ifd < sizeof(header) || !cr2_read_at(input, ifd, entry, 2))
        return 0;
    unsigned count = cr2_u16(entry);
    if (!count || count > 128 || (uint32_t)count * 12 > input->size - ifd - 2)
        return 0;
    uint32_t offset = 0, size = 0, slices = 0;
    for (unsigned i = 0; i < count; i++)
    {
        if (!cr2_read_at(input, ifd + 2 + 12 * i, entry, sizeof(entry)))
            return 0;
        unsigned tag = cr2_u16(entry), type = cr2_u16(entry + 2);
        uint32_t n = cr2_u32(entry + 4), value = cr2_u32(entry + 8);
        switch (tag)
        {
            case 0x111:
                if (offset || type != 4 || n != 1) return 0;
                offset = value;
                break;
            case 0x117:
                if (size || type != 4 || n != 1) return 0;
                size = value;
                break;
            case 0xc640:
                if (slices || type != 3 || n != 3 || !value) return 0;
                slices = value;
                break;
        }
    }
    if (offset < sizeof(header) || size < 4 || offset > input->size || size > input->size - offset)
        return 0;
    image->position = image->start = offset;
    image->end = offset + size;
    if (slices)
    {
        if (!cr2_read_at(input, slices, entry, 6))
            return 0;
        image->full_slices = cr2_u16(entry);
        image->slice_width = cr2_u16(entry + 2);
        image->last_slice = cr2_u16(entry + 4);
        if (image->full_slices > 32 || (image->full_slices && !image->slice_width) ||
            !image->last_slice || ((image->slice_width | image->last_slice) & 1))
            return 0;
    }
    return 1;
}

static inline int cr2_dc_tables(struct cr2_bayer *image, uint32_t start, unsigned length)
{
    uint8_t spec[17];
    while (length)
    {
        if (length < sizeof(spec) ||
            !cr2_read_at(&image->input, start, spec, sizeof(spec)) || spec[0] >= 4)
            return 0;
        struct cr2_codes *codes = &image->dc[spec[0]];
        unsigned code = 0, used = 0;
        for (unsigned bits = 1; bits <= 16; bits++)
        {
            code <<= 1;
            codes->first[bits] = code;
            codes->offset[bits] = used;
            codes->count[bits] = spec[bits];
            code += spec[bits];
            used += spec[bits];
            if (code > (1u << bits) || used > sizeof(codes->values))
                return 0;
        }
        if (!used || used > length - sizeof(spec) ||
            !cr2_read_at(&image->input, start + sizeof(spec), codes->values, used))
            return 0;
        for (unsigned i = 0; i < used; i++)
            if (codes->values[i] > 14)
                return 0;
        /* Codes of one table fill the short lookup, longer ones search. */
        for (unsigned k = 0; k < 1u << CR2_QUICK; k++)
            codes->quick[k] = 255u << 16;
        for (unsigned bits = 1; bits <= CR2_QUICK; bits++)
            for (unsigned i = 0; i < codes->count[bits]; i++)
            {
                /* bits used << 16 | 32 - length << 8 | code length */
                const unsigned length = codes->values[codes->offset[bits] + i];
                const unsigned entry = (bits + length) << 16 | (32 - length) << 8 | bits;
                const unsigned from = (codes->first[bits] + i) << (CR2_QUICK - bits);
                for (unsigned k = 0; k < 1u << (CR2_QUICK - bits); k++)
                    codes->quick[from + k] = entry;
            }
        codes->present = 1;
        start += sizeof(spec) + used;
        length -= sizeof(spec) + used;
    }
    return 1;
}

static inline int cr2_open_bayer(struct cr2_bayer *image, const struct cr2_input *input)
{
    memset(image, 0, sizeof(*image));
    image->input = *input;
    uint8_t data[32];
    if (!cr2_strip(image) || !cr2_read_at(input, image->position, data, 2) ||
        data[0] != 0xff || data[1] != 0xd8)
        return 0;
    image->position += 2;
    while (image->end - image->position >= 4)
    {
        if (!cr2_read_at(input, image->position, data, 4) || data[0] != 0xff)
            return 0;
        unsigned marker = data[1], length = (unsigned)data[2] << 8 | data[3];
        uint32_t start = image->position + 4;
        if (length < 2 || length > image->end - image->position - 2)
            return 0;
        image->position += 2 + length;
        length -= 2;
        if (marker == 0xc4)
        {
            if (!cr2_dc_tables(image, start, length))
                return 0;
        }
        else if (marker == 0xc3)
        {
            if (image->components || length < 6 || length > sizeof(data) ||
                !cr2_read_at(input, start, data, length) || data[0] != 14)
                return 0;
            unsigned components = data[5];
            if ((components != 2 && components != 4) || length != 6 + 3 * components)
                return 0;
            image->components = components;
            image->scan_height = (unsigned)data[1] << 8 | data[2];
            image->scan_width = (((unsigned)data[3] << 8) | data[4]) * components;
            if (!image->scan_width || image->scan_width > 16384 ||
                !image->scan_height || image->scan_height > 8192)
                return 0;
            for (unsigned i = 0; i < components; i++)
            {
                const uint8_t *c = data + 6 + 3 * i;
                if (c[1] != 0x11 || c[2] != 0)
                    return 0;
                for (unsigned k = 0; k < i; k++)
                    if (c[0] == image->component[k]) return 0;
                image->component[i] = c[0];
            }
        }
        else if (marker == 0xda)
        {
            unsigned n = image->components;
            if (!n || length != 4 + 2 * n || !cr2_read_at(input, start, data, length) ||
                data[0] != n || data[1 + 2 * n] != 1 || data[2 + 2 * n] || data[3 + 2 * n])
                return 0;
            for (unsigned i = 0; i < n; i++)
            {
                unsigned table = data[2 + 2 * i] >> 4;
                if (data[1 + 2 * i] != image->component[i] || (data[2 + 2 * i] & 15) ||
                    table >= 4 || !image->dc[table].present)
                    return 0;
                image->table[i] = table;
            }
            if (!image->last_slice)
                image->last_slice = image->scan_width;
            image->width = image->full_slices * image->slice_width + image->last_slice;
            uint32_t pixels = image->scan_width * image->scan_height;
            if (!image->width || image->width > 8192 || pixels % image->width)
                return 0;
            image->height = pixels / image->width;
            for (unsigned i = 0; i < n; i++)
                image->first[i] = 8192;
            return image->height <= 8192;
        }
        else if ((marker < 0xe0 || marker > 0xef) && marker != 0xfe)
            return 0;     /* Other predictors, restart and subsampling need another decoder. */
    }
    return 0;
}

static inline int cr2_byte(struct cr2_bayer *image)
{
    if (image->next == image->available)
    {
        unsigned left = image->end - image->position;
        unsigned n = left < sizeof(image->buffer) ? left : sizeof(image->buffer);
        if (!n || !cr2_read_at(&image->input, image->position, image->buffer, n))
            return -1;
        image->position += n;
        image->next = 0;
        image->available = n;
    }
    return image->buffer[image->next++];
}

/* Top the bits up to at least 17, unless the scan data ends first. */
static inline void cr2_fill(struct cr2_bayer *image)
{
    while (image->held <= 24 && !image->marker)
    {
        const int byte = cr2_byte(image);
        if (byte == 255)
        {
            const int next = cr2_byte(image);
            if (next)
            {
                image->marker = next < 0 ? 256 : next;
                return;
            }
        }
        if (byte < 0)
        {
            image->marker = 256;
            return;
        }
        image->bits |= (uint32_t)byte << (24 - image->held);
        image->held += 8;
    }
}

/* Any code and difference, checked against the end of the data. */
static inline int cr2_delta(struct cr2_bayer *image, const struct cr2_codes *codes, int *diff)
{
    cr2_fill(image);
    for (unsigned n = 1; n <= 16 && n <= image->held; n++)
    {
        const unsigned index = (image->bits >> (32 - n)) - codes->first[n];
        if (index >= codes->count[n]) continue;
        const unsigned length = codes->values[codes->offset[n] + index];
        image->bits <<= n;
        image->held -= n;
        cr2_fill(image);
        if (length > image->held)
            return 0;
        int value = 0;
        if (length)
        {
            value = image->bits >> (32 - length);
            image->bits <<= length;
            image->held -= length;
            if (value < 1 << (length - 1))
                value -= (1 << length) - 1;
        }
        *diff = value;
        return 1;
    }
    return 0;
}

/* Samples from to end of a row. out[-1] to out[-4] are the ones before.
 * Predictor 1 needs only the previous row's first sample per component. */
static inline int cr2_scan_part(struct cr2_bayer *image, uint16_t *out, unsigned from, unsigned end)
{
    if (image->rows_read >= image->scan_height)
        return 0;
    const unsigned n = image->components;
    const struct cr2_codes *codes[4];
    unsigned seen = 0;
    uint16_t *const row = out - from;
    for (unsigned c = 0; c < n; c++)
        codes[c] = &image->dc[image->table[c]];
    for (unsigned x = from; x < end; )
    {
#if HD_ARM
        if (x >= 4 && !(x & 1) && n == 4 && codes[0] == codes[2] && codes[1] == codes[3])
        {
            /* From the second group on, the last values are in the row. */
            const unsigned held = image->marker ? 0 : image->available;
            struct hd_run run = { image->bits, image->held, image->buffer + image->next,
                                  image->buffer + (held ? held - 2 : 0), codes[0]->quick,
                                  codes[1]->quick, seen, row + x, row + end };
            if (held < 2) run.last = run.in - 1;
            hdrplus_decode_run(&run);
            image->bits = run.bits;
            image->held = run.held;
            image->next = run.in - image->buffer;
            seen = run.seen;
            x = run.out - row;
            if (x >= end) break;
        }
#endif
        /* Any code, near the end of the buffer too. */
        const unsigned c = x % n;
        int diff;
        if (!cr2_delta(image, codes[c], &diff)) return 0;
        const unsigned value = (x < n ? image->first[c] : row[x - n]) + diff;
        seen |= value;
        if (x < n) image->first[c] = value;
        row[x++] = value;
    }
    image->rows_read += end == image->scan_width;
    return seen < 16384;
}

/* Only padding may be left, then the end marker. */
static inline int cr2_end_scan(struct cr2_bayer *image)
{
    if (image->rows_read != image->scan_height)
        return 0;
    if (!image->marker && image->held < 8)
        cr2_fill(image);
    while (image->marker == 255)
    {
        const int byte = cr2_byte(image);
        image->marker = byte < 0 ? 256 : byte;
    }
    return image->held < 8 && image->marker == 0xd9;
}

/* Hands out short spans, which stay in the cache until they are used. */
static inline int cr2_decode_bayer(struct cr2_bayer *image, cr2_span_sink sink, void *context)
{
    uint16_t held[4 + CR2_SPAN] __attribute__((aligned(4))), *const part = held + 4;
    const unsigned width = image->scan_width;
    if (!image->components || !sink)
        return 0;
    unsigned sx = 0, sy = 0, slice = 0, slice_start = 0;
    for (unsigned y = 0; y < image->scan_height; y++)
        for (unsigned from = 0; from < width; from += CR2_SPAN)
        {
            const unsigned count = width - from < CR2_SPAN ? width - from : CR2_SPAN;
            if (!cr2_scan_part(image, part, from, from + count)) return 0;
            for (unsigned offset = 0; offset < count; )
            {
                if (slice > image->full_slices)
                    return 0;
                unsigned line = slice == image->full_slices ? image->last_slice : image->slice_width;
                unsigned take = count - offset < line - sx ? count - offset : line - sx;
                if (!sink(context, slice_start + sx, sy, part + offset, take))
                    return 0;
                offset += take;
                sx += take;
                if (sx == line)
                {
                    sx = 0;
                    if (++sy == image->height)
                    {
                        sy = 0;
                        slice_start += line;
                        slice++;
                    }
                }
            }
            memcpy(held, part + CR2_SPAN - 4, 8);
        }
    return slice == image->full_slices + 1 && cr2_end_scan(image);
}

#endif
