#include "../../src/rom_guard_5d4.h"
#pragma once
/* Grain in JPEG photos. Canon develops a photo into memory (6720 pixels a row, two bytes
 * each), then starts JPEG compression from its own handler in a state table. A RAM copy of
 * that table calls us first. Static trace of 1.3.3.
 * Include grain.h before this file. */
#include <stdint.h>
#ifndef PHOTO_READ
#define PHOTO_READ(a) (*(const volatile uint32_t *)(uintptr_t)(a))
#define PHOTO_CALL1(f,a) (((uint32_t (*)(uint32_t))(uintptr_t)(f))(a))
#define PHOTO_CALL2(f,a,b) (((uint32_t (*)(uint32_t,uint32_t))(uintptr_t)(f))(a,b))
#endif
enum { PHOTO_TILE=256, PHOTO_TALL=128, PHOTO_BLOCK=256, PHOTO_BAND=64, PHOTO_PITCH=6720, PHOTO_ROWS=4480, PHOTO_SD=18 };
enum { PHOTO_INPUTS=8, PHOTO_STATES=4, PHOTO_WORDS=PHOTO_INPUTS*PHOTO_STATES*2, PHOTO_WORD=9 };  /* input 1, state 0 */
#ifndef PHOTO_TICK
#define PHOTO_TICK() ((void)0)
#endif
#define PHOTO_STATE  0x8E3Cu        /* Develop: job at +20, JPEG state object at +8 */
#define PHOTO_TABLE  0xFEB7C89Cu
#define PHOTO_START  0xFE55805Du    /* YuvToJpegPathStart */
/* RAW+JPEG has its own machine: one start compresses the CR2's inner JPEG and the JPEG file. */
#define PHOTO_PAIR_TABLE 0xFEB7C99Cu
#define PHOTO_PAIR_START 0xFE558BF9u    /* YuvToJpegPathStartPara */
#define PHOTO_GEOM   0xFEB1F8B8u    /* source window by aspect and size */
#define PHOTO_STRIPS 0xFEB1F960u    /* the same for photos cut in strips */

struct photo { uint32_t id,type,size,aspect,strip,strips,address,width,rows; };

/* What the encoder is about to read. Zero when it is not a plain JPEG source. */
static int photo_find(struct photo *p,int pair) {
    uint32_t job=PHOTO_READ(PHOTO_STATE+20);
    p->id=PHOTO_CALL1(0xFE499A37,job);                  /* the photo's number, 0 if job is bad */
    if(!p->id) return 0;
    p->type=PHOTO_CALL1(0xFE499B15,job);
    if(pair) {                                          /* all types of this photo, less the RAW */
        p->type|=PHOTO_READ(PHOTO_CALL1(0xFE49ED35,job)+0x730);
        if(!(p->type&0x10000)) return 0;
        p->type&=~0x10000u;
        if(!p->type || (p->type&(p->type-1))) return 0;
    }
    if(p->type&0x1D000) return 0;                       /* small RAW goes another way */
    p->strips=PHOTO_CALL1(0xFE36D069,job);
    p->strip=PHOTO_CALL1(0xFE36E0BB,job);
    p->address=p->strips?PHOTO_CALL2(0xFE36E27D,job,p->strip):PHOTO_CALL1(0xFE36E24B,job);
    p->size=PHOTO_CALL1(0xFE36DC77,p->type);
    p->aspect=PHOTO_CALL2(0xFE36DC29,job,p->type);
    if(p->size>5 || p->aspect>3 || p->strip>7 || (!p->strips && p->strip)) return 0;
    unsigned at=p->aspect*7+p->size;
    uint32_t g=p->strips?PHOTO_READ(PHOTO_STRIPS+at*32+p->strip*4):PHOTO_READ(PHOTO_GEOM+at*4);
    if(g<0x1D65000 || g>=0x1D67000) return 0;
    g+=0xFCDBA674u;                                     /* the second processor's copy, in ROM */
    p->width=PHOTO_READ(g)*PHOTO_READ(g+4)+PHOTO_READ(g+8);
    p->rows=PHOTO_READ(g+12)*PHOTO_READ(g+16)+PHOTO_READ(g+20);
    /* The CR2's inner JPEG reads the whole picture, also when the JPEG file is a smaller size. */
    if(pair && !p->aspect) {p->width=PHOTO_PITCH;if(!p->strips) p->rows=PHOTO_ROWS;}
    uint32_t a=p->address&~0x40000000u;
    return p->width && p->width<=PHOTO_PITCH && !(p->width&1) && p->rows && p->rows<=PHOTO_ROWS &&
        !(a&3) && a>=0x400000 && a<0x40000000u-p->rows*PHOTO_PITCH*2;
}

/* One tile word per two pixels: brightness noise in bytes 0 and 2, blue and red difference
 * noise in bytes 1 and 3. Rows are stored twice so a block never wraps. */
