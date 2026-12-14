#ifndef MOCK_PHASE
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
extern int lv_paused;
extern void PauseLiveView(void);
extern int ResumeLiveView(void);
extern int raw_5d4_writer_trace_start(void);
extern unsigned raw_5d4_writer_trace_stop(uint32_t (*)[2],unsigned);
extern uint32_t raw_5d4_write_ticks(void);
extern uint32_t raw_5d4_write_edmac8(void);
#define READ(a) (*(const volatile uint32_t *)(uintptr_t)(a))
#define CMOS (*(volatile uint32_t *)0x12f64)
#define STOCK ((const void *)0x7e12307c)
#endif
/* Right-shift control. Never enlarge the DMA footprint. */
#define ORIGINAL 0x7e12307cu
static uint32_t image[0x37dc/4] __attribute__((aligned(32)));
static unsigned prepare(void)
{
    memcpy(image,STOCK,sizeof(image));
    for(unsigned bank=0;bank<=9;bank++){
        unsigned j=bank?(0x1f24+196*(bank-1))/4:0xba8/4;
        if(image[j]!=(bank?0x072a1d00:0x1d00072a) ||
           image[j+1]!=(bank?0x1d0b1d40:0x1d401d0b))return 0;
        image[j]=bank?0x090a1d00:0x1d00090a;
        image[j+1]=bank?0x1e1b1d40:0x1d401e1b;
    }
    return 1;
}
#ifndef PIXEL
#define PIXEL(a) (*(volatile const uint16_t *)(uintptr_t)(a))
#endif
const uint32_t rawprobe_abi=1;
#define SH 0x40d6c000u
#define TABLE 0xfede36e4u
#define BASE 0x06201988u
#define LAST (BASE+7434u*2213u)
#define ROUTE (SH+0x37014)
#define SEL 0x56a34u
#define TAG 0x55570000u
enum { N=5, CAP=64, BYTES=64*112, META=6, STEP=META+(BYTES+11)/12, STRIDE=1+N*STEP+CAP, ROWS=1+3*STRIDE };
static uint32_t report[ROWS][3],requests[CAP][2];
static unsigned cursor,hook,phase;
static int ready(unsigned id)
{
    return READ(0x47bf4)==1444 && READ(SH+0x58010)==0x0875180c && lv && !lv_paused && is_movie_mode() && !RECORDING_STATE &&
        video_mode_fps==25 && video_mode_resolution==3 && !video_mode_crop &&
        lv_dispsize==1 && READ(0x1362c)==11 && READ(0x9fe8)==SH &&
        READ(0x13658)==4248 && READ(0x1365c)==2214 &&
        raw_lv_is_enabled() && lv_raw_get_width()==4248 &&
        lv_raw_get_height()==2214 && lv_raw_get_bits_per_pixel()==14 &&
        (uintptr_t)lv_raw_get_buffer()==(BASE|0x40000000u) &&
        READ(SH+0x26408)==BASE && READ(SH+0x26410)==0x08a41d0a &&
        READ(SH+0x3724c)==0x20 && READ(0x56a30)==8 && READ(SEL)==id &&
        READ(SEL+4)==0 && READ(SEL+8)==4248 && READ(SEL+12)==2213 &&
        READ(SEL+16)==2 && READ(0x842c)==hook;
}
static unsigned route(void){return (READ(ROUTE)>>16)&63;}
static int end_ok(unsigned id,unsigned k)
{
    return ready(id) && route()==id && !READ(0xd0026400) &&
        READ(0xd0026408)==LAST && raw_5d4_write_edmac8()==LAST &&
        raw_5d4_write_completions()==k;
}
static int patch(uint32_t (*r)[3],unsigned verify)
{
    /* x=3736, two four-row bands. 8 sites per 7 little-endian words. */
    for(unsigned y=0;y<8;y++)for(unsigned x=0;x<448;x++){
        unsigned i=448*y+x;
        uint16_t v=PIXEL((BASE|0x40000000u)+(y<4?448+y:1070+y)*7434+3736*7/4+x*2);
        uint32_t *p=&r[META+i/6][(i%6)/2];
        if(verify){if((uint16_t)(*p>>(16*(i&1)))!=v)return 0;}
        else if(i&1)*p|=(uint32_t)v<<16;
        else *p=v;
    }
    return 1;
}
static unsigned sample(unsigned stage,unsigned id)
{
    uint32_t (*r)[3]=report+2+phase*STRIDE+stage*STEP;
    unsigned start=get_us_clock(),seen=0,k=0,prior=0;
    for(unsigned i=0;i<36;i++){
        if(!ready(id))return 3;
        unsigned n=raw_5d4_write_completions(),t=get_us_clock();
        unsigned s=READ(0xd0026400),p=READ(0xd0026408);
        if(t-start>330000)return 4;
        if(n!=raw_5d4_write_completions() || s!=READ(0xd0026400) || route()!=id){
            seen=0;
        }else if(s==8 && p>BASE && p<LAST){
            if(!seen || k!=n){
                k=n;seen=1;r[0][0]=t;r[0][1]=p;r[0][2]=n;
            }else{
                if(p<=prior)return 7;
                seen++;r[1][0]=t;r[1][1]=p;r[1][2]=n;
            }
            prior=p;
        }else if(seen>=2 && n==k+1 && end_ok(id,n)){
            unsigned dt=r[1][0]-r[0][0],dp=r[1][1]-r[0][1];
            if(dt<1000 || dt>33000 || dp<500*dt || dp>530*dt)return 7;
            unsigned tick=raw_5d4_write_ticks();
            r[2][0]=t;r[2][1]=tick;r[2][2]=n;
            r[3][0]=id;r[3][1]=READ(ROUTE);r[3][2]=p;
            r[4][0]=BASE;r[4][1]=start;
            if(!patch(r,0)||!end_ok(id,n)||!patch(r,1)||!end_ok(id,n)||
                tick!=raw_5d4_write_ticks())return 8;
            r[4][2]=get_us_clock();
            if(r[4][2]-t>3000)return 9;
            uint32_t hash=2166136261u;
            for(unsigned j=0;j<BYTES/4;j++)hash=(hash^r[META+j/3][j%3])*16777619u;
            r[5][0]=seen;r[5][1]=hash;r[5][2]=READ(SH+0x26410);
            return 0;
        }else seen=0;
        msleep(10);
    }
    return 4;
}
static unsigned capture(uint32_t (*r)[3])
{
    if(!ready(8)||route()!=8)return 1;
    if(!raw_5d4_writer_trace_start())return 2;
    hook=READ(0x842c);
    unsigned error=hook==TABLE?3:0;
    if(!error)msleep(80);
    for(unsigned i=0;i<N&&!error;i++){
        if(i)msleep(300);
        error=sample(i,8);
        if(!error){
            for(unsigned j=0;j<i;j++)
                if(r[6+i*STEP][1]==r[6+j*STEP][1])error=14;
            if(!error)r[0][1]++;
        }
    }
    unsigned count=raw_5d4_writer_trace_stop(requests,CAP);
    hook=TABLE;
    if(!ready(8)||route()!=8)return 5;
    if(error)return error;
    if(!count||count>=CAP)return 6;
    r[0][2]=count;
    for(unsigned i=0;i<count;i++){
        uint32_t *p=r[1+N*STEP+i];
        p[0]=i;p[1]=requests[i][0];p[2]=requests[i][1];
    }
    return 0;
}
static unsigned measure(void)
{
    hook=TABLE;
    if(CMOS!=ORIGINAL || READ(0xfe5a3bb8)!=0x12f38 ||
       READ(0xfe20cb80)!=0x1362c || !ready(8) || route()!=8 || !prepare())return 10;
    for(phase=0;phase<3;phase++){
        if(phase){
            if(CMOS!=ORIGINAL || !ready(8) || route()!=8)return 11;
            if(phase==1)CMOS=(uint32_t)(uintptr_t)image;
            PauseLiveView();
            msleep(500);
            if(!lv_paused || !ResumeLiveView())return 12;
            msleep(1500);
        }
        uint32_t (*r)[3]=report+1+phase*STRIDE;
        unsigned err=capture(r);
        if(err)return err;
        if(CMOS!=(phase==1?(uint32_t)(uintptr_t)image:ORIGINAL))return 13;
        if(phase==1)CMOS=ORIGINAL;
        report[0][1]++;
    }
    return 0;
}
void rawprobe_run(uint32_t out[4]){
    static unsigned once;
    if(!once){
        once=1;
        report[0][0]=measure();
        if(CMOS==(uint32_t)(uintptr_t)image)CMOS=ORIGINAL;
        report[0][2]=CMOS;
    }
    out[0]=TAG|cursor;
    memcpy(out+1,report[cursor],12);
    if(++cursor==ROWS)cursor=0;
}
