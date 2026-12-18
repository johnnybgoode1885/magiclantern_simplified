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
    clock_us+=900;
    return mode==FAIL;
}
static int snap(struct jp_frame *f,const struct jp_frame *p){
    step=dma=0;last_dst=p?SECOND:DST;
    if(mode!=STALE)src_id++;
    if(mode==LOST)n++;
    return jp_snapshot(last_dst,2,f,p);
}
int main(void){
    struct jp_frame a={0};
    n=0xfffffffe;clock_us=0xfffff000;tick=0xf4000;
    assert(!snap(&a,NULL)&&a.id==0xffffffff&&a.copy_us==JP_BANDS*900);
    const int expected[]={JP_OK,JP_TIMEOUT,JP_GAP,JP_REPEAT,JP_CHANGED,JP_CADENCE,JP_COPY,JP_MODE,JP_CURSOR,JP_GAP,JP_CHANGED};
    for(mode=0;mode<sizeof(expected)/sizeof(*expected);mode++){
        n=a.id;tick=a.tick;src_id=1;
        struct jp_frame b={0};
        int rc=snap(&b,&a);
        assert(rc==expected[mode]);
        if(!rc)assert(b.id==0&&b.copied==JP_BANDS&&a.hash!=b.hash);
        assert(jp_stride_hash(DST)==a.hash);
    }
    puts("RAW14 snapshot: 11 cases passed, including timer and sequence wrap");
}
