/* Deterministic Canon-writer simulation. Copy service rates are swept
 * inputs, not measured camera throughput. No device access. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
static uint64_t t;
static unsigned get_us_clock(void){return (unsigned)t;}
static unsigned reg(unsigned);
static int jp_geometry(void);
static unsigned raw_5d4_write_completions(void);
static unsigned raw_5d4_write_edmac8(void);
static unsigned raw_5d4_write_ticks(void);
static int xdmac_copy_sync(int,void*,void*,unsigned);
#define READ(a) reg(a)
#include "../jp_capture.h"
enum { PERIOD=40000, BUSY=32000, BUFFER=0x51000000 };
static unsigned mbps,stall,point,once,tag[JP_BANDS],budget,tear;
static unsigned pass(void){return t/PERIOD;}
static unsigned phase(void){return t%PERIOD;}
static unsigned rows(void){return phase()<BUSY ? phase()*2214u/BUSY : 2213;}
static unsigned raw_5d4_write_completions(void){return pass()+(phase()>=BUSY);}
static unsigned raw_5d4_write_edmac8(void){return JP_LAST;}
static unsigned raw_5d4_write_ticks(void){
    return ((raw_5d4_write_completions()-1)*PERIOD+BUSY)&0xfffff;
}
static int jp_geometry(void){
    t+=16;
    if(!once && phase()>=point){once=1;t+=stall;}
    return 1;
}
static unsigned reg(unsigned a){
    if(a==0xd0026400)return phase()<BUSY?8:0;
    if(a==0xd0026408)return JP_BASE+JP_PITCH*rows();
    if(a>=BUFFER){
        unsigned off=a-BUFFER;
        assert(off<JP_BYTES);
        return tag[off/JP_BAND]^off;
    }
    unsigned off=a-JP_CANON;
    assert(off<JP_BYTES);
    unsigned generation=pass()+((JP_TOP+off/JP_PITCH)<rows());
    return generation^off;
}
static int xdmac_copy_sync(int c,void *d,void *s,unsigned size){
    unsigned off=(uintptr_t)s-JP_CANON;
    assert(c==1 && size==JP_BAND && off%JP_BAND==0 && off<JP_BYTES);
    assert((uintptr_t)d==BUFFER+off && rows()>=JP_TOP+(off+size)/JP_PITCH+2);
    unsigned before=pass();
    tag[off/JP_BAND]=before+1;
    t+=(size+mbps-1)/mbps+45;
    if(pass()!=before && rows()>JP_TOP+off/JP_PITCH)tear=1;
    return 0;
}
static int acquire(struct jp_frame *f,struct jp_frame *p){
    *f=(struct jp_frame){0};
    tear=0;
    int rc=jp_snapshot(BUFFER,1,f,p);
    if(!rc){
        assert(!tear && f->id==raw_5d4_write_completions());
        for(unsigned k=0;k<JP_BANDS;k++)assert(tag[k]==f->id);
    }
    return rc;
}
int main(void){
    struct jp_frame a,b;
    unsigned rates[]={300,400,450,500,550,650,800,1000,1500};
    for(unsigned i=0;i<sizeof rates/sizeof *rates;i++){
        mbps=rates[i];t=0;point=stall=0;once=1;
        int rc=acquire(&a,NULL);
        unsigned count=0;
        for(;!rc&&count<1000;count++){
            budget=PERIOD-(t%PERIOD);
            rc=acquire(&b,&a);
            if(!rc){assert(b.id==a.id+1);a=b;}
        }
        printf("model %u MB/s, %u accepted, status %d, last idle margin %u us\n",
               mbps,count,rc,count?budget:0);
        if(mbps>=650)assert(!rc);
    }
    unsigned rejected=0,checked=0;
    for(mbps=400;mbps<=1200;mbps+=100)
        for(point=0;point<BUSY;point+=500)
            for(stall=0;stall<=85000;stall+=1000){
                once=1;t=0;
                if(acquire(&a,NULL))continue;
                once=0;
                t=PERIOD;
                int rc=acquire(&b,&a);
                checked++;rejected+=!!rc;
            }
    assert(checked&&rejected&&checked>rejected);
    printf("model %u delay cases, %u rejected, no accepted mixed generation\n",checked,rejected);
}
