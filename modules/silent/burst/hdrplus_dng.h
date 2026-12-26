/* Uncompressed 16-bit Bayer DNG header for a merged 5D4 photo. */
#ifndef HDRPLUS_DNG_H
#define HDRPLUS_DNG_H

#include "hdrplus_cr2_info.h"

enum { HDRPLUS_DNG_DATA = 1024 };

static inline void dng_u16(uint8_t *p, unsigned value)
{
    p[0] = value;
    p[1] = value >> 8;
}

static inline void dng_u32(uint8_t *p, uint32_t value)
{
    dng_u16(p, value);
    dng_u16(p + 2, value >> 16);
}

struct dng_tag { uint16_t tag, type; uint32_t count, value; };

static inline void dng_ifd(uint8_t *p, const struct dng_tag *tags, unsigned count)
{
    dng_u16(p, count);
    for (unsigned i = 0; i < count; i++)
    {
        uint8_t *entry = p + 2 + i * 12;
        dng_u16(entry, tags[i].tag);
        dng_u16(entry + 2, tags[i].type);
        dng_u32(entry + 4, tags[i].count);
        dng_u32(entry + 8, tags[i].value);
    }
    dng_u32(p + 2 + count * 12, 0);
}

static inline void dng_ratio(uint8_t *p, uint32_t num, uint32_t den)
{
    dng_u32(p, num);
    dng_u32(p + 4, den);
}

/* black and white are in output units. lift is a brightness hint for the RAW
 * converter in 1/100 EV; pixel data is not changed by it. */
static inline int hdrplus_dng_header(uint8_t header[HDRPLUS_DNG_DATA], const struct cr2_photo *p,
                                     unsigned black, unsigned white, int lift)
{
    static const char model[] = "Canon EOS 5D Mark IV";
    static const int16_t matrix[] = {6446, -366, -864, -4436, 12204, 2513, -952, 2496, 6348};
    if (p->model != 0x80000349 || p->width != 6720 || p->height != 4480 ||
        ((p->x | p->y) & 1) || black >= white || white > 65535)
        return 0;
    enum { MODEL = 400, DATE = 424, MATRIX = 448, NEUTRAL = 520, LIFT = 544, EXIF = 560, SHOT = 640 };
    const struct dng_tag tags[] = {
        {254,   4, 1, 0},
        {256,   4, 1, p->width},
        {257,   4, 1, p->height},
        {258,   3, 1, 16},
        {259,   3, 1, 1},
        {262,   3, 1, 32803},
        {271,   2, 6, 700},
        {272,   2, sizeof(model), MODEL},
        {273,   4, 1, HDRPLUS_DNG_DATA},
        {274,   3, 1, p->orientation},
        {277,   3, 1, 1},
        {278,   4, 1, p->height},
        {279,   4, 1, p->width * p->height * 2},
        {284,   3, 1, 1},
        {306,   2, 20, DATE},
        {33421, 3, 2, 0x00020002},
        {33422, 1, 4, 0x02010100},
        {34665, 4, 1, EXIF},
        {50706, 1, 4, 0x00000401},
        {50707, 1, 4, 0x00000101},
        {50708, 2, sizeof(model), MODEL},
        {50714, 4, 1, black},
        {50717, 4, 1, white},
        {50721, 10, 9, MATRIX},
        {50728, 5, 3, NEUTRAL},
        {50730, 10, 1, LIFT},
        {50778, 3, 1, 21},
    };
    const struct dng_tag exif[] = {
        {33434, 5, 1, SHOT},
        {33437, 5, 1, SHOT + 8},
        {34855, 3, 1, p->iso},
        {36867, 2, 20, DATE},
    };
    memset(header, 0, HDRPLUS_DNG_DATA);
    memcpy(header, "II\x2a\x00\x08", 5);
    dng_ifd(header + 8, tags, sizeof(tags) / sizeof(tags[0]));
    dng_ifd(header + EXIF, exif, sizeof(exif) / sizeof(exif[0]));
    memcpy(header + MODEL, model, sizeof(model));
    memcpy(header + DATE, p->date, sizeof(p->date));
    memcpy(header + 700, "Canon", 6);
    for (unsigned i = 0; i < 9; i++)
        dng_ratio(header + MATRIX + i * 8, (uint32_t)(int32_t)matrix[i], 10000);
    for (unsigned i = 0; i < 3; i++)
        dng_ratio(header + NEUTRAL + i * 8, p->balance[1], p->balance[i]);
    dng_ratio(header + LIFT, (uint32_t)lift, 100);
    dng_ratio(header + SHOT, p->shutter_num, p->shutter_den);
    dng_ratio(header + SHOT + 8, p->aperture_num, p->aperture_den);
    return 1;
}

#endif
