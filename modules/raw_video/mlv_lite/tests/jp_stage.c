#include <stdint.h>
#include <stdio.h>
#include <assert.h>
#include <string.h>
static unsigned clock_us,n,state,cursor,tick,mode,dma,step,src_id,last_dst;
static unsigned sample(unsigned);
static unsigned get_us_clock(void){return clock_us;}
static int jp_geometry(void);
static unsigned raw_5d4_write_edmac8(void){return cursor;}
static unsigned raw_5d4_write_completions(void){return n;}
static unsigned raw_5d4_write_ticks(void){return tick;}
static int xdmac_copy_sync(int,void*,void*,unsigned);
#define READ(a) sample(a)
#include "../jp_capture.h"
enum { DST=0x50000000, SECOND=0x52000000, GOOD=0, STALL, GAP, STALE, TORN, SLOW, FAIL, WRONG, BACK, LOST, REUSED };
static unsigned data[2][JP_BANDS];
static unsigned sample(unsigned a){
    if(a==0xd0026400)return state;
    if(a==0xd0026408)return cursor;
    if(a>=JP_CANON&&a<JP_CANON+JP_BYTES)return (a-JP_CANON)^src_id;
    unsigned base=a>=SECOND?SECOND:DST;
    assert(a>=base&&a<base+JP_BYTES);
    return (a-base)^data[base==SECOND][(a-base)/JP_BAND];
}
static int jp_geometry(void){
    clock_us+=500;
    if(mode==WRONG)return 0;
    if(mode==STALL)return 1;
    if(step<32){
        state=8;cursor=JP_BASE+JP_PITCH*(++step*69);
        if(mode==BACK&&step==6)cursor=JP_BASE+JP_PITCH;
    }else if(step==32){
        ++step;state=0;cursor=JP_LAST;n+=mode==GAP?2:1;
        tick=(tick+(mode==SLOW?42000:40000))&0xfffff;
        if(mode==REUSED)src_id++;
    }
    return 1;
}
static int xdmac_copy_sync(int chan,void *d,void *s,unsigned bytes){
    unsigned off=(uintptr_t)d-last_dst;
    assert(chan==2&&bytes==JP_BAND&&off==JP_BAND*dma);
    assert((uintptr_t)s==JP_CANON+off);
    assert(cursor>=JP_BASE+(JP_TOP+2)*JP_PITCH+off+JP_BAND);
    data[last_dst==SECOND][dma++]=src_id^(mode==TORN);
    if(!state){n++;tick+=40000;}
    clock_us+=900;
    return mode==FAIL;
}
static int snap(struct jp_frame *f,const struct jp_frame *p){
    step=dma=0;last_dst=p?SECOND:DST;
    if(mode!=STALE)src_id++;
    if(mode==LOST)n++;
    return jp_snapshot(last_dst,2,f,p);
}
static int jp_idle_source(void){return !state;}
#include "../jp_stage.h"
int main(void){
    struct jp_frame a={0},b={0};
    assert(!snap(&a,NULL));
    step=0;assert(jp_moving());mode=STALL;assert(!jp_moving());mode=GOOD;
    cursor=JP_LAST;n=5;state=0;cursor=JP_LAST;last_dst=SECOND;dma=0;
    assert(jp_stage(SECOND,2,&b,5,&a)==JP_GAP);
    state=8;
    assert(jp_stage(SECOND,2,&b,4,&a)==JP_CURSOR);
    state=0;
    assert(jp_stage(SECOND,2,&b,4,&a)==JP_REPEAT);
    src_id++;dma=0;mode=TORN;
    assert(jp_stage(SECOND,2,&b,4,&a)==JP_CHANGED);
    dma=0;mode=FAIL;
    assert(jp_stage(SECOND,2,&b,4,&a)==JP_COPY);
    dma=0;mode=GOOD;b=(struct jp_frame){0};
    assert(!jp_stage(SECOND,2,&b,0xfffffffe,&a));
    assert(b.hash!=a.hash && b.copied==10);
    puts("Stopped writer staging passed");
}
