#ifndef REVIEW_COLOR_5D4_H
#define REVIEW_COLOR_5D4_H
#include <stdint.h>
/* Private 5D4 review cube. Keep all original ML indices 0..79 intact. */
enum { REVIEW_BASE=80, REVIEW_END=205 };
static inline uint32_t review_rgb(unsigned ink)
{
    unsigned n=ink-REVIEW_BASE;
    return 0xff000000u | (((n/25*255+2)/4)<<16) |
           (((n/5%5*255+2)/4)<<8) | ((n%5*255+2)/4);
}

/* 14-bit reference scale and a square-root preview curve. The small
 * integer search is only used on sampled pixels, never on the live feed. */
static inline unsigned review_tone(unsigned sample,unsigned gain)
{
    if (sample<=2048) return 0;
    unsigned v=(sample-2048)*gain;
    if (v>=14335*4) return 255;
    unsigned target=v*65025u/(14335*4);
    unsigned root=0;
    for (unsigned bit=128;bit;bit>>=1)
        if ((root+bit)*(root+bit)<=target) root+=bit;
    return root;
}
static inline unsigned review_quant(unsigned v,unsigned threshold)
{
    return (v*4+threshold)/255;
}
static inline uint8_t review_color(unsigned red,unsigned green,unsigned blue,unsigned x,unsigned y)
{
    /* Fixed approximate gains, not the camera's current white balance. */
    unsigned r=review_tone(red,8),g=review_tone(green,4),b=review_tone(blue,6);
    if (r==g && g==b) return 38+(g*41+127)/255;
    static const uint8_t dither[4]={32,159,223,96};
    unsigned t=dither[(x&1)+2*(y&1)];
    return REVIEW_BASE+25*review_quant(r,t)+5*review_quant(g,t)+review_quant(b,t);
}
#endif
