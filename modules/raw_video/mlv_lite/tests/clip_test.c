#include "../clip_clock.h"
static int clip_test(void)
{
    static struct clip_clock c;
    c=(struct clip_clock){.period=40000};
    clip_lens(&c,1,50,200);
    if (c.count || clip_rate100(&c)) return 221;
    c.enabled=1;
    clip_lens(&c,2,50,200);
    clip_lens(&c,3,50,200);
    clip_lens(&c,4,50,65535);
    clip_lens(&c,5,0,0);
    if (c.count!=3 || c.points[1].tick!=4 || c.points[2].mm) return 222;
    for (unsigned j=1;j<=130;j++) clip_lens(&c,5+j,j,0);
    clip_lens(&c,136,130,0);
    if (c.count!=128 || c.lost!=5 || c.points[0].mm!=50) return 223;
    clip_frame(&c,0u-40000);
    clip_frame(&c,0);
    clip_frame(&c,40000);
    if (clip_rate100(&c)!=2500 || c.gaps || c.elapsed!=80000) return 224;
    clip_frame(&c,100000);
    clip_frame(&c,160001);
    if (c.gaps!=1 || c.longest!=60001 || c.shortest!=40000) return 225;
    clip_frame(&c,160001);
    clip_frame(&c,159999);
    if (c.invalid!=2 || clip_rate100(&c)) return 226;
    c=(struct clip_clock){.period=80000};
    for (unsigned i=0;i<100000;i++) clip_frame(&c,i*80000u);
    if (c.gaps || c.invalid || clip_rate100(&c)!=1250) return 227;
    return 0;
}
#ifndef EMBEDDED_TEST
int main(void){return clip_test();}
#endif
