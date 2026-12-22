/* Fixed-exposure HDR+ for the 5D4 packed RAW12 recorder.
 * Each Bayer quad uses one motion/clipping decision across its four colors. */
#ifndef HDRPLUS_RAW12_H
#define HDRPLUS_RAW12_H

#include <stdint.h>

struct hdrplus_input
{
    const uint16_t *pixels;
    int dx, dy;
};

static inline unsigned hdrplus_raw12_pixel(const uint16_t *row, int x)
{
    const uint16_t *group = row + (x / 4) * 3;
    switch (x & 3)
    {
        case 0: return group[0] >> 4;
        case 1: return ((group[0] & 15) << 8) | (group[1] >> 8);
        case 2: return ((group[1] & 255) << 4) | (group[2] >> 12);
        default: return group[2] & 4095;
    }
}

static inline void hdrplus_raw12_pack(uint16_t *group, const unsigned p[4])
{
    group[0] = (p[0] << 4) | (p[1] >> 8);
    group[1] = (p[1] << 8) | (p[2] >> 4);
    group[2] = (p[2] << 12) | p[3];
}

static inline unsigned hdrplus_difference(unsigned a, unsigned b)
{
    return a > b ? a - b : b - a;
}

/* Search even offsets only, preserving the CFA phase. Reject ambiguous
 * registration and whole-frame changes such as cuts or exposure steps. */
static inline int hdrplus_align(const uint16_t *base, struct hdrplus_input *input,
                                int width, int height)
{
    if (width < 64 || height < 64 || (width & 3))
        return 0;
    int pitch = width * 3 / 4;
    unsigned best = UINT32_MAX, runner_up = UINT32_MAX, samples = 0;
    for (int dy = -8; dy <= 8; dy += 2)
    {
        for (int dx = -8; dx <= 8; dx += 2)
        {
            unsigned error = 0;
            samples = 0;
            for (int y = 8; y < height - 8; y += 24)
            {
                const uint16_t *a = base + y * pitch;
                const uint16_t *b = input->pixels + (y + dy) * pitch;
                for (int x = 8; x < width - 8; x += 26)
                {
                    unsigned d = hdrplus_difference(hdrplus_raw12_pixel(a, x),
                                                    hdrplus_raw12_pixel(b, x + dx));
                    error += d > 256 ? 256 : d;
                    samples++;
                }
            }
            if (error < best)
            {
                runner_up = best;
                best = error;
                input->dx = dx;
                input->dy = dy;
            }
            else if (error < runner_up)
                runner_up = error;
        }
    }
    return best <= 32 * samples && runner_up > best + samples / 2 + best / 16;
}

static inline int hdrplus_consecutive(uint32_t previous, uint32_t current)
{
    uint32_t delta = current - previous;
    return delta >= 30000 && delta <= 50000;
}

/* Reference may be overwritten. All donors must be distinct and immutable.
 * The current packed group is read completely before it is written. */
static inline void hdrplus_merge(uint16_t *base, const struct hdrplus_input *inputs,
                                 unsigned count, int width, int height, unsigned white)
{
    int pitch = width * 3 / 4;
    const unsigned tolerance = 24;
    for (int y = 0; y + 1 < height; y += 2)
    {
        uint16_t *top = base + y * pitch;
        uint16_t *bottom = top + pitch;
        for (int x = 0; x < width; x += 4)
        {
            unsigned a[4], b[4];
            for (int k = 0; k < 4; k++)
            {
                a[k] = hdrplus_raw12_pixel(top, x + k);
                b[k] = hdrplus_raw12_pixel(bottom, x + k);
            }
            for (int quad = 0; quad < 4; quad += 2)
            {
                unsigned reference[] = {a[quad], a[quad + 1], b[quad], b[quad + 1]};
                unsigned sum[4], total = tolerance;
                for (int k = 0; k < 4; k++)
                    sum[k] = reference[k] * total;
                for (unsigned i = 0; i < count; i++)
                {
                    int xx = x + quad + inputs[i].dx;
                    int yy = y + inputs[i].dy;
                    if (xx < 0 || xx + 1 >= width || yy < 0 || yy + 1 >= height)
                        continue;
                    const uint16_t *row = inputs[i].pixels + yy * pitch;
                    unsigned sample[] = {
                        hdrplus_raw12_pixel(row, xx), hdrplus_raw12_pixel(row, xx + 1),
                        hdrplus_raw12_pixel(row + pitch, xx), hdrplus_raw12_pixel(row + pitch, xx + 1),
                    };
                    unsigned peak = 0;
                    for (int k = 0; k < 4; k++)
                    {
                        unsigned d = hdrplus_difference(reference[k], sample[k]);
                        if (reference[k] >= white || sample[k] >= white)
                            d = tolerance;
                        if (d > peak)
                            peak = d;
                    }
                    if (peak >= tolerance)
                        continue;
                    unsigned weight = tolerance - peak;
                    for (int k = 0; k < 4; k++)
                        sum[k] += sample[k] * weight;
                    total += weight;
                }
                if (total != tolerance)
                {
                    a[quad] = (sum[0] + total / 2) / total;
                    a[quad + 1] = (sum[1] + total / 2) / total;
                    b[quad] = (sum[2] + total / 2) / total;
                    b[quad + 1] = (sum[3] + total / 2) / total;
                }
            }
            hdrplus_raw12_pack(top + x * 3 / 4, a);
            hdrplus_raw12_pack(bottom + x * 3 / 4, b);
        }
    }
}

#endif
