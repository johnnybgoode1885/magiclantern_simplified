/* 5D4.133. Existing RAW14 Live View only. The core writer trace owns
 * its RAM callback and restores the original table on normal stop. */
#ifndef MOCK_PHASE
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
extern int lv_paused;
extern int raw_5d4_writer_trace_start(void);
extern unsigned raw_5d4_writer_trace_stop(uint32_t (*)[2],unsigned);
extern uint32_t raw_5d4_write_ticks(void);
extern uint32_t raw_5d4_write_edmac8(void);
#define READ(a) (*(const volatile uint32_t *)(uintptr_t)(a))
#endif
const uint32_t rawprobe_abi=1;
enum { N=120, CAP=64, STRIDE=4, ROWS=1+N*STRIDE+CAP };
static uint32_t report[ROWS][3],requests[CAP][2];
static unsigned cursor;
#define SH 0x40d6c000u
#define TABLE 0xfede36e4u
#define END_BYTES (7434u*2213u)

static int ready(void)
{
    return lv && !lv_paused && is_movie_mode() && !RECORDING_STATE &&
        video_mode_fps==25 && video_mode_resolution==3 && !video_mode_crop &&
        lv_dispsize==1 && READ(0x1362c)==11 && READ(0x9fe8)==SH &&
        READ(0x13658)==4248 && READ(0x1365c)==2214 &&
        raw_lv_is_enabled() && lv_raw_get_width()==4248 &&
        lv_raw_get_height()==2214 && lv_raw_get_bits_per_pixel()==14 &&
        READ(SH+0x26410)==0x08a41d0a;
}
static unsigned capture(void)
{
    if(!ready() || READ(0x842c)!=TABLE)return 1;
    if(!raw_5d4_writer_trace_start())return 2;
    uint32_t hook=READ(0x842c),start=get_us_clock();
    unsigned error=0;
    for(unsigned i=0;i<N;i++){
        if(!ready() || hook==TABLE || hook!=READ(0x842c)){error=3;break;}
        uint32_t (*r)[3]=report+1+i*STRIDE;
        uint32_t count=raw_5d4_write_completions();
        uint32_t tick=raw_5d4_write_ticks(),last=raw_5d4_write_edmac8();
        uint32_t base=READ(SH+0x26408)&0x3fffffff;
        uint32_t t=get_us_clock(),state=READ(0xd0026400);
        uint32_t pos=READ(0xd0026408)&0x3fffffff;
        uint32_t end=get_us_clock(),hash=0,valid=0;
        uintptr_t addr=(uintptr_t)lv_raw_get_buffer();
        if(state==0 && base+END_BYTES==pos && pos==last &&
           addr==(base|0x40000000u) && base<=0x20000000u-END_BYTES)
            valid=rawprobe_fingerprint(addr,4248,2214,14,base,0x08a41d0a,state,count,&hash);
        unsigned stable=count==raw_5d4_write_completions() && tick==raw_5d4_write_ticks() &&
            base==(READ(SH+0x26408)&0x3fffffff) && state==READ(0xd0026400) &&
            (!valid || (pos==(READ(0xd0026408)&0x3fffffff) && addr==(uintptr_t)lv_raw_get_buffer()));
        r[0][0]=t;r[0][1]=end;r[0][2]=count;
        r[1][0]=tick;r[1][1]=last;r[1][2]=base;
        r[2][0]=state;r[2][1]=pos;r[2][2]=stable;
        r[3][0]=valid;r[3][1]=hash;r[3][2]=get_us_clock();
        report[0][1]=i+1;
        if(r[3][2]-start>2000000){error=4;break;}
        msleep(10);
    }
    unsigned n=raw_5d4_writer_trace_stop(requests,CAP);
    if(READ(0x842c)!=TABLE || !ready())return 5;
    if(!n || n>=CAP)return 6;
    report[0][2]=n;
    for(unsigned i=0;i<n;i++){
        uint32_t *p=report[1+N*STRIDE+i];
        p[0]=i;p[1]=requests[i][0];p[2]=requests[i][1];
    }
    return error;
}
void rawprobe_run(uint32_t out[4])
{
    static unsigned once;
    if(!once){once=1;report[0][0]=capture();}
    out[0]=0x50480000u|cursor;
    memcpy(out+1,report[cursor],12);
    if(++cursor==ROWS)cursor=0;
}
