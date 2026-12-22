#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "raw.h"
#include "../hdrplus_raw12.h"

#define W 384
#define H 192
#define PITCH (W * 3 / 4)

static uint16_t reference[PITCH * H], previous[PITCH * H], donor[PITCH * H];
static unsigned rng = 973;

static unsigned random_code(void)
{
    rng = rng * 1664525u + 1013904223u;
    return rng >> 24;
}

static unsigned target(int x, int y)
{
    unsigned hash = (unsigned)(x + 251 * y) * 0x9e3779b1u;
    hash ^= hash >> 13;
    return 512 + ((hash >> 9) & 511) + 7 * (x & 1) + 11 * (y & 1);
}

static unsigned at(const uint16_t *frame, int x, int y)
{
    return hdrplus_raw12_pixel(frame + y * PITCH, x);
}

/* The new DNG path must read its own RAW12 buffer, not global RAW14 state. */
int raw_get_pixel(int x, int y)
{
    (void)x;
    (void)y;
    abort();
}

int main(int argc, char **argv)
{
    const int dx = 4, dy = -2;
    const unsigned extremes[] = {0, 1, 2047, 4095};
    hdrplus_raw12_pack(reference, extremes);
    for (int x = 0; x < 4; x++)
        assert(at(reference, x, 0) == extremes[x]);

    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x += 4)
        {
            unsigned a[4], b[4];
            for (int k = 0; k < 4; k++)
            {
                int xx = x + k;
                a[k] = target(xx, y) + (int)(random_code() % 13) - 6;
                b[k] = target(xx - dx, y - dy) + (int)(random_code() % 13) - 6;
                if (xx - dx >= 48 && xx - dx < 64 && y - dy >= 40 && y - dy < 56)
                    b[k] += 300;      /* moving patch */
                if (xx - dx == 24 && y - dy == 64)
                    b[k] = 4095;      /* one clipped channel rejects the quad */
            }
            hdrplus_raw12_pack(reference + y * PITCH + x * 3 / 4, a);
            hdrplus_raw12_pack(donor + y * PITCH + x * 3 / 4, b);
        }
    memcpy(previous, reference, sizeof(reference));
    struct hdrplus_input input = { .pixels = donor };
    assert(hdrplus_align(reference, &input, W, H));
    assert(input.dx == dx && input.dy == dy);
    hdrplus_merge(reference, &input, 1, W, H, 4095);

    unsigned before = 0, after = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
        {
            unsigned original = at(previous, x, y), merged = at(reference, x, y);
            int moving = x >= 48 && x < 64 && y >= 40 && y < 56;
            int clipped = x >= 24 && x < 26 && y >= 64 && y < 66;
            if (moving || clipped || x + dx >= W || y + dy < 0)
                assert(merged == original);
            else
            {
                int a = (int)original - (int)target(x, y);
                int b = (int)merged - (int)target(x, y);
                before += a * a;
                after += b * b;
            }
        }
    assert(after < before * 8 / 10);
    assert(hdrplus_consecutive(100000, 140001));
    assert(hdrplus_consecutive(UINT32_MAX - 10000, 29999));
    assert(!hdrplus_consecutive(100000, 180000));
    assert(!hdrplus_consecutive(100000, 100001));
    assert(!hdrplus_consecutive(100000, 99999));

    if (argc == 2)
    {
        struct raw_info info = {
            .buffer = reference, .height = H, .width = W,
            .pitch = PITCH * 2, .frame_size = sizeof(reference), .bits_per_pixel = 12,
            .black_level = 512, .white_level = 4095,
            .crop = { .size = {W, H} }, .active_area = {.x2 = W, .y2 = H},
            .cfa_pattern = 0x01000201, .calibration_illuminant1 = 21,
            .color_matrix1 = {1, 1, 0, 1, 0, 1, 0, 1, 1, 1, 0, 1, 0, 1, 0, 1, 1, 1},
            .exposure_bias = {0, 1},
        };
        assert(save_dng(argv[1], &info));
    }
    printf("HDR+ RAW12: registration, motion, clipping, borders, timing; noise SSE %u -> %u\n",
           before, after);
    return 0;
}
