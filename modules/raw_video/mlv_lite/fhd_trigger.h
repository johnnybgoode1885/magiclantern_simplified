#ifndef FHD_TRIGGER_H
#define FHD_TRIGGER_H
#include <stdint.h>

/* Use the newest completed 1824 x 774 RAW16 slot while armed. Compare
 * green sites with green sites and remove common brightness changes.
 * Focus trigger requires a fall and return to a measured sharp peak. */
struct fhd_trigger {
    uint16_t prior[192];
    uint32_t tick;
    unsigned samples, peak, soft, hits;
};

static inline int fhd_event(struct fhd_trigger *s, const volatile uint16_t *src,
                            uint32_t tick, int mode)
{
    if (!src || mode<1 || mode>2 || (s->samples && tick==s->tick)) return 0;
    if (s->samples && tick-s->tick>200000)
        s->samples=s->peak=s->soft=s->hits=0;
    s->tick=tick;
    int delta[192],sum=0;
    unsigned contrast=0,light=0;
    for (int i=0;i<192;i++)
    {
        int x=mode==1 ? 161+100*(i%16) : 753+20*(i%16);
        int y=mode==1 ? 56+60*(i/16) : 276+20*(i/16);
        const volatile uint16_t *p=src+y*1824+x;
        unsigned a=p[0],b=p[2];
        delta[i]=(int)a-s->prior[i];
        sum+=delta[i];
        s->prior[i]=a;
        contrast+=a>b ? a-b : b-a;
        light+=a>4096 ? a-4096 : 0;
    }
    s->samples++;
    if (mode==1)
    {
        unsigned change=0;
        for (int i=0;i<192;i++)
        {
            int d=delta[i]-sum/192;
            change+=d<0 ? -d : d;
        }
        s->hits=s->samples>5 && change>=192*320 ? s->hits+1 : 0;
    }
    else
    {
        unsigned score=contrast*128/(light+192*512);
        if (score>s->peak) s->peak=score;
        if (s->samples>4 && s->peak>=8 && score*4<s->peak*3) s->soft=1;
        s->hits=s->soft && score*10>=s->peak*9 ? s->hits+1 : 0;
    }
    return s->hits>=2;
}
#endif
