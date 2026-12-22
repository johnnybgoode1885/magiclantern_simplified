#include "arm-mcr.h"
extern int canon_bayer_raw_update(void *);
#include "jp_bank_hook.h"
enum { JP_FULL=2214*JP_PITCH };
static unsigned jp_diag[2][3],jp_seq[6][3],jp_out[6][4],jp_wait[6];
static volatile unsigned jp_ready_count,jp_sent;
/* Separate from encoder pinning: engine shutdown cannot retire USB DMA. */
static volatile unsigned jp_send_uncertain;
static unsigned jp_slot(unsigned i){
    return ((unsigned)(uintptr_t)jp_grants[i]+127)&~63u;
}
static int jp_safe(unsigned i){
    unsigned base=jp_slot(i);
    return READ(base-4)==0x541fea10 && READ(base+JP_FULL)==0x541fea11;
}
#ifdef JP_ROLL
#include "jp_roll.h"
#else
static int parked(void){
    return jp_verified && jp_index<6 && jp_movie() && !raw_lv_is_enabled() &&
        !READ(0xd0026400) && READ(0xd0026408)==JP_LAST && ram(0xd92408)==JP_BASE &&
        ram(0xd92410)==0x08a41d0a && ram(0xda324c)==32 &&
        READ(JP_SLOT)==JP_TABLE && !jp_running && jp_safe(jp_index);
}
/* Re-arm only once the preceding private destination is physically active.
 * Wait for a subsequent complete Canon pass before returning any memory. */
static int jp_sequence(void){
    unsigned start=get_us_clock(),i=0,last=0,seen=0,armed=0;
    if(!jp_arm(jp_slot(0)))return JP_MODE;
    while(i<7 && (unsigned)get_us_clock()-start<520000u){
        if(!jp_movie() || !raw_lv_is_enabled() || ram(0xd92410)!=0x08a41d0a ||
           ram(0xda324c)!=32 || jp_conflict)break;
        unsigned base=i<6?jp_slot(i)&0x3fffffffu:JP_BASE;
        unsigned s=READ(0xd0026400),p=READ(0xd0026408);
        if(READ(0xd0026400)!=s)continue;
        if(s==8 && p>=base && p<=base+2213*JP_PITCH){
            if(p<last)break;
            if(p!=last)seen++;
            last=p;
            if(i<6 && !armed && seen>=2 && jp_claimed && !jp_running){
                if(jp_seen!=jp_slot(i) || !jp_detach())break;
                if(i<5 && !jp_arm(jp_slot(i+1)))break;
                armed=1;
            }
        }else if(!s && seen>=2 && p==base+2213*JP_PITCH){
            if(i<6){
                if(!armed || !jp_safe(i))break;
                jp_seq[i][0]=get_us_clock();
                jp_seq[i][1]=base;
                jp_seq[i][2]=jp_stride_hash(jp_input[i]);
            }
            i++;last=seen=armed=0;
        }
    }
    jp_diag[1][0]=i;jp_diag[1][1]=jp_seen;jp_diag[1][2]=READ(0xd0026408);
    if(!jp_detach() || (i!=7 && (jp_claimed || i || armed))){
        pinned=1;return JP_RELEASE;
    }
    if(i!=7)return JP_TIMEOUT;
    for(i=0;i<6;i++){
        if(!jp_safe(i)){pinned=1;return JP_GUARD;}
        if(jp_seq[i][2]!=jp_stride_hash(jp_input[i]))return JP_CHANGED;
        for(unsigned j=0;j<i;j++)if(jp_seq[i][2]==jp_seq[j][2])return JP_REPEAT;
        unsigned gap=i?jp_seq[i][0]-jp_seq[i-1][0]:40000;
        if(gap<36000 || gap>44000)return JP_CADENCE;
    }
    return JP_OK;
}
#endif
static int jp_acquire(void){
    if(!jp_movie()||raw_lv_is_enabled())return JP_MODE;
    void *skip[14];
    unsigned n=0,hi=0,lo=0;
    while(n<14 && hi+lo<6){
        void *candidate=fio_malloc(JP_FULL+4096);
        if(!candidate)break;
        unsigned a=(unsigned)(uintptr_t)candidate,i;
        if(hi<3 && a>=0x60010000 && a<=0x7eeff000)i=2*hi++;
        else if(lo<3 && a>=0x40010000 && a<=0x5eeff000)i=2*(lo++)+1;
        else {skip[n++]=candidate;continue;}
        jp_grants[i]=candidate;
        unsigned base=jp_slot(i);
        *U(base-4)=0x541fea10;*U(base+JP_FULL)=0x541fea11;
        jp_input[i]=base+JP_TOP*JP_PITCH;
    }
    jp_diag[0][0]=hi;jp_diag[0][1]=lo;jp_diag[0][2]=n;
    while(n)fio_free(skip[--n]);
    if(hi+lo!=6)return JP_ALLOC;
    int result=JP_MODE;
    raw_lv_request();msleep(350);
    if(jp_movie() && raw_lv_is_enabled() && (jp_geometry() ||
       (ram(0xd92410)==0x03751270 && ram(0xda324c)==0x120))){
        PauseLiveView();msleep(500);
        if(lv_paused && ResumeLiveView()){
            msleep(1500);
            if(jp_geometry() && READ(0x13650)==1 && READ(0x56a34)==8 &&
               jp_published() && READ(0x476d8)==0x46201988)
#ifdef JP_ROLL
                return JP_OK; /* keep RAW enabled through encoder drain */
#else
                result=jp_sequence();
#endif
        }
    }
    raw_lv_release();msleep(350);
    return result;
}
/* One producer and a serialized transport. Each slot is leased across both
 * sends. Never reuse on a timeout, even if only one strip was sent. */
static int jp_wait_slot(unsigned i){
    unsigned start=get_us_clock();
    while(i>=jp_sent/2+2){
        if(jp_send_uncertain)return 0;
        if((unsigned)get_us_clock()-start>750000u || !parked())return 0;
#ifdef JP_ROLL
        jp_pump();
        if(jr.fault)return 0;
        if(jr.captured==jp_limit)msleep(10);
#else
        msleep(10);
#endif
    }
    jp_wait[i%6]=get_us_clock()-start;
    return !jp_send_uncertain;
}
static void jp_publish(unsigned i,unsigned top,unsigned lower,unsigned len){
    unsigned irq=cli();
#ifdef JP_ROLL
    unsigned *meta=jr.metadata[i%2];
    meta[0]=jp_seq[i%6][0];meta[1]=jp_seq[i%6][2];meta[2]=words[35][1]+words[34][2];
    meta[3]=words[48][0];meta[4]=words[31][2];meta[5]=jr.overlap==i+1;
#endif
    jp_out[i%6][0]=top;jp_out[i%6][1]=lower;
    jp_out[i%6][2]=len;jp_out[i%6][3]=words[32][0];
    __asm__ volatile("":::"memory");
    jp_ready_count=i+1;
    sei(irq);
}
