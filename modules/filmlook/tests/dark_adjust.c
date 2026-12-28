#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include "dark_print.h"

static void catalog(void)
{
    int counts[]={STOCKS,SONY,LUTS+4,PROCESSES};
    unsigned char grid[729][3];
    for (int e=0;e<4;e++) for (int i=0;i<counts[e];i++) {
        struct dark_settings s={.engine=e,.index=i,.amount=4,.film_wb=1};
        struct dark_preset p;
        dark_lookup(&s,&p,grid);
        assert(p.name && *p.name);
        if (e==2 && i>=LUTS) {assert(!p.lut.rgb);continue;}
        assert(p.lut.n==9 && (e ? !p.kelvin : p.kelvin==3200 || p.kelvin==5500));
        struct dark_grade g={0};
        s.warmth=p.base.warmth; s.contrast=p.base.contrast; s.saturation=p.base.saturation;
        dark_set_grade(&g,&s,&p);
        assert(!g.look.warmth && !g.look.contrast && !g.look.saturation);
        s.amount=0;
        dark_set_grade(&g,&s,&p);
        int r=1034,b=3141,a=2355;
        dark_pixel(&g.look,&r,&a,&b);
        assert(r==1034 && b==3141 && a==2355);
        s.years=EXPIRED_MAX; s.haze=HAZE_MAX; s.mono=1;
        dark_set_grade(&g,&s,&p);
        dark_pixel(&g.look,&r,&a,&b);
        assert(g.gray && r==b && r==a);
    }
    printf("%d built-ins and four card slots checked\n",BUILTINS);
}

/* Compare every pair against unbanded capture processing, including the
 * very first/last rows and bright edges crossing each interior seam. */
static struct dark_effects e;
static struct photo_grain noise;
static struct photo_glow glow;
static uint32_t reference[DR_PAIRS*DARK_H];
static uint32_t pattern(unsigned x,unsigned y)
{
    return (x/29+y/37)%3?0x241022f8:0xfe00ff00;
}
int main(void)
{
    catalog();
    for (unsigned y=0;y<DARK_H;y++) for (unsigned x=0;x<DR_PAIRS;x++)
        reference[y*DR_PAIRS+x]=pattern(x,y);
    e.grain=20;e.halo=3;
    photo_tile(&e.noise,0);photo_strength(&e.noise,e.grain);
    e.noise.seed=1234;noise=e.noise;
    photo_halation(&glow,reference,DARK_W,DARK_H,3,0);
    photo_rows(&noise,reference,DARK_W,DARK_H);
    for (unsigned y=0;y<DARK_H;) {
        e.skip=y?DR_PAD:0;
        e.rows=e.skip+DR_BAND+DR_PAD;
        if (e.rows>DARK_H-y+e.skip) e.rows=DARK_H-y+e.skip;
        int last=y+e.rows-e.skip==DARK_H;
        unsigned n=last?e.rows-e.skip:DR_BAND;
        for (unsigned j=y?2*DR_PAD:0;j<e.rows;j++) for (unsigned x=0;x<DR_PAIRS;x++)
            e.pixels[j*DR_PAIRS+x]=pattern(x,y+j-e.skip);
        assert(!memcmp(dark_process(&e,n,last),reference+y*DR_PAIRS,n*DR_PAIRS*4));
        if (!last) memcpy(e.pixels,e.tail,sizeof(e.tail));
        y+=n;
    }
    puts("All rows match full-frame glow then grain");
}
