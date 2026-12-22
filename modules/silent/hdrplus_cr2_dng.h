/* Uncompressed Bayer DNG sink for the full-resolution CR2 merge.
 * A caller provides a private temporary destination and publishes it
 * only after checking the return status and final length. */
#ifndef HDRPLUS_CR2_DNG_H
#define HDRPLUS_CR2_DNG_H

#include "hdrplus_cr2_pair.h"

enum { CR2_DNG_DATA = 512 };

struct cr2_dng
{
    void *context;
    int (*write)(void *context, uint32_t offset, const void *src, unsigned count);
    struct cr2_photo photo;
    uint16_t *line;
    unsigned line_capacity;
};

static inline void cr2_dng_u16(uint8_t *p, unsigned value)
{
    p[0] = value;
    p[1] = value >> 8;
}

static inline void cr2_dng_u32(uint8_t *p, uint32_t value)
{
    cr2_dng_u16(p, value);
    cr2_dng_u16(p + 2, value >> 16);
}

static inline int cr2_dng_header(struct cr2_dng *dng, unsigned black, unsigned white)
{
    static const char model[] = "Canon EOS 5D Mark IV";
    static const int16_t matrix[] = {6446, -366, -864, -4436, 12204, 2513, -952, 2496, 6348};
    const struct cr2_photo *p = &dng->photo;
    if (p->model != 0x80000349 || p->width != 6720 || p->height != 4480 ||
        ((p->x | p->y) & 1) || black >= white || white > 16383 ||
        dng->line_capacity < p->width)
        return 0;
    const unsigned model_at = 304, matrix_at = 336;
    const struct { uint16_t tag, type; uint32_t count, value; } tags[] = {
        {254,   4, 1, 0},
        {256,   4, 1, p->width},
        {257,   4, 1, p->height},
        {258,   3, 1, 16},
        {259,   3, 1, 1},
        {262,   3, 1, 32803},
        {273,   4, 1, CR2_DNG_DATA},
        {274,   3, 1, 1},
        {277,   3, 1, 1},
        {278,   4, 1, p->height},
        {279,   4, 1, p->width * p->height * 2},
        {284,   3, 1, 1},
        {33421, 3, 2, 0x00020002},
        {33422, 1, 4, 0x02010100},
        {50706, 1, 4, 0x00000401},
        {50707, 1, 4, 0x00000101},
        {50708, 2, sizeof(model), model_at},
        {50714, 4, 1, black},
        {50717, 4, 1, white},
        {50721, 10, 9, matrix_at},
        {50778, 3, 1, 21},
    };
    uint8_t header[CR2_DNG_DATA] = {'I', 'I', 42, 0, 8};
    cr2_dng_u16(header + 8, sizeof(tags) / sizeof(tags[0]));
    for (unsigned i = 0; i < sizeof(tags) / sizeof(tags[0]); i++)
    {
        uint8_t *entry = header + 10 + i * 12;
        cr2_dng_u16(entry, tags[i].tag);
        cr2_dng_u16(entry + 2, tags[i].type);
        cr2_dng_u32(entry + 4, tags[i].count);
        cr2_dng_u32(entry + 8, tags[i].value);
    }
    memcpy(header + model_at, model, sizeof(model));
    for (unsigned i = 0; i < sizeof(matrix) / sizeof(matrix[0]); i++)
    {
        cr2_dng_u32(header + matrix_at + i * 8, (uint32_t)matrix[i]);
        cr2_dng_u32(header + matrix_at + i * 8 + 4, 10000);
    }
    return dng->write(dng->context, 0, header, sizeof(header));
}

static inline int cr2_dng_span(void *context, unsigned x, unsigned y,
                               const uint16_t *samples, unsigned count)
{
    struct cr2_dng *dng = context;
    const struct cr2_photo *p = &dng->photo;
    if (y < p->y || y - p->y >= p->height || x + count <= p->x || x >= p->x + p->width)
        return 1;
    unsigned left = x < p->x ? p->x : x;
    unsigned end = x + count < p->x + p->width ? x + count : p->x + p->width;
    unsigned n = end - left;
    if (n > dng->line_capacity)
        return 0;
    uint8_t *out = (void *)dng->line;
    for (unsigned i = 0; i < n; i++)
        cr2_dng_u16(out + i * 2, samples[left - x + i]);
    uint32_t offset = CR2_DNG_DATA + ((y - p->y) * p->width + left - p->x) * 2;
    return dng->write(dng->context, offset, out, n * 2);
}

#endif
