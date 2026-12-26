/* frames MODE BITS WIDTH HEIGHT < 16-bit little-endian frames > 16-bit picture */
#include <stdio.h>
#include <stdlib.h>
#include "../looks.h"
static void *take(unsigned n) { return malloc(n); }
int main(int c, char **a)
{
    if (c != 5 && c != 6) return 2;
    struct lx_merge m;
    const unsigned w = atoi(a[3]), h = atoi(a[4]);
    uint16_t *row = malloc(w * 4);
    struct lx_plan plan;
    if (!lx_plan(&plan, atoi(a[1]), 2, w, h, 0, 0, 0) || !lx_alloc(&m, atoi(a[1]), w, h, atoi(a[2]), &plan, take, free)) return 1;
    m.black = c > 5 ? atoi(a[5]) : 0;
    const int flash = m.mode == LX_FLASH || m.mode == LX_STACK;
    for (;; lx_frame_done(&m), m.frames++)
        for (unsigned y = 0; y < h; y++)
        {
            if (fread(row, 2, w, stdin) != w) { if (y) return 1; goto end; }
            if (flash) lx_place(&m, y, row); else lx_row(&m, y, row);
        }
end:
    if (m.mode == LX_TRAILS) lx_noise(&m);
    for (unsigned y = 0; y < h; y += 2) { if (flash) { lx_placed_row(&m, y, row); if (y + 1 < h) lx_placed_row(&m, y + 1, row + w); } else lx_pair(&m, y, row, row + w); fwrite(row, 2, y + 1 < h ? w * 2 : w, stdout); }
    if (flash) fprintf(stderr, "%u", m.tile.found);
    lx_free(&m, free); free(row);
    return 0;
}
