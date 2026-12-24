/* burn.h on a frame. No arguments: checks. KIND WEAR < frames > frames: 4 bytes for two pixels. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
static long puts_,gets_,stray;
static unsigned lo,hi;
#define BURN_PUT(f,at,v) (puts_++,(unsigned)(at)>=lo && (unsigned)(at)<hi?(void)(((uint32_t *)(f))[at]=(v)):(void)stray++)
#define BURN_GET(f,at) (gets_++,((uint32_t *)(f))[at])
#include "../burn.h"
static struct burn b,c;
static uint32_t one[BURN_W*(BURN_H+BURN_RIM)],two[BURN_W*(BURN_H+BURN_RIM)];
static int slow;
int main(int argc,char **argv) {
    if(argc==3) {
        lo=0;hi=BURN_W*(BURN_H+BURN_RIM);b.fps=getenv("FPS")?atoi(getenv("FPS")):25;b.claw=b.dma=1;
        while(fread(one,4,BURN_W*BURN_H,stdin)==BURN_W*BURN_H) {
            /* Files hold the color differences around 128, the camera around 0. */
            for(int i=0;i<BURN_W*BURN_H;i++) one[i]^=0x00800080;
            burn_step(&b,atoi(argv[1]),atoi(argv[2]));
            for(int y=0;y<BURN_H;y++) if(b.slide[y]) memmove(one+y*BURN_W+b.edge[y],one+y*BURN_W+b.edge[y]+b.slide[y],4*(BURN_W-2*b.edge[y]));
            burn_paint(&b,one,0,BURN_H);
            uint32_t *shown=one+b.shift*BURN_W;
            for(int i=0;i<BURN_W*BURN_H;i++) {           /* the light goes through Canon's color table on the camera */
                int y0=16+((int)(shown[i]>>8&255)-16)*b.light/256,y1=16+((int)(shown[i]>>24)-16)*b.light/256;
                y0=y0<0?0:y0>255?255:y0;y1=y1<0?0:y1>255?255:y1;
                shown[i]=((shown[i]&0x00ff00ff)|(uint32_t)y0<<8|(uint32_t)y1<<24)^0x00800080;
            }
            fwrite(shown,4,BURN_W*BURN_H,stdout);
        }
        return 0;
    }
    for(int kind=1;kind<BURN_KINDS;kind++) for(int wear=0;wear<=10;wear+=wear==7?3:wear?4:3) {
        long total=0,most=0,read=0;int items=0;
        b.claw=c.claw=b.dma=c.dma=1;
        for(int n=0;n<400;n++) {
            burn_step(&b,kind,wear);burn_step(&c,kind,wear);
            assert(b.count<=BURN_ITEMS && !b.lost && b.shift>=0 && b.shift<=BURN_RIM && b.light>230 && b.light<260);
            assert(b.shift==c.shift);
            if(b.count>items) items=b.count;
            int same=n%40==0;
            if(same) for(int i=0;i<BURN_W*(BURN_H+BURN_RIM);i++) one[i]=two[i]=i*2654435761u;
            puts_=gets_=0;lo=0;hi=BURN_W*(BURN_H+b.shift);
            burn_paint(&b,one,0,BURN_H);
            total+=puts_;if(puts_>most) most=puts_;if(gets_>read) read=gets_;
            if(same) {          /* in pieces, as lines arrive: same picture, nothing outside the piece */
                for(int y=0;y<BURN_H;y+=135) {lo=y*BURN_W;hi=(y+135+(y+135==BURN_H?c.shift:0))*BURN_W;burn_paint(&c,two,y,y+135);}
                assert(!memcmp(one,two,sizeof(one)));
            }
        }
        assert(!stray);
        double ms=most*4/245e3+read*4/55e3;
        printf("look %d wear %2d: most %5.1f ms a frame at the measured speeds, %3d items, %ld KB read\n",kind,wear,ms,items,read*4/1024);
        if(ms>=12) slow=1;
    }
    assert(!slow);
    puts("OK");
}
