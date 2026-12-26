#ifndef FULL_SCOPE_H
#define FULL_SCOPE_H
#include <string.h>
/* M10 peak/zebra preview and 70D false-color bands. This is a sampled
 * RAW monitor, not an overlay registered to a moving Canon YUV frame. */
enum { SCOPE_W=144, SCOPE_H=80 };
struct scope_image { uint8_t ink[SCOPE_H][SCOPE_W]; unsigned w,h; };
static inline uint8_t scope_color(unsigned g,unsigned near,int clipped,int mode)
{
    unsigned value=g>>7;
    if (mode==METER_FULL_COLOR) return meter_preview_ink(value,1);
    if (mode==METER_FULL_ZEBRA && clipped) return 8;
    unsigned diff=g>near?g-near:near-g;
    if (mode==METER_FULL_PEAK && !clipped && diff>384+g/12) return 6;
    return meter_preview_ink(value,0);
}
static inline int scope_sample(struct scope_image *out,const volatile uint32_t *raw,
                               const struct meter_raster *v,int mode,unsigned clip,
                               uint32_t start,uint32_t (*clock_us)(void),unsigned stride)
{
    /* The LJ producer can reduce uncached input traffic after a timeout.
     * Duplicate cells in the owned image, never retain a source pointer. */
    if (stride!=2 && stride!=4) stride=1;
    unsigned w=v?v->width:1824,h=v?v->height:774;
    unsigned group=v?(v->bits==12?4:8):2;
    unsigned nx=w/group,step=v?group*v->bits/16:1;
    uint16_t cols[SCOPE_W];
    for (unsigned x=0;x<SCOPE_W;x++)
        cols[x]=((2*x+1)*(nx-1)/(2*SCOPE_W))*step;
    unsigned scale=720*h/w;
    out->w=scale<=400?720:400*w/h;
    out->h=scale<=400?scale:400;
    for (unsigned y=0;y<SCOPE_H;y+=stride)
    {
        if (!(y%4) && clock_us()-start>=6000) return 0;
        unsigned row=((2*y+1)*h/(2*SCOPE_H))&~1u;
        if (row+1>=h) row-=2;
        for (unsigned x=0;x<SCOPE_W;x+=stride)
        {
            unsigned r,g,g2,b,near;
            if (v)
            {
                const volatile uint16_t *p=(const volatile uint16_t *)raw+
                    (v->y+row)*(v->pitch/2)+v->x/group*step+cols[x];
                meter_quad(p,v,&r,&g,&g2,&b);
                near=g;
                if (mode==METER_FULL_PEAK)
                {
                    uint32_t pair=meter_pair(p+step,v->bits);
                    near=v->bits==12?(pair&4095)<<2:pair&16383&(0x3fffu<<(14-v->precision));
                }
            }
            else
            {
                const volatile uint32_t *p=raw+row*912+cols[x];
                uint32_t rg=p[0],gb=p[912];
                r=rg&65535; g=rg>>16; g2=gb&65535; b=gb>>16; near=p[1]>>16;
                if ((r|g|g2|b|near)>16383) return 0;
            }
            uint8_t ink=scope_color(g,near,r>=clip||g>=clip||g2>=clip||b>=clip,mode);
            for (unsigned dx=0;dx<stride;dx++) out->ink[y][x+dx]=ink;
        }
        for (unsigned dy=1;dy<stride;dy++) memcpy(out->ink[y+dy],out->ink[y],SCOPE_W);
    }
    return clock_us()-start<6000;
}
/* Keep the optical image visible between marks. No grayscale
 * replacement in zebra or false-color mode. Coordinates are local. */
static inline unsigned scope_mark(unsigned ink,unsigned x,unsigned y,int mode)
{
    if (mode==METER_FULL_ZEBRA) return ink==8 && ((x+y)&7)<2 ? 8 : 0;
    if (mode==METER_FULL_COLOR) return (x&7)<2 && (y&3)<2 ? ink : 0;
    return ink;
}
static inline void scope_paint(uint8_t *dst,unsigned pitch,const struct scope_image *im,int mode)
{
    if (!dst || pitch<720 || !im || !im->w || !im->h || im->w>720 || im->h>400) return;
    unsigned left=(720-im->w)/2,top=64+(400-im->h)/2;
    static uint8_t map[720];
    for (unsigned x=0;x<im->w;x++) map[x]=x*SCOPE_W/im->w;
    for (unsigned y=0;y<im->h;y++)
    {
        if (mode==METER_FULL_COLOR && (y&2)) continue;
        uint8_t *line=dst+(top+y)*pitch+left;
        unsigned iy=y*SCOPE_H/im->h;
        if (mode==METER_FULL_PEAK && y && iy==(y-1)*SCOPE_H/im->h)
        {
            memcpy(line,line-pitch,im->w);
            continue;
        }
        const uint8_t *src=im->ink[iy];
        for (unsigned x=0;x<im->w;x++)
        {
            unsigned ink=scope_mark(src[map[x]],x,y,mode);
            if (ink && (mode==METER_FULL_PEAK || !line[x])) line[x]=ink;
        }
    }
}
#endif
