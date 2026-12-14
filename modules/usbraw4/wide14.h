/* Offline M2 layout candidate. No camera configuration or DMA writes.
 * Accept only the modeled full 5680 x 2670 packed RAW14 raster.
 * Assumes margin 144 left, 48 top, 6 bottom, no pitch padding.
 * Offset 448 adds a 16-pixel horizontal bias to retain CFA parity and
 * 16-byte alignment at both slice starts. Each slice retains source pitch. */
#ifndef USBRAW4_WIDE14_H
#define USBRAW4_WIDE14_H
#include <stdint.h>
enum { M2_WIDTH=4960, M2_HEIGHT=2616, M2_X=448, M2_Y=48,
       M2_PITCH=5680*14/8, M2_ROWS=2670, M2_LEFT=2496, M2_PACKED=M2_WIDTH*14/8 };
struct m2_tile { uint32_t offset, width, row_bytes; };

static inline int m2_layout(uintptr_t base, uint32_t capacity, uint32_t pitch,
                            uint32_t rows, struct m2_tile out[2])
{
    if (!base || (base & 15) || !out || pitch != M2_PITCH || rows != M2_ROWS ||
        capacity < pitch*rows || base > UINTPTR_MAX-(pitch*rows-1)) return 0;
    for (unsigned i=0; i<2; i++) {
        unsigned x=M2_X+(i ? M2_LEFT : 0);
        unsigned width=i ? M2_WIDTH-M2_LEFT : M2_LEFT;
        unsigned offset=M2_Y*pitch+x*14/8, bytes=width*14/8;
        if ((x&7) || (width&7) || (offset&15) || (x+width)*14/8>pitch ||
            offset+(M2_HEIGHT-1)*pitch+bytes>capacity) return 0;
        out[i]=(struct m2_tile){offset,width,bytes};
    }
    return 1;
}
#endif
