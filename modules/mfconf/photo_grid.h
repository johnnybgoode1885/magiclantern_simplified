#ifndef MF_PHOTO_GRID_H
#define MF_PHOTO_GRID_H
#include <stdint.h>

/* Sparse 3:2 guides, inspired by PhiPhoto and CrssMtr2 cropmarks.
 * Recompute positions on erase. Remember only the pixels we painted. */
struct photo_grid { unsigned mode; uint8_t owned[300]; };

static int grid_layer(struct photo_grid *g, uint8_t *buf, unsigned pitch,
                      unsigned mode, uint8_t ink)
{
    int dirty=0;
    if (!mode) return 0;
    int x0=mode==1 ? 240 : 275, y0=mode==1 ? 160 : 183;
    for (int i=0; i<(mode==3 ? 42 : 300); i++)
    {
        int x,y;
        if (mode==3)
        {
            x=i<21 ? 340+2*i : 360;
            y=i<21 ? 240 : 220+2*(i-21);
        }
        else if (i<120)
        {
            x=i<60 ? x0 : 720-x0;
            y=4+8*(i%60);
        }
        else
        {
            x=4+8*((i-120)%90);
            y=i<210 ? y0 : 480-y0;
        }
        uint8_t *p=buf+y*pitch+x;
        if (*p!=g->owned[i]) g->owned[i]=0;
        if ((ink && !*p) || (!ink && g->owned[i]))
        {
            *p=g->owned[i]=ink;
            dirty=1;
        }
    }
    return dirty;
}

static int grid_paint(struct photo_grid *g, uint8_t *buf, unsigned pitch,
                      unsigned mode, uint8_t ink)
{
    if (!buf || pitch<720) return 0;
    if (mode>3 || !ink) mode=0;
    int dirty=0;
    if (mode!=g->mode) dirty=grid_layer(g,buf,pitch,g->mode,0);
    g->mode=mode;
    return grid_layer(g,buf,pitch,mode,ink) | dirty;
}
#endif
