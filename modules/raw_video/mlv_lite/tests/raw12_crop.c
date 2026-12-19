/* raw12_compact against memmove for every 5D4 4K area, plus odd layouts. */
#include <stdio.h>
#include <stdlib.h>
#include "../raw12_crop.h"
#define CROP_CHECK(x) do { if (!(x)) { printf("line %d\n", __LINE__); return __LINE__; } } while (0)

enum { WIDTH = 4104, HEIGHT = 2166, PITCH = 6156, BYTES = PITCH * HEIGHT, GUARD = 64 };

static uint32_t seed = 12345;
static void fill(uint8_t *p, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++)
    {
        seed = seed * 1103515245u + 12345u;
        p[i] = (uint8_t)(seed >> 16);
    }
}

/* Same layout as mlv_lite_5d4.c: 64-byte aligned frame, guard bytes around it. */
static int check(uint32_t pitch, uint32_t rows, uint32_t offset, uint32_t out_pitch, uint32_t out_rows)
{
    uint32_t bytes = pitch * rows;
    uint8_t *a = malloc(bytes + 2 * GUARD + 64), *b = malloc(bytes + 2 * GUARD + 64);
    CROP_CHECK(a && b);
    uint8_t *fa = (uint8_t *)(((uintptr_t)a + GUARD + 63) & ~(uintptr_t)63);
    uint8_t *fb = b + (fa - a);
    fill(a, bytes + 2 * GUARD + 64);
    memcpy(b, a, bytes + 2 * GUARD + 64);
    for (uint32_t row = 0; row < out_rows; row++)
        memmove(fa + row * out_pitch, fa + offset + row * pitch, out_pitch);
    raw12_compact(fb, pitch, offset, out_pitch, out_rows);
    /* Same frame, untouched guards: the word copy writes only the crop. */
    CROP_CHECK(!memcmp(a, b, bytes + 2 * GUARD + 64));
    free(a);
    free(b);
    return 0;
}

int main(void)
{
    static const struct { int width, height; } areas[] = {
        { 2560, 1440 }, { 1920, 1080 }, { 1280, 720 }, { 4096, 2160 }, { 2064, 2160 },
    };
    for (unsigned i = 0; i < sizeof(areas) / sizeof(areas[0]); i++)
    {
        uint32_t x = ((WIDTH - areas[i].width) / 2) & ~3, y = ((HEIGHT - areas[i].height) / 2) & ~1;
        uint32_t offset = y * PITCH + x * 3 / 2, out_pitch = areas[i].width * 3 / 2;
        CROP_CHECK(offset & 2);             /* every 5D4 crop starts 2 mod 4 */
        int r = check(PITCH, HEIGHT, offset, out_pitch, areas[i].height);
        if (r) return r;
    }
    /* Aligned source, overlapping first row, odd tails, and fallbacks. */
    static const uint32_t cases[][5] = {
        { 64, 9, 8, 40, 9 }, { 64, 9, 2, 60, 9 }, { 66, 9, 0, 60, 9 }, { 66, 9, 2, 28, 9 },
        { 64, 9, 6, 60, 9 }, { 64, 9, 3, 40, 9 }, { 64, 9, 2, 62, 9 }, { 70, 9, 70, 36, 8 },
        { 6156, 3, 6, 6148, 3 }, { 6156, 3, 6, 6144, 3 },
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
    {
        int r = check(cases[i][0], cases[i][1], cases[i][2], cases[i][3], cases[i][4]);
        if (r) return r;
    }
    puts("RAW12 crop: all 5D4 areas, unaligned and fallback layouts match memmove");
    return 0;
}
