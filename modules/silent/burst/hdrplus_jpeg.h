/* Baseline 4:2:0 JPEG writer for the finished HDR+ photo. Integer only,
 * streaming, standard tables. Not thread safe per writer. */
#ifndef HDRPLUS_JPEG_H
#define HDRPLUS_JPEG_H

#include "hdrplus_dng.h"
#include "hdrplus_dsp.h"

enum { HJ_BUFFER = 1 << 20 };

struct hj_writer
{
#ifdef HJ_FILMLOOK
    char description[96];
#endif
    void *context;
    int (*write)(void *context, const void *data, unsigned bytes);
    uint8_t *out;           /* HJ_BUFFER bytes */
    unsigned filled, failed;
    uint32_t bits;
    int count;
    int dc[3];
    uint8_t quant[2][64];
    uint32_t scale[2][64];  /* 2^19 / quant, rounded, in zigzag order */
    int small[2][64];       /* coefficients up to this round to zero, the same order */
    uint16_t code[2][2][256];
    uint8_t length[2][2][256];
};

static const uint8_t hj_zigzag[64] = {
    0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27,
    20, 13, 6, 7, 14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63 };

/* ITU T.81 annex K, in natural order. */
static const uint8_t hj_quant[2][64] = {
    { 16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55, 14, 13, 16, 24, 40, 57, 69, 56,
      14, 17, 22, 29, 51, 87, 80, 62, 18, 22, 37, 56, 68, 109, 103, 77, 24, 35, 55, 64, 81, 104, 113, 92,
      49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99 },
    { 17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99, 24, 26, 56, 99, 99, 99, 99, 99,
      47, 66, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
      99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99 } };
static const uint8_t hj_dc_bits[2][16] = {
    { 0, 1, 5, 1, 1, 1, 1, 1, 1 }, { 0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1 } };
static const uint8_t hj_ac_bits[2][16] = {
    { 0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d },
    { 0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77 } };
static const uint8_t hj_ac_values[2][162] = {
    { 0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07,
      0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0,
      0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28,
      0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49,
      0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69,
      0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89,
      0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7,
      0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5,
      0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2,
      0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8,
      0xf9, 0xfa },
    { 0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71,
      0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0,
      0x15, 0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26,
      0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48,
      0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68,
      0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87,
      0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5,
      0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3,
      0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda,
      0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8,
      0xf9, 0xfa } };

static inline void hj_flush(struct hj_writer *j)
{
    if (j->filled && !j->failed && !j->write(j->context, j->out, j->filled))
        j->failed = 1;
    j->filled = 0;
}

static inline void hj_byte(struct hj_writer *j, unsigned v)
{
    j->out[j->filled++] = v;
    if (j->filled == HJ_BUFFER)
        hj_flush(j);
}

static inline void hj_word(struct hj_writer *j, unsigned v)
{
    hj_byte(j, v >> 8);
    hj_byte(j, v & 255);
}

/* bits holds the next 32 bits of the file, the lowest count of them unset.
 * length is 1 to 31. */
static inline void hj_put(struct hj_writer *j, uint32_t value, int length)
{
    j->count -= length;
    if (j->count >= 0)
    {
        j->bits |= value << j->count;
        return;
    }
    const uint32_t v = j->bits | value >> -j->count;
    j->count += 32;
    j->bits = value << j->count;
    if (((~v - 0x01010101u) & v & 0x80808080u) || j->filled + 4 >= HJ_BUFFER)
    {
        for (int i = 24; i >= 0; i -= 8)
        {
            hj_byte(j, v >> i & 255);
            if ((v >> i & 255) == 255) hj_byte(j, 0);
        }
        return;
    }
    uint8_t *out = j->out + j->filled;
    out[0] = v >> 24;
    out[1] = v >> 16;
    out[2] = v >> 8;
    out[3] = v;
    j->filled += 4;
}

