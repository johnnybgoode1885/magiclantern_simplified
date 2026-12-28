/* EOS 5D IV 1.3.3. Only relocation offsets live in the executable.
 * Read the camera's encoder into BSS before installing the recording hook.
 * No card input, firmware header or build-time ROM is involved. */
#pragma once
#include <stdint.h>
#include <string.h>

enum { H264_CODE_ENTRY = 0x2b24, H264_TEXT = 0x2e28, H264_TARGETS = 30 };
static uint32_t h264_code[(H264_TEXT + 8 * H264_TARGETS) / 4] __attribute__((aligned(8)));

static int h264_relocate(const void *source, uint32_t base)
{
    /* External BL, BLX and B.W sites reachable from the encoder entry.
     * Branches within the copied range remain PC-relative. */
    static const uint16_t sites[] = {
        0x050e,0x0540,0x054e,0x055e,0x056e,0x0ee6,0x0f00,0x0f2c,0x0f46,0x0f64,
        0x0f9e,0x0fc0,0x102e,0x1046,0x10b6,0x10e4,0x112c,0x11a8,0x1206,0x1354,
        0x2300,0x230c,0x2318,0x2324,0x2328,0x24a0,0x24c8,0x24d4,0x24e6,0x24ec,
        0x24f6,0x2512,0x252a,0x254a,0x259a,0x25b4,0x25fa,0x2602,0x260a,0x2610,
        0x263a,0x2686,0x26ae,0x26b6,0x272c,0x2738,0x279c,0x27b4,0x27c4,0x27ca,
        0x27e0,0x27f6,0x2806,0x2840,0x286c,0x287a,0x2894,0x289c,0x28a4,0x28aa,
        0x28ba,0x29a4,0x29bc,0x29d4,0x29ec,0x2a02,0x2a1a,0x2a26,0x2a3a,0x2a88,
        0x2ad0,0x2af2,0x2b0c,0x2b1a,0x2b46,0x2b70,0x2bb4,0x2bc8,0x2be4
    };
    enum { N = sizeof(sites) / sizeof(sites[0]) };
    uint32_t targets[H264_TARGETS], dest[N];
    unsigned count = 0;
    memcpy(h264_code, source, H264_TEXT);
    for (unsigned i = 0; i < N; i++)
    {
        uint16_t ins[2];
        memcpy(ins, (uint8_t *)h264_code + sites[i], 4);
        uint32_t a = ins[0], b = ins[1], pc = base + sites[i] + 4;
        if ((a & 0xf800) != 0xf000 || !(b & 0x8000) || !(b & 0x5000))
            return 0;
        /* Thumb-2 signed displacement S:I1:I2:imm10:imm11:0.
         * BLX uses a word-aligned PC and enters ARM state. */
        uint32_t s = (a >> 10) & 1;
        uint32_t off = (0u - s) << 24 | ((~(b >> 13) ^ s) & 1) << 23
                     | ((~(b >> 11) ^ s) & 1) << 22 | (a & 1023) << 12 | (b & 2047) << 1;
        uint32_t t = (b & 0x1000) ? ((pc + off) | 1) : (pc & ~3u) + off;
        if (t < 0xfe000000u || t - base < H264_TEXT || (!(b & 0x1000) && (t & 3)))
            return 0;
        dest[i] = t;
        unsigned j = 0;
        while (j < count && targets[j] < t) j++;
        if (j < count && targets[j] == t) continue;
        if (count == H264_TARGETS) return 0;
        for (unsigned k = count++; k > j; k--) targets[k] = targets[k-1];
        targets[j] = t;
    }
    if (count != H264_TARGETS) return 0;
    for (unsigned j = 0; j < count; j++)
    {
        h264_code[H264_TEXT/4 + 2*j] = 0xf000f8df; /* ldr.w pc,[pc] */
        h264_code[H264_TEXT/4 + 2*j + 1] = targets[j];
    }
    for (unsigned i = 0; i < N; i++)
    {
        unsigned j = 0;
        while (targets[j] != dest[i]) j++;
        /* All veneers are ahead and within 16 KiB. Preserve the link bit. */
        unsigned d = H264_TEXT + 8*j - sites[i] - 4;
        uint16_t ins[2];
        memcpy(ins, (uint8_t *)h264_code + sites[i], 4);
        ins[0] = 0xf000 | (d >> 12);
        ins[1] = 0xb800 | (ins[1] & 0x4000) | ((d >> 1) & 2047);
        memcpy((uint8_t *)h264_code + sites[i], ins, 4);
    }
    return 1;
}
