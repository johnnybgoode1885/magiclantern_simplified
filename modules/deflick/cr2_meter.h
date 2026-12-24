/* Exposure meter for a saved CR2, using the small linear RGB image that
 * Canon stores in its third IFD. Reads about 730 KB instead of decoding the
 * RAW. No camera state here: tests/meter.c runs the same code on a computer. */
#ifndef DEFLICK_CR2_METER_H
#define DEFLICK_CR2_METER_H

#include "../silent/hdrplus_cr2_pair.h"

enum { CR2_METER_LEVELS = 16384, CR2_METER_BLACK_WORD = 0x146, CR2_METER_COLOR_DATA = 13 };

struct cr2_meter
{
    int level;      /* green percentile on the RAW scale, black included */
    int black;      /* from the file's own color data */
};

/* The recorded black level is 512 at ISO 100 and 200 but 2048 at ISO 800,
 * so take it from the file. Color data version 13 is the 5D4 layout. */
static inline int cr2_meter_black(const struct cr2_input *input)
{
    uint8_t d[8];
    uint32_t exif, canon, color;
    if (!cr2_read_at(input, 4, d, 4) ||
        !cr2_ifd_entry(input, cr2_u32(d), 0x8769, 4, 1, &exif) ||
        !cr2_ifd_entry(input, exif, 0x927c, 7, 4, &canon) ||
        !cr2_ifd_entry(input, canon, 0x4001, 3, CR2_METER_BLACK_WORD + 4, &color) ||
        !cr2_read_at(input, color, d, 2) || cr2_u16(d) != CR2_METER_COLOR_DATA ||
        !cr2_read_at(input, color + CR2_METER_BLACK_WORD * 2, d, 8))
        return 0;
    unsigned black = (cr2_u16(d) + cr2_u16(d + 2) + cr2_u16(d + 4) + cr2_u16(d + 6) + 2) / 4;
    return black >= 64 && black <= 4096 ? (int)black : 0;
}

/* raw is scratch space. histogram holds CR2_METER_LEVELS counters.
 * io_size must be a multiple of 6. Returns 0 if the file is incomplete or
 * is not laid out like the full-size 5D4 files this was checked with. */
static inline int cr2_meter_green(const struct cr2_input *input, struct cr2_bayer *raw,
                                  uint32_t *histogram, uint8_t *io, unsigned io_size,
                                  unsigned percentile, struct cr2_meter *result)
{
    uint8_t d[6];
    uint32_t ifd, width, height, bits, packing, samples, offset, bytes;

    /* the RAW strip must end inside the file, or Canon is still writing */
    memset(raw, 0, sizeof(*raw));
    raw->input = *input;
    if (!cr2_strip(raw))
        return 0;

    result->black = cr2_meter_black(input);
    if (!result->black || !cr2_read_at(input, 4, d, 4))
        return 0;
    ifd = cr2_u32(d);
    for (int i = 0; i < 2; i++)
    {
        if (ifd < 16 || !cr2_read_at(input, ifd, d, 2) ||
            !cr2_read_at(input, ifd + 2 + cr2_u16(d) * 12, d, 4))
            return 0;
        ifd = cr2_u32(d);
    }
    if (!cr2_ifd_entry(input, ifd, 0x100, 3, 1, &width) ||
        !cr2_ifd_entry(input, ifd, 0x101, 3, 1, &height) ||
        !cr2_ifd_entry(input, ifd, 0x102, 3, 3, &bits) ||
        !cr2_ifd_entry(input, ifd, 0x103, 3, 1, &packing) ||
        !cr2_ifd_entry(input, ifd, 0x111, 4, 1, &offset) ||
        !cr2_ifd_entry(input, ifd, 0x115, 3, 1, &samples) ||
        !cr2_ifd_entry(input, ifd, 0x117, 4, 1, &bytes) ||
        !cr2_read_at(input, bits, d, 6) ||
        cr2_u16(d) != 16 || cr2_u16(d + 2) != 16 || cr2_u16(d + 4) != 16 ||
        packing != 1 || samples != 3 || !width || !height || width > 2048 || height > 2048 ||
        bytes != width * height * 6 || !io_size || io_size % 6)
        return 0;

    memset(histogram, 0, CR2_METER_LEVELS * sizeof(*histogram));
    for (uint32_t done = 0; done < bytes; )
    {
        unsigned n = bytes - done < io_size ? bytes - done : io_size;
        if (!cr2_read_at(input, offset + done, io, n))
            return 0;
        for (unsigned i = 2; i < n; i += 6)
        {
            unsigned green = cr2_u16(io + i);
            histogram[green < CR2_METER_LEVELS ? green : CR2_METER_LEVELS - 1]++;
        }
        done += n;
    }

    uint32_t wanted = width * height * percentile / 100, seen = 0;
    int level = 0;
    while (level < CR2_METER_LEVELS - 1 && (seen += histogram[level]) < wanted)
        level++;

    /* Green here is 0.8455 of the RAW value above black, measured on 5D4
     * files at ISO 100, 200 and 800. Undo that to keep the menu's EV scale. */
    result->level = result->black + (level - result->black) * 10000 / 8455;
    return 1;
}

#endif
