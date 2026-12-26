#ifndef MF_CINE_EI_H
#define MF_CINE_EI_H
#include <stdint.h>
#include "../../platform/5D4.133/include/platform/review_color.h"

/* Two samples of the same instant. The left pane is always unity gain.
 * Only the output tile and its ownership map are retained between polls. */
enum { EI_W=192, EI_H=108, EI_GAP=6, EI_HEAD=18, EI_PITCH=EI_W*2+EI_GAP,
       EI_ROWS=EI_HEAD+EI_H, EI_X=218, EI_Y=68, EI_ZERO=9, EI_MAX=18 };
enum { EI_OFF, EI_COLOR, EI_MONO, EI_WARN };
typedef uint8_t ei_tile[EI_ROWS][EI_PITCH];
struct ei_overlay { ei_tile next, owned; };

/* Q12 multipliers for 2^(thirds/3) and 2^(thirds/(3*2.2)).
 * This is a display-referred estimate on Canon's already processed preview.
 * Keep floating point and divisions out of the Live View pixel loop. */
static unsigned ei_rating(unsigned iso, unsigned step)
{
    static const uint16_t factor[] = {512,645,813,1024,1290,1625,2048,2580,3251,
        4096,5161,6502,8192,10321,13004,16384,20643,26008,32768};
    if (iso<100 || iso>32000 || step>EI_MAX) return 0;
    return (iso*factor[step]+2048)>>12;
}

static unsigned ei_scale(unsigned step)
{
    static const uint16_t gain[] = {1592,1768,1964,2181,2423,2691,2989,3320,3688,
        4096,4550,5053,5613,6235,6925,7692,8543,9490,10540};
    return step<=EI_MAX ? gain[step] : 0;
}

static inline unsigned ei_clip(int v) { return v<0 ? 0 : v>255 ? 255 : v; }
static inline unsigned ei_gain(unsigned v,unsigned gain)
{
    unsigned out=(v*gain+2048)>>12;
    return out>255 ? 255 : out;
}

/* Match filmlook's completed Imac1 UYVY input. U and V are biased by 128.
 * Dither both panes at identical coordinates in the existing 5D4 RGB cube. */
static inline uint8_t ei_color(unsigned r,unsigned g,unsigned b,unsigned t)
{
    return REVIEW_BASE+25*review_quant(r,t)+5*review_quant(g,t)+review_quant(b,t);
}
static inline uint8_t ei_gray(unsigned y)
{
    return 38+(y*41+127)/255;
}

/* Draw the two short labels into staging memory too, so a stale frame never
 * updates just the rating. Glyphs are five 3-bit rows, most significant first. */
static void ei_label(ei_tile out,unsigned start,unsigned value,int rated)
{
    static const uint16_t glyph[]={075557,026227,071747,071717,055711,
        074717,074757,071111,075757,075717,072227,074747};
    unsigned pos=start+6;
    unsigned divisor=100000;
    while (divisor>1 && divisor>value) divisor/=10;
    for (int n=0; n<3 || divisor; n++)
    {
        unsigned ch;
        if (n==0) ch=rated ? 11 : 10;        /* E or I */
        else if (n==1) ch=rated ? 10 : 5;    /* I or S */
        else if (n==2) { if (rated) continue; ch=0; }
        else { ch=value/divisor%10; divisor/=10; }
        for (unsigned y=0;y<10;y++)
            for (unsigned x=0;x<6;x++)
                if (glyph[ch] & (1u<<(14-3*(y/2)-x/2)))
                    out[4+y][pos+x]=rated ? 5 : 1;
        pos+=8;
        if (n==(rated ? 1 : 2)) pos+=6;
    }
}

static int ei_render(ei_tile out,const volatile uint8_t *src,int w,int h,int pitch,
                     unsigned iso,unsigned step,unsigned mode)
{
    unsigned rating=ei_rating(iso,step), gain=ei_scale(step);
    if (!out || !src || w!=900 || h!=506 || pitch!=1856 ||
        !rating || mode<EI_COLOR || mode>EI_WARN) return 0;
    unsigned right=EI_W+EI_GAP;
    for (int y=0;y<EI_HEAD;y++)
        for (int x=0;x<EI_PITCH;x++) out[y][x]=2;
    ei_label(out,0,iso,0);
    ei_label(out,right,rating,1);
    static const uint8_t dither[]={32,159,223,96};
    for (unsigned y=0;y<EI_H;y++)
    {
        const volatile uint8_t *row=src+((2*y+1)*506/(2*EI_H))*1856;
        uint8_t *dst=out[y+EI_HEAD];
        for (unsigned x=EI_W;x<right;x++) dst[x]=2;
        for (unsigned x=0;x<EI_W;x++)
        {
            unsigned col=(2*x+1)*900/(2*EI_W);
            int l=298*(row[2*col+1]-16)+128;
            if (mode==EI_COLOR)
            {
                const volatile uint8_t *uv=row+4*(col/2);
                int u=uv[0]-128, v=uv[2]-128;
                unsigned r=ei_clip((l+409*v)>>8), g=ei_clip((l-100*u-208*v)>>8);
                unsigned b=ei_clip((l+516*u)>>8), t=dither[(x&1)+2*(y&1)];
                dst[x]=ei_color(r,g,b,t);
                dst[right+x]=ei_color(ei_gain(r,gain),ei_gain(g,gain),ei_gain(b,gain),t);
            }
            else
            {
                unsigned base=ei_clip(l>>8), adjusted=ei_gain(base,gain);
                dst[x]=ei_gray(base);
                dst[right+x]=ei_gray(adjusted);
                if (mode==EI_WARN)
                {
                    /* Red = source white, blue = source black, yellow =
                     * monitor gain alone reached white. Never claim RAW clipping. */
                    if (!base || base==255) dst[x]=dst[right+x]=base ? 8 : 11;
                    else if (adjusted==255) dst[right+x]=15;
                }
            }
        }
    }
    return 1;
}

/* Touch transparent or still-owned pixels only. Relinquish pixels that
 * another ML overlay has claimed, even when the user switches the EI off. */
static int ei_paint(struct ei_overlay *layer,uint8_t *dst,unsigned pitch,int show)
{
    if (!layer || !dst || pitch<720) return 0;
    int dirty=0;
    for (unsigned y=0;y<EI_ROWS;y++)
    {
        uint8_t *row=dst+(EI_Y+y)*pitch+EI_X;
        for (unsigned x=0;x<EI_PITCH;x++)
        {
            uint8_t *own=&layer->owned[y][x];
            if (row[x] && row[x]!=*own) { *own=0; continue; }
            uint8_t ink=show ? layer->next[y][x] : 0;
            if (ink!=row[x]) { row[x]=ink; dirty=1; }
            *own=ink;
        }
    }
    return dirty;
}
#endif
