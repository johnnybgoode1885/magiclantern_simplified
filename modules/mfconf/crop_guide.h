#ifndef MF_CROP_GUIDE_H
#define MF_CROP_GUIDE_H
#include <stdint.h>
#include "build/crop_points.h"

/* Like 70D cropmarks.c, keep non-guide pixels intact. Recompute the
 * locations for cleanup, including the previous movie aspect and color. */
struct crop_layer { unsigned key; uint8_t owned[CROP_POINTS_MAX]; };

static inline unsigned crop_key(unsigned movie, unsigned photo, int video,
                                int resolution, int white)
{
    if (video && (resolution!=0 && resolution!=3)) return 0;
    unsigned choice=video ? movie : photo;
    if (!choice || choice>3) return 0;
    return (video ? choice : choice+3) | (video && resolution==3 ? 8 : 0) |
           (white ? 16 : 0);
}

static int crop_apply(struct crop_layer *layer,uint8_t *buf,unsigned pitch,
                      unsigned key,uint8_t primary,uint8_t secondary)
{
    unsigned mode=key&7;
    if (!mode || mode>6) return 0;
    int dirty=0;
    const uint16_t *points=crop_templates[mode-1].points;
    for (unsigned i=0;i<crop_templates[mode-1].count;i++)
    {
        unsigned v=points[i]&32767;
        unsigned x=3*(v%240)+1, y=4*(v/240)+2;
        /* Scale FHD guides into the 380-line DCI preview. Scope lines
         * stay fixed because their positions follow the full LCD width. */
        if ((key&8) && mode!=2) y=50+(((int)y-37)*380+202)/405;
        if (y>=480) continue;
        uint8_t *p=buf+y*pitch+x;
        if (layer->owned[i] && *p!=layer->owned[i]) layer->owned[i]=0;
        if ((primary && !*p) || (!primary && layer->owned[i]))
        {
            *p=layer->owned[i]=(points[i]&32768) ? secondary : primary;
            dirty=1;
        }
    }
    return dirty;
}

static int crop_paint(struct crop_layer *layer,uint8_t *buf,unsigned pitch,
                      unsigned key,uint8_t cyan,uint8_t white,uint8_t yellow)
{
    if (!buf || pitch<720) return 0;
    int dirty=0;
    if (key!=layer->key)
        dirty=crop_apply(layer,buf,pitch,layer->key,0,0);
    layer->key=key;
    return crop_apply(layer,buf,pitch,key,key&16 ? white : cyan,yellow) | dirty;
}
#endif
