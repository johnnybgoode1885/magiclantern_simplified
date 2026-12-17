#ifndef MF_FRAMING_H
#define MF_FRAMING_H
#include <stdint.h>

/* M10 pv_render_m1_wide framing ticks, adapted to nominal 5D4 LCD
 * content. Keep a per-tick ownership mask so other overlays win. */
struct frame_ticks { unsigned mode; uint8_t owned[4][31]; };

static inline unsigned frame_mode(int choice, int resolution)
{
    if (choice < 1 || choice > 6 || (resolution != 0 && resolution != 3)) return 0;
    return choice + (resolution == 3 ? 8 : 0);
}

static int frame_layer(struct frame_ticks *ticks, uint8_t *bmp,
                              unsigned pitch, unsigned mode, uint8_t ink)
{
    static const unsigned ratios[] = {0,23900,20000,18500,13333,10000,5625};
    int dirty = 0;
    if (!mode) return dirty;
    unsigned ratio = ratios[mode & 7];
    unsigned h = mode & 8 ? 380 : 405;
    unsigned w = (h*ratio+5000)/10000;
    if (w > 720) { w = 720; h = (7200000+ratio/2)/ratio; }
    for (int c = 0; c < 4; c++)
    {
        int x = (720-w)/2 + ((c&1) ? w-1 : 0);
        int y = (480-h)/2 + ((c&2) ? h-1 : 0);
        for (int i = 0; i < 31; i++)
        {
            int dx = i < 16 ? i : 0, dy = i < 16 ? 0 : i-15;
            uint8_t *p = bmp + (y + ((c&2) ? -dy : dy))*pitch + x + ((c&1) ? -dx : dx);
            uint8_t *own = &ticks->owned[c][i];
            if (*own && *p != *own) *own = 0;
            if ((!ink && *own) || (ink && !*p))
            {
                *p = *own = ink;
                dirty = 1;
            }
        }
    }
    return dirty;
}

static int frame_paint(struct frame_ticks *ticks, uint8_t *bmp,
                       unsigned pitch, unsigned mode, uint8_t ink)
{
    if (!bmp || pitch < 720) return 0;
    if (!(mode & 7) || (mode & 7) == 7 || mode > 14 || !ink) mode = 0;
    int dirty = 0;
    if (ticks->mode != mode)
        dirty = frame_layer(ticks,bmp,pitch,ticks->mode,0);
    ticks->mode = mode;
    return frame_layer(ticks,bmp,pitch,mode,ink) | dirty;
}
#endif