/* Shooting data as EXIF. p may be NULL. */
static inline void hj_exif(struct hj_writer *j, const struct cr2_photo *p,
                           unsigned width, unsigned height)
{
    enum { SIZE = 416, EXIF = 104, MAKE = 208, MODEL = 224, DATE = 248, DATED = 272, SHOT = 296 };
    static const char model[] = "Canon EOS 5D Mark IV";
    uint8_t t[SIZE] = {0};
    const struct dng_tag tags[] = {
#ifdef HJ_FILMLOOK
        {270, 2, strlen(j->description) + 1, 320},
#endif
        {271, 2, 6, MAKE},
        {272, 2, sizeof(model), MODEL},
        {274, 3, 1, p->orientation},
#ifdef HJ_FILMLOOK
        {305, 2, sizeof("Filmlook"), DATED},
#else
        {305, 2, 5, DATED},
#endif
        {306, 2, 20, DATE},
        {34665, 4, 1, EXIF},
    };
    const struct dng_tag exif[] = {
        {33434, 5, 1, SHOT},
        {33437, 5, 1, SHOT + 8},
        {34855, 3, 1, p->iso},
        {36864, 7, 4, 0x30333230},
        {36867, 2, 20, DATE},
        {40961, 3, 1, 1},
        {40962, 4, 1, width},
        {40963, 4, 1, height},
    };
    memcpy(t, "II\x2a\x00\x08", 5);
    dng_ifd(t + 8, tags, sizeof(tags) / sizeof(tags[0]));
    dng_ifd(t + EXIF, exif, sizeof(exif) / sizeof(exif[0]));
    memcpy(t + MAKE, "Canon", 6);
    memcpy(t + MODEL, model, sizeof(model));
    memcpy(t + DATE, p->date, sizeof(p->date));
#ifdef HJ_FILMLOOK
    memcpy(t + DATED, "Filmlook", sizeof("Filmlook"));
    memcpy(t + 320, j->description, sizeof(j->description));
#else
    memcpy(t + DATED, "HDR+", 5);
#endif
    dng_ratio(t + SHOT, p->shutter_num, p->shutter_den);
    dng_ratio(t + SHOT + 8, p->aperture_num, p->aperture_den);
    hj_word(j, 0xffe1);
    hj_word(j, 2 + 6 + SIZE);
    for (unsigned i = 0; i < 6; i++) hj_byte(j, "Exif\0"[i]);
    for (unsigned i = 0; i < SIZE; i++) hj_byte(j, t[i]);
}

static inline void hj_huffman(struct hj_writer *j, unsigned ac, unsigned k)
{
    const uint8_t *bits = ac ? hj_ac_bits[k] : hj_dc_bits[k];
    unsigned total = 0, code = 0, n = 0;
    for (unsigned i = 0; i < 16; i++) total += bits[i];
    hj_word(j, 0xffc4);
    hj_word(j, 19 + total);
    hj_byte(j, ac << 4 | k);
    for (unsigned i = 0; i < 16; i++) hj_byte(j, bits[i]);
    memset(j->length[ac][k], 0, 256);
    for (unsigned i = 0; i < 16; i++, code <<= 1)
        for (unsigned c = 0; c < bits[i]; c++, n++)
        {
            const unsigned v = ac ? hj_ac_values[k][n] : n;
            hj_byte(j, v);
            j->code[ac][k][v] = code++;
            j->length[ac][k][v] = i + 1;
        }
}

/* context, write and out must be set. */
static inline void hj_begin(struct hj_writer *j, unsigned width, unsigned height,
                            unsigned quality, const struct cr2_photo *photo)
{
    j->filled = j->failed = j->bits = 0;
    j->count = 32;
    memset(j->dc, 0, sizeof(j->dc));
    hj_word(j, 0xffd8);
    if (photo)
        hj_exif(j, photo, width, height);
    const unsigned percent = quality < 50 ? 5000 / quality : 200 - 2 * quality;
    for (unsigned t = 0; t < 2; t++)
    {
        hj_word(j, 0xffdb);
        hj_word(j, 67);
        hj_byte(j, t);
        for (unsigned i = 0; i < 64; i++)
        {
            unsigned q = (hj_quant[t][i] * percent + 50) / 100;
            j->quant[t][i] = q < 1 ? 1 : q > 255 ? 255 : q;
        }
        for (unsigned i = 0; i < 64; i++)
        {
            const unsigned q = j->quant[t][hj_zigzag[i]];
            hj_byte(j, q);
            j->scale[t][i] = ((1u << 19) + q / 2) / q;
            j->small[t][i] = ((1u << 22) + j->scale[t][i] - 1) / j->scale[t][i] - 1;
        }
    }
    hj_word(j, 0xffc0);
    hj_word(j, 17);
    hj_byte(j, 8);
    hj_word(j, height);
    hj_word(j, width);
    hj_byte(j, 3);
    for (unsigned c = 0; c < 3; c++)
    {
        hj_byte(j, c + 1);
        hj_byte(j, c ? 0x11 : 0x22);
        hj_byte(j, !!c);
    }
    for (unsigned k = 0; k < 2; k++)
    {
        hj_huffman(j, 0, k);
        hj_huffman(j, 1, k);
    }
    hj_word(j, 0xffda);
    hj_word(j, 12);
    hj_byte(j, 3);
    for (unsigned c = 0; c < 3; c++)
    {
        hj_byte(j, c + 1);
        hj_byte(j, c ? 0x11 : 0x00);
    }
    hj_byte(j, 0);
    hj_byte(j, 63);
    hj_byte(j, 0);
}

/* 8-point DCTs of the rows of in, to the columns of out. Gain sqrt(8), 13-bit
 * cosines. Two inputs may be too large to add as halves only in the second
 * pass, in the rows of the lowest and the middle frequency, and only for
 * strong colours. Those are done one by one. */
