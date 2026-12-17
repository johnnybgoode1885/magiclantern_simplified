/* Run from mlv_lite with cc tests/lj_geometry.c -o ./lj_geometry && ./lj_geometry */
#include <assert.h>
#include <stdio.h>
#include "../fhd_lj_geometry.h"

int main(int argc, char **argv)
{
    assert(lj_shared_table(0x40d6c000, 0xd6c000) == 0x40d6c000);
    assert(!lj_shared_table(0x40d6c000, 0xd6c004));
    assert(!lj_shared_table(0x40000000, 0));
    assert(!lj_shared_table(0x7ff00004, 0x3ff00004));
    assert(lj_capture_address(0x06201988) && lj_capture_address(0x3866f648));
    assert(!lj_capture_address(0) && !lj_capture_address(0x3ffff000));
    assert(!lj_capture_address(0x06201989));
    assert(lj_window_for(-1) == lj_windows);
    assert(lj_window_for(LJ_WINDOW_COUNT) == lj_windows);
    assert(LJ_CAPTURE_PITCH == 3934);
    assert(!(LJ_INPUT_STRIDE & 4095));
    assert(LJ_INPUT_STRIDE >= LJ_CAPTURE_BYTES + 65536);
    assert(7u * LJ_INPUT_STRIDE + 0x12000u + 0xc0000u + (16u<<20) <= 0x3458000u);
    for (int i = 0; i < LJ_WINDOW_COUNT; i++)
    {
        const struct lj_window *w = lj_window_for(i);
        unsigned offset = lj_input_offset(w);
        assert(!(w->x % 8) && !(w->y % 2) && !(offset % 16));
        assert(w->x + w->width <= LJ_CAPTURE_W);
        assert(offset + (w->height-1)*LJ_CAPTURE_PITCH + w->width*14/8 <= LJ_CAPTURE_BYTES);
        assert(LJ_CAPTURE_W - w->width >= 16);
        /* JPEG with DHT followed by a two-component SOF3. */
        uint8_t header[] = {0xff,0xd8, 0xff,0xc4,0,3,0,
            0xff,0xc3,0,14,14, w->height>>8,w->height&255,w->width>>9,(w->width/2)&255,
            2,1,0x11,0,2,0x11,0};
        assert(lj_matches_raster(header, sizeof(header), w->width, w->height));
        assert(!lj_matches_raster(header, sizeof(header), w->width, w->height+1));
        assert(!lj_matches_raster(header, sizeof(header), w->width+2, w->height));
        for (unsigned n=0; n<sizeof(header); n++)
            assert(!lj_matches_raster(header, n, w->width, w->height));
        header[16] = 1;
        assert(!lj_matches_raster(header, sizeof(header), w->width, w->height));
        printf("%ux%u at %u,%u, input offset 0x%x\n",w->width,w->height,w->x,w->y,offset);
    }
    /* Optional real LJ92 frames, in preset order. */
    for (int i=1; i<argc; i++)
    {
        assert(i <= LJ_WINDOW_COUNT);
        const struct lj_window *w = lj_window_for(i-1);
        uint8_t data[1024];
        FILE *f = fopen(argv[i],"rb");
        assert(f);
        unsigned n = fread(data,1,sizeof(data),f);
        fclose(f);
        assert(lj_matches_raster(data,n,w->width,w->height));
    }
    return 0;
}