struct photo_grain {
    uint32_t tile[PHOTO_TALL][PHOTO_TILE];
    uint16_t strength[256];                             /* by brightness, 1/256 */
    uint32_t line[PHOTO_BLOCK/2],seed;
    int8_t field[PHOTO_TALL][PHOTO_TILE];
};

static uint32_t photo_random(uint32_t *s) {*s^=*s<<13;*s^=*s>>17;*s^=*s<<5;return *s;}

/* A grain cloud is 5.1 um, a pixel 5.4 um of a 36 mm frame: nearly 1 4 6 4 1. */
static void photo_field(struct photo_grain *g,uint32_t *s,int sd) {
    int8_t row[PHOTO_TILE];
    for(int y=0;y<PHOTO_TALL;y++) for(int x=0;x<PHOTO_TILE;x++) {
        int sum=0;
        for(int k=0;k<8;k++) sum+=(int)(photo_random(s)>>12&31);
        g->field[y][x]=sum-124;                         /* one sd is 26 */
    }
    for(int y=0;y<PHOTO_TALL;y++) {
        const int8_t *t=g->field[y];
        #define T(d) t[(x+(d))&(PHOTO_TILE-1)]
        for(int x=0;x<PHOTO_TILE;x++) row[x]=((T(-2)+T(2)+4*(T(-1)+T(1))+6*T(0)+4+1024*8)>>3)-1024;  /* 26*8.37/8 */
        #undef T
        for(int x=0;x<PHOTO_TILE;x++) g->field[y][x]=row[x];
    }
    for(int x=0;x<PHOTO_TILE;x++) {
        #define T(d) g->field[(y+(d))&(PHOTO_TALL-1)][x]
        for(int y=0;y<PHOTO_TALL;y++) {
            int v=(T(-2)+T(2)+4*(T(-1)+T(1))+6*T(0))*sd+1140*1024;             /* 27.2*8.37 is 228, sd in tenths */
            v=v/2280-512+(v%2280>=1140);
            row[y]=v>70?70:v<-70?-70:v;
        }
        #undef T
        for(int y=0;y<PHOTO_TALL;y++) g->field[y][x]=row[y];
    }
}

/* Colors share 0.8 of their grain (measured on film scans): brightness gets 0.94 of it, the two
 * color differences 0.28 and 0.29, that is 0.3 of the brightness grain, on their own. */
static void photo_tile(struct photo_grain *g,int gray) {
    uint32_t s=0x1d872b41;
    for(int part=0;part<3;part++) {
        photo_field(g,&s,part?PHOTO_SD*3:PHOTO_SD*10);
        /* The random draw has a small mean of its own. Take it out, or grain shifts the picture. */
        int mean=0;
        for(int y=0;y<PHOTO_TALL;y++) for(int x=0;x<PHOTO_TILE;x++) mean+=g->field[y][x];
        for(uint32_t left=mean<0?-mean:mean,i=0;left;left--) {
            i=(i+7919)&(PHOTO_TILE*PHOTO_TALL-1);
            g->field[i/PHOTO_TILE][i%PHOTO_TILE]+=mean<0?1:-1;
        }
        for(int y=0;y<PHOTO_TALL;y++) for(int x=0;x<PHOTO_TILE/2;x++) {
            const int8_t *v=g->field[y]+2*x;
            uint32_t *w=&g->tile[y][x];
            if(!part) *w=(v[0]&255)|(uint32_t)(v[1]&255)<<16;
            else if(!gray) *w|=(uint32_t)(v[0]&255)<<(part==1?8:24);
            w[PHOTO_TILE/2]=*w;
        }
    }
}

/* One pixel sees 2.17 times what a 48 um hole does. */
static void photo_strength(struct photo_grain *g,int grain) {
    for(int v=0;v<256;v++) {
        int tone=grain_tone[v>>4]*(16-(v&15))+grain_tone[(v>>4)+1]*(v&15);
        g->strength[v]=((unsigned)tone*grain*1908+(1u<<19))>>20;
    }
}

static inline void photo_copy(uint32_t *to,const uint32_t *from,unsigned words) {
#ifdef __arm__
    for(;words>=8;words-=8)
        __asm__ volatile("ldmia %1!,{r3,r4,r5,r6,r8,r10,r11,r12}\n\tstmia %0!,{r3,r4,r5,r6,r8,r10,r11,r12}"
            :"+r"(to),"+r"(from)::"r3","r4","r5","r6","r8","r10","r11","r12","memory");
#endif
    while(words--) *to++=*from++;
}

