/* Isolate a single extra sensor write before starting the encoders.
 * No software pixel moves. Only the added buffer belongs to ML. */
#include "arm-mcr.h"
extern int canon_bayer_raw_update(void *);
#include "jp_bank_hook.h"
enum { JP_FULL=2214*JP_PITCH };
static int jp_bank_idle(void){
    return jp_movie() && !raw_lv_is_enabled() && !READ(0xd0026400) &&
        READ(0xd0026408)==JP_LAST && ram(0xd92408)==JP_BASE &&
        ram(0xd92410)==0x08a41d0a && ram(0xda324c)==32 &&
        READ(JP_SLOT)==JP_TABLE && !jp_running;
}
static int parked(void){
#ifdef JP_OVERLAP
    if(raw_lv_is_enabled())return jp_verified && jp_index<2 && jp_movie() &&
        ram(0xd92410)==0x08a41d0a && ram(0xda324c)==32;
#endif
    return jp_verified && jp_index<2 && jp_bank_idle();
}
static int jp_guard_ok(void){
    return READ(jp_high-4)==0x541fea10 && READ(jp_high+JP_FULL)==0x541fea11;
}
#ifdef JP_OVERLAP
#include "jp_overlap.h"
#else
static int jp_collect(unsigned high){
    unsigned *log=words[97];
    log[0]=high;log[1]=READ(0x56a34);log[2]=READ(0x13650);
    if(!jp_arm(high))return JP_MODE;
    unsigned start=get_us_clock(),index=0,last=0,seen=0;
    while(index<2 && (unsigned)get_us_clock()-start<240000u){
        if(!jp_movie() || !raw_lv_is_enabled() || ram(0xd92410)!=0x08a41d0a ||
           ram(0xda324c)!=32 || jp_conflict)break;
        if(!jp_claimed)continue;
        unsigned base=index?JP_BASE:high&0x3fffffffu;
        unsigned s=READ(0xd0026400),p=READ(0xd0026408);
        if(READ(0xd0026400)!=s)continue;
        if(s==8 && p>=base && p<=base+2213*JP_PITCH){
            if(p<last)break;
            if(p!=last)seen++;
            last=p;
        }else if(!s && seen>=2 && p==base+2213*JP_PITCH){
            struct jp_frame *f=&jp_frames[index];
            f->observed_us=get_us_clock();
            f->tick=raw_5d4_write_ticks();
            f->id=raw_5d4_write_completions();
            f->copied=seen;
            f->hash=jp_stride_hash(jp_input[index]);
            words[99+index][0]=p;
            words[99+index][1]=last;
            words[99+index][2]=ram(0xd92408);
            index++;seen=last=0;
        }
    }
    int detached=jp_detach();
    words[98][0]=jp_claimed;words[98][1]=jp_seen;words[98][2]=index;
    if(!detached || (jp_claimed && (index!=2 || jp_seen!=high || !jp_guard_ok()))){
        pinned=1;
        return JP_RELEASE;
    }
    if(index!=2)return JP_TIMEOUT;
    unsigned gap=jp_frames[1].observed_us-jp_frames[0].observed_us;
    if(gap<38000 || gap>41708)return JP_CADENCE;
    return JP_OK;
}
#endif
#include "jp_sequence.h"
static int jp_acquire(void){
    if(!jp_movie() || raw_lv_is_enabled())return JP_MODE;
    /* Keep rejects briefly to avoid repeatedly receiving the same block. */
    void *skip[8];
    unsigned n=0,got=0;
    while(n<8 && got<3){
        void *candidate=fio_malloc(JP_FULL+4096);
        if(!candidate)break;
        unsigned a=(unsigned)(uintptr_t)candidate;
        words[101+n/3][n%3]=a;
        if(a>=0x60010000 && a<=0x7eeff000){
            jp_grants[got]=candidate;
            unsigned base=jp_slot(got);
            *U(base-4)=0x541fea10;*U(base+JP_FULL)=0x541fea11;
            got++;continue;
        }
        skip[n++]=candidate;
    }
    while(n){n--;fio_free(skip[n]);}
    if(got!=3)return JP_ALLOC;
    unsigned addr=(unsigned)(uintptr_t)jp_grants[0];
    words[97][0]=addr;
    if(addr<0x60010000 || addr>0x7eeff000)return JP_ALLOC;
    unsigned high=(addr+127)&~63u;
    *U(high-4)=0x541fea10;*U(high+JP_FULL)=0x541fea11;
    jp_input[0]=high+JP_TOP*JP_PITCH;
    jp_input[1]=JP_CANON;
    int result=JP_MODE;
    raw_lv_request();msleep(350);
    if(jp_movie() && raw_lv_is_enabled() && (jp_geometry() ||
       (ram(0xd92410)==0x03751270 && ram(0xda324c)==0x120))){
        PauseLiveView();msleep(500);
        if(lv_paused && ResumeLiveView()){
            msleep(1500);
            words[104][0]=jp_geometry();words[104][1]=READ(0x18c30);words[104][2]=READ(0x13620);
            words[105][0]=READ(0x13650);words[105][1]=READ(0x56a34);words[105][2]=READ(0x476d8);
            if(jp_geometry() && READ(0x13650)==1 && READ(0x56a34)==8 &&
               jp_published() && READ(0x476d8)==0x46201988)
#ifdef JP_OVERLAP
            {
                words[97][0]=high;
                jp_started=jp_samples[0]=jp_samples[1]=jp_cursor[0]=jp_cursor[1]=0;
                result=jp_sequence();
                if(result==JP_OK)return JP_OK;
            }
#else
                result=jp_collect(high);
#endif
        }
    }
    raw_lv_release();msleep(350);
    if(result!=JP_OK)return result;
    if(!jp_bank_idle() || !jp_guard_ok() || !jp_claimed || jp_frames[0].hash==jp_frames[1].hash ||
       jp_stride_hash(jp_input[0])!=jp_frames[0].hash ||
       jp_stride_hash(jp_input[1])!=jp_frames[1].hash)return JP_CHANGED;
    return JP_OK;
}