static inline void hj_dct(const int16_t *in, int16_t *out, unsigned shift)
{
#define K(a, b) ((uint32_t)(uint16_t)(a) | (uint32_t)(uint16_t)(b) << 16)
    const int r = 1 << (shift - 1);
    for (unsigned i = 0; i < 8; i++, in += 8, out++)
    {
        if (shift == 16 && !(i & 3))
        {
            const int a0 = in[0] + in[7], a1 = in[1] + in[6], a2 = in[2] + in[5], a3 = in[3] + in[4];
            const int b0 = in[0] - in[7], b1 = in[1] - in[6], b2 = in[2] - in[5], b3 = in[3] - in[4];
            out[0]  = ((a0 + a1 + a2 + a3) * 8192 + r) >> shift;
            out[8]  = (b0 * 11363 + b1 * 9633 + b2 * 6436 + b3 * 2260 + r) >> shift;
            out[16] = ((a0 - a3) * 10703 + (a1 - a2) * 4433 + r) >> shift;
            out[24] = (b0 * 9633 - b1 * 2260 - b2 * 11363 - b3 * 6436 + r) >> shift;
            out[32] = ((a0 - a1 - a2 + a3) * 8192 + r) >> shift;
            out[40] = (b0 * 6436 - b1 * 11363 + b2 * 2260 + b3 * 9633 + r) >> shift;
            out[48] = ((a0 - a3) * 4433 - (a1 - a2) * 10703 + r) >> shift;
            out[56] = (b0 * 2260 - b1 * 6436 + b2 * 9633 - b3 * 11363 + r) >> shift;
            continue;
        }
        const hd_pair *p = (const hd_pair *)(const void *)in;
        const uint32_t v01 = p[0], v23 = p[1], v54 = hd_swap(p[2]), v76 = hd_swap(p[3]);
        const uint32_t a01 = hd_add2(v01, v76), a23 = hd_add2(v23, v54);
        const uint32_t b01 = hd_sub2(v01, v76), b23 = hd_sub2(v23, v54);
        out[0]  = hd_dual(hd_dual(r, a01, K(8192, 8192)), a23, K(8192, 8192)) >> shift;
        out[8]  = hd_dual(hd_dual(r, b01, K(11363, 9633)), b23, K(6436, 2260)) >> shift;
        out[16] = hd_dual(hd_dual(r, a01, K(10703, 4433)), a23, K(-4433, -10703)) >> shift;
        out[24] = hd_dual(hd_dual(r, b01, K(9633, -2260)), b23, K(-11363, -6436)) >> shift;
        out[32] = hd_dual(hd_dual(r, a01, K(8192, -8192)), a23, K(-8192, 8192)) >> shift;
        out[40] = hd_dual(hd_dual(r, b01, K(6436, -11363)), b23, K(2260, 9633)) >> shift;
        out[48] = hd_dual(hd_dual(r, a01, K(4433, -10703)), a23, K(10703, -4433)) >> shift;
        out[56] = hd_dual(hd_dual(r, b01, K(2260, -6436)), b23, K(9633, -11363)) >> shift;
    }
#undef K
}

/* 64 samples, zero-centred, 4 fraction bits, word aligned. */
static inline void hj_block(struct hj_writer *j, unsigned channel, const int16_t *in)
{
    const unsigned t = !!channel;
    int16_t half[64] __attribute__((aligned(4))), v[64];
    hj_dct(in, half, 13);
    hj_dct(half, v, 16);
    /* gain is now 8 (DCT) * 16 (fraction) / 8 */
    const uint32_t *scale = j->scale[t];
    const int *small = j->small[t];
    unsigned last = 0;
    for (unsigned i = 0; i < 64; i++)
    {
        const int c = v[hj_zigzag[i]];
        if (i && (unsigned)(c + small[i]) <= 2u * small[i])
            continue;
        /* m < 2^15, scale <= 2^19: keep the product in 32 bits */
        const unsigned m = c < 0 ? -c : c;
        int q = ((uint64_t)m * scale[i] + (1u << 22)) >> 23;
        if (q > (i ? 1023 : 2047)) q = i ? 1023 : 2047;
        if (c < 0) q = -q;
        unsigned run = 0;
        if (!i)
        {
            const int d = q - j->dc[channel];
            j->dc[channel] = q;
            q = d;
        }
        else
        {
            run = i - last - 1;
            last = i;
        }
        for (; run > 15; run -= 16)
            hj_put(j, j->code[1][t][0xf0], j->length[1][t][0xf0]);
        const unsigned size = q ? 32 - __builtin_clz(q < 0 ? -q : q) : 0;
        const unsigned symbol = run << 4 | size;
        hj_put(j, (uint32_t)j->code[!!i][t][symbol] << size | ((q < 0 ? q - 1 : q) & ((1u << size) - 1)),
               j->length[!!i][t][symbol] + size);
    }
    if (last != 63)
        hj_put(j, j->code[1][t][0], j->length[1][t][0]);
}

static inline int hj_end(struct hj_writer *j)
{
    /* Ones up to a whole byte, then what is left. */
    if (j->count & 7)
        hj_put(j, (1u << (j->count & 7)) - 1, j->count & 7);
    for (int i = 24; i >= j->count; i -= 8)
    {
        hj_byte(j, j->bits >> i & 255);
        if ((j->bits >> i & 255) == 255) hj_byte(j, 0);
    }
    hj_word(j, 0xffd9);
    hj_flush(j);
    return !j->failed;
}

#endif