/* Two 16 bit numbers in one word, as the camera's CPU handles them. */
#ifdef __arm__
#define PHOTO_ONE(name,text) static inline uint32_t name(uint32_t a) {uint32_t r;__asm__(text:"=r"(r):"r"(a));return r;}
#define PHOTO_TWO(name,text) static inline uint32_t name(uint32_t a,uint32_t b) {uint32_t r;__asm__(text:"=r"(r):"r"(a),"r"(b));return r;}
PHOTO_ONE(photo_low,"sxtb16 %0,%1")
PHOTO_ONE(photo_high,"sxtb16 %0,%1,ror #8")
PHOTO_ONE(photo_luma,"uxtb16 %0,%1,ror #8")
PHOTO_ONE(photo_byte,"usat16 %0,#8,%1")
PHOTO_ONE(photo_sbyte,"ssat16 %0,#8,%1")
PHOTO_TWO(photo_sum,"sadd16 %0,%1,%2")
#else
static inline uint32_t photo_pair(int a,int b) {return (a&0xffff)|(uint32_t)b<<16;}
static inline int photo_clip(int v,int lo,int hi) {return v<lo?lo:v>hi?hi:v;}
static inline uint32_t photo_low(uint32_t a) {return photo_pair((int8_t)a,(int8_t)(a>>16));}
static inline uint32_t photo_high(uint32_t a) {return photo_low(a>>8);}
static inline uint32_t photo_luma(uint32_t a) {return a>>8&0xff00ff;}
static inline uint32_t photo_byte(uint32_t a) {return photo_pair(photo_clip((int16_t)a,0,255),photo_clip((int16_t)(a>>16),0,255));}
static inline uint32_t photo_sbyte(uint32_t a) {return photo_pair(photo_clip((int16_t)a,-128,127),photo_clip((int16_t)(a>>16),-128,127));}
static inline uint32_t photo_sum(uint32_t a,uint32_t b) {return photo_pair((int16_t)a+(int16_t)b,(int16_t)(a>>16)+(int16_t)(b>>16));}
#endif

/* Measured on the camera: bytes are blue difference, brightness, red difference, brightness.
 * The differences are signed, 0 is gray. Both pixels take the first one's strength. */
__attribute__((optimize("O2")))
static void photo_rows(struct photo_grain *g,uint32_t *at,unsigned width,unsigned rows) {
    for(unsigned y0=0;y0<rows;y0+=PHOTO_BAND) {
        unsigned y1=y0+PHOTO_BAND<rows?y0+PHOTO_BAND:rows;
        PHOTO_TICK();
        for(unsigned x0=0;x0<width;x0+=PHOTO_BLOCK) {
            unsigned n=(width-x0<PHOTO_BLOCK?width-x0:PHOTO_BLOCK)/2;
            uint32_t r=photo_random(&g->seed);           /* a fresh piece of the tile per block */
            for(unsigned y=y0;y<y1;y++) {
                uint32_t *p=at+(y*PHOTO_PITCH+x0)/2;
                const uint32_t *noise=g->tile[(y+(r>>8))&(PHOTO_TALL-1)]+(r&(PHOTO_TILE/2-1));
                const uint16_t *strength=g->strength;
                photo_copy(g->line,p,n);
                for(uint32_t *q=g->line,*end=q+n;q<end;q++) {
                    uint32_t w=*q,v=*noise++,s=strength[w>>8&255];
                    /* A product per half. The low one borrows at most 1/256 level from the high one. */
                    uint32_t l=photo_high(photo_low(v)*s+0x800080),c=photo_high(photo_high(v)*s+0x800080);
                    l=photo_byte(photo_sum(photo_luma(w),l));
                    c=photo_sbyte(photo_sum(photo_low(w),c))&0xff00ff;
                    *q=l<<8|c;
                }
                photo_copy(p,g->line,n);
            }
        }
    }
}

/* Canon's two JPEG machines: one file, or RAW+JPEG. Same four states, start is input 1. */
static const struct { uint32_t table,start,inputs; } photo_machine[2]={
    {PHOTO_TABLE,PHOTO_START,PHOTO_INPUTS},
    {PHOTO_PAIR_TABLE,PHOTO_PAIR_START,PHOTO_INPUTS-1},
};

/* The state object, if it is exactly the one we know and uses this table. */
static uint32_t photo_object(int pair,uint32_t table) {
    uint32_t o=PHOTO_READ(PHOTO_STATE+8+4*pair);
    if((o&3) || o<0x1000 || o>=0x4000000) return 0;
    return PHOTO_READ(o)==0xFEF22602 && PHOTO_READ(o+16)==table && PHOTO_READ(o+20)==photo_machine[pair].inputs &&
        PHOTO_READ(o+24)==PHOTO_STATES?o:0;
}
static int photo_firmware(void) {
    for(int n=0;n<2;n++)
        if(PHOTO_READ(photo_machine[n].table+PHOTO_WORD*4)!=photo_machine[n].start ||
            !(n ? ML5D4_CHECK(0xfe558bf8, 0xdab33256u) : ML5D4_CHECK(0xfe55805c, 0x5b9fa174u))) return 0;
    return PHOTO_READ(PHOTO_GEOM)==0x1D65868 && PHOTO_READ(0xFEB1FEDC)==672;
}
