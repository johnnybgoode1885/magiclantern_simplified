/* 16-bit GBRG or BGGR DNG header for a merged 5D4 clip. */
#ifndef LONGEXP_DNG_H
#define LONGEXP_DNG_H
#include <stdint.h>
#include <string.h>
enum { LX_DNG = 1024 };
struct lx_photo { unsigned w, h, black, white, cfa, iso, exposure_us, lift; uint32_t matrix[18]; };

static inline void lx32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

/* The clip stores no white balance here, so start from daylight (D65)
 * computed with the clip's own colour matrix. */
static inline void lx_neutral(const struct lx_photo *p, unsigned white[3])
{
    static const int xyz[] = {9505, 10000, 10891};
    for (unsigned i = 0; i < 3; i++)
    {
        int64_t v = 0;
        for (unsigned k = 0; k < 3; k++)
        {
            const int32_t num = p->matrix[(i * 3 + k) * 2], den = p->matrix[(i * 3 + k) * 2 + 1];
            if (den > 0) v += (int64_t)num * xyz[k] / den;
        }
        white[i] = v > 0 ? v : 10000;
    }
}

static inline void lx_dng(uint8_t *b, const struct lx_photo *p)
{
    static const char model[] = "Canon EOS 5D Mark IV";
    enum { MODEL = 400, MATRIX = 432, NEUTRAL = 512, EXIF = 560, TIME = 620, LIFT = 632 };
    const uint32_t tags[][4] = {
        {254, 4, 1, 0}, {256, 4, 1, p->w}, {257, 4, 1, p->h}, {258, 3, 1, 16}, {259, 3, 1, 1},
        {262, 3, 1, 32803}, {271, 2, 6, MODEL + 24}, {272, 2, sizeof(model), MODEL}, {273, 4, 1, LX_DNG},
        {274, 3, 1, 1}, {277, 3, 1, 1}, {278, 4, 1, p->h}, {279, 4, 1, p->w * p->h * 2}, {284, 3, 1, 1},
        {33421, 3, 2, 0x00020002}, {33422, 1, 4, p->cfa}, {34665, 4, 1, EXIF},
        {50706, 1, 4, 0x00000401}, {50707, 1, 4, 0x00000101}, {50708, 2, sizeof(model), MODEL},
        {50714, 4, 1, p->black}, {50717, 4, 1, p->white}, {50721, 10, 9, MATRIX}, {50728, 5, 3, NEUTRAL}, {50730, 10, 1, LIFT},
        {50778, 3, 1, 21},
    };
    const uint32_t exif[][4] = { {33434, 5, 1, TIME}, {34855, 3, 1, p->iso} };
    memset(b, 0, LX_DNG);
    memcpy(b, "II\x2a\x00\x08", 5);
    const struct { unsigned at, n; const uint32_t (*t)[4]; } ifd[] = {
        {8, sizeof(tags) / sizeof(tags[0]), tags}, {EXIF, sizeof(exif) / sizeof(exif[0]), exif} };
    for (unsigned i = 0; i < 2; i++)
    {
        uint8_t *o = b + ifd[i].at;
        o[0] = ifd[i].n; o += 2;
        for (unsigned k = 0; k < ifd[i].n; k++, o += 12)
        {
            const uint32_t *t = ifd[i].t[k];
            lx32(o, t[0] | t[1] << 16); lx32(o + 4, t[2]); lx32(o + 8, t[3]);
        }
    }
    memcpy(b + MODEL, model, sizeof(model));
    memcpy(b + MODEL + 24, "Canon", 6);
    for (unsigned i = 0; i < 18; i++) lx32(b + MATRIX + i * 4, p->matrix[i]);
    unsigned white[3];
    lx_neutral(p, white);
    for (unsigned i = 0; i < 3; i++)
    {
        lx32(b + NEUTRAL + i * 8, white[i]);
        lx32(b + NEUTRAL + i * 8 + 4, white[1]);
    }
    lx32(b + LIFT, p->lift); lx32(b + LIFT + 4, 1);
    lx32(b + TIME, p->exposure_us); lx32(b + TIME + 4, 1000000);
}
#endif
