/* 5D4 4K: move crop rows to the start of an uncached RAW12 frame.
 *
 * The core's memmove is a byte loop, and its memcpy copies bytes unless
 * source and destination share a word alignment. A RAW12 crop offset is
 * a whole 6-byte group, so every crop row starts 2 bytes into a word:
 * both would make two uncached bus accesses per byte. This copies whole
 * words with aligned 32-bit accesses only.
 *
 * Pure C, no DryOS calls. Suitable for host tests.
 */
#ifndef RAW12_CROP_H
#define RAW12_CROP_H

#include <stdint.h>
#include <string.h>

/* Copy `bytes` (a multiple of 4) forward to a word-aligned dst from a
 * halfword-aligned src, with dst <= src. A source at 2 mod 4 also reads
 * the 2 bytes before src and the 2 bytes after src + bytes. */
static inline void raw12_copy_row(uint8_t *dst, const uint8_t *src, uint32_t bytes)
{
    uint32_t *d = (uint32_t *)dst;
    uint32_t n = bytes / 4;
    if (!((uintptr_t)src & 3))
    {
        const uint32_t *s = (const uint32_t *)src;
        for (; n >= 8; n -= 8, s += 8, d += 8)
        {
            uint32_t a = s[0], b = s[1], c = s[2], e = s[3];
            uint32_t f = s[4], g = s[5], h = s[6], i = s[7];
            d[0] = a; d[1] = b; d[2] = c; d[3] = e;
            d[4] = f; d[5] = g; d[6] = h; d[7] = i;
        }
        while (n--)
            *d++ = *s++;
        return;
    }
    /* Little endian: output word k is the high half of source word k and
     * the low half of source word k + 1, counted from src - 2. Every load
     * stays ahead of the stores, so dst <= src never reads a stored word. */
    const uint32_t *s = (const uint32_t *)(src - 2);
    uint32_t p = *s++;
    for (; n >= 8; n -= 8, s += 8, d += 8)
    {
        uint32_t a = s[0], b = s[1], c = s[2], e = s[3];
        uint32_t f = s[4], g = s[5], h = s[6], i = s[7];
        d[0] = (p >> 16) | (a << 16);
        d[1] = (a >> 16) | (b << 16);
        d[2] = (b >> 16) | (c << 16);
        d[3] = (c >> 16) | (e << 16);
        d[4] = (e >> 16) | (f << 16);
        d[5] = (f >> 16) | (g << 16);
        d[6] = (g >> 16) | (h << 16);
        d[7] = (h >> 16) | (i << 16);
        p = i;
    }
    while (n--)
    {
        uint32_t a = *s++;
        *d++ = (p >> 16) | (a << 16);
        p = a;
    }
}

/* Move `rows` rows of `out_pitch` bytes, the first at `offset`, each
 * `pitch` after the previous, to the start of `base`. Destination rows
 * start at or before their source. The word copy needs word-aligned
 * destination rows, an even offset and pitch, and at least 2 bytes of
 * frame after each source row when the source is not word aligned.
 * Anything else falls back to memmove. */
static inline void raw12_compact(uint8_t *base, uint32_t pitch, uint32_t offset,
                                 uint32_t out_pitch, uint32_t rows)
{
    int words = !((uintptr_t)base & 3) && !(out_pitch & 3) && !(pitch & 1) &&
                !(offset & 1) && out_pitch <= pitch &&
                (!((offset | pitch) & 3) || offset % pitch + out_pitch + 2 <= pitch);
    for (uint32_t row = 0; row < rows; row++)
    {
        uint8_t *dst = base + row * out_pitch;
        const uint8_t *src = base + offset + row * pitch;
        if (words)
            raw12_copy_row(dst, src, out_pitch);
        else
            memmove(dst, src, out_pitch);
    }
}

#endif
