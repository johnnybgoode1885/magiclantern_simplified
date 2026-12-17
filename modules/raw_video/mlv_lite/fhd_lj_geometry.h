#ifndef FHD_LJ_GEOMETRY_H
#define FHD_LJ_GEOMETRY_H

#include <stdint.h>

/* LTKIDS: the 14-bit packed input pitch stays fixed for every output. */
enum {
    LJ_CAPTURE_W = 2248, LJ_CAPTURE_H = 1265,
    LJ_CAPTURE_PITCH = LJ_CAPTURE_W * 14 / 8,
    LJ_CAPTURE_BYTES = LJ_CAPTURE_H * LJ_CAPTURE_PITCH,
    /* Allow the other known LV layout to finish without touching the
     * next slot even if the polling task is preempted. Never encode it. */
    LJ_WIDE_BYTES = (2304 * 14 / 8) * 1290,
    LJ_INPUT_STRIDE = (LJ_WIDE_BYTES + 65536 + 4095) & ~4095
};

/* FE48CD38 indexes the 1 MiB shadow by the low 20 register bits.
 * RAM4 has the same physical table through both processors. */
static inline uint32_t lj_shared_table(uint32_t canon, uint32_t omar)
{
    if (omar < 0x10000 || omar > 0x3ff00000 || (omar & 3)) return 0;
    return canon == (omar | 0x40000000u) ? canon : 0;
}

static inline int lj_capture_address(uint32_t physical)
{
    return !(physical & 3) && physical >= 0x10000 &&
           physical <= 0x40000000u - LJ_INPUT_STRIDE;
}

struct lj_window {
    uint16_t width, height, x, y;
};

/* Indices persist in raw.5d4.lj_area. Keep the original full frame at 0.
 * Choose offsets close to center with even rows, whole RAW14 groups and
 * a 16-byte aligned DMA address. PreWin remains off. */
static const struct lj_window lj_windows[] = {
    {2232, 1261,   0,   0},
    {1920, 1080, 160,  92},
    {1280,  720, 480, 268},
    /* Scope framing from eos-m10-raw 94e2eff module/m10_cine.c (2592x1088).
     * Use the 5D4 pitch and aligned vertical crop only. */
    {2232,  936,   0, 160},
};
enum { LJ_WINDOW_COUNT = sizeof(lj_windows) / sizeof(lj_windows[0]) };

static inline const struct lj_window *lj_window_for(int index)
{
    return &lj_windows[(unsigned)index < LJ_WINDOW_COUNT ? index : 0];
}

static inline uint32_t lj_input_offset(const struct lj_window *w)
{
    return w->y * LJ_CAPTURE_PITCH + w->x * 14u / 8u;
}

/* Canon's SOF3 has two interleaved samples per column. Compare the
 * encoded raster to RAWI before publishing a frame to the writer. */
static inline int lj_matches_raster(const volatile uint8_t *p, uint32_t size,
                                    uint32_t width, uint32_t height)
{
    if (size < 4 || p[0] != 0xff || p[1] != 0xd8)
        return 0;
    for (uint32_t i = 2; i + 4 <= size && i < 1024; )
    {
        if (p[i] != 0xff)
            return 0;
        unsigned marker = p[i+1];
        unsigned len = (p[i+2] << 8) | p[i+3];
        if (len < 2 || len > size - i - 2 || marker == 0xda || marker == 0xd9)
            return 0;
        if (marker == 0xc3)
        {
            if (len != 14 || p[i+4] != 14 || p[i+9] != 2)
                return 0;
            unsigned rows = (p[i+5] << 8) | p[i+6];
            unsigned cols = (p[i+7] << 8) | p[i+8];
            return rows == height && cols * 2 == width;
        }
        i += len + 2;
    }
    return 0;
}

#endif
