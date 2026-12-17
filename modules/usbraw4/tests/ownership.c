#include <stdint.h>
#include <stddef.h>
#include <assert.h>
#include <stdio.h>
#define RAW4_TEST
#define PTP_RC_OK 0x2001
#define PTP_RC_GeneralError 0x2002
#define UNCACHEABLE(x) (x)
struct ptp_msg { unsigned id, session, transaction, param_count, param[5]; };
struct ptp_context {
    int handle;
    int (*send_resp)(int,struct ptp_msg *);
    int (*send_data)(int,void *,unsigned,unsigned,int,int,int);
};
static uint32_t slot, queued[2], delivered[2];
static int remaining, draining;
static unsigned clock_us=0xffff0000, allocs, frees, added, part, fail, held, released, pin, ends;
static int lv=1, RECORDING_H264_STARTED=1, RECORDING_CUSTOM, video_mode_resolution=3,
           video_mode_fps=25, available, reject=-1, task_ok=2, one_half;
static unsigned cli(void){ return 0; }
static void sei(unsigned x){}
static int raw_lv_is_enabled(void){return 0;}
static unsigned get_us_clock(void){return clock_us;}
static void msleep(int ms){ clock_us += ms*1000; }
static void *fio_malloc(unsigned n){
    unsigned j=allocs++;
    return (void *)(uintptr_t)(0x41000000u + (j%12)*0x01000000u +
                               (!one_half && (j&1) ? 0x20000000u : 0));
}
static void fio_free(void *p){assert(!held || (uintptr_t)p+64!=slot); frees++;}
static int raw_5d4_rec_start(void){added=0;return 1;}
static int raw_5d4_rec_add_buffer(uint32_t a){if ((int)added==reject)return 0;added++;return 1;}

static int raw_5d4_rec_pop(uint32_t *a,uint32_t *t){
    if(remaining){
        int k=--remaining;
        *a=queued[k]; *t=k?20000u:0xffffb1c0u;
        return k;
    }
    if(!available)return -1;
    assert(!held); available=0; held=1; *a=slot; *t=clock_us; return 0;
}
static void raw_5d4_rec_release(int i){if(draining){delivered[draining-1]=i;return;} assert(held && !i); held=0; released++;}
static void raw_5d4_rec_stop_capture(void){}
static uint64_t raw_5d4_rec_finish(uint32_t *n){*n=added; ends++; return pin;}
static void raw_5d4_rec_get_stats(uint32_t *s){s[1]=released;}
static void raw_5d4_rec_reset(void){}
static int task_create(const char *s,int p,int n,void *fn,void *arg){return task_ok;}
#include "../usbraw4.c"
static int reply(int h,struct ptp_msg *r){
    if(draining && r->param_count==5)assert(r->param[2]==(unsigned)draining-1);
    return r->id == PTP_RC_OK;
}
static int sendpart(int h,void *p,unsigned len,unsigned total,int a,int b,int c){
    assert(busy && (held || draining) && !acquire());
    assert((uintptr_t)p==slot+part*PART);
    assert(total==(part ? 0 : BYTES));
    assert(len==(part==3 ? BYTES-3*PART : PART));
    msleep(9);
    return ++part==fail;
}
static int call(unsigned page,int session){
    struct ptp_context ctx={0,reply,sendpart};
    return raw4(NULL,&ctx,OP_RAW4,session,7,page,0,0,0,0);
}
int main(void){
    assert(call(HELLO,1));
    video_mode_fps=24; assert(!call(START,1) && !allocs);video_mode_fps=25;
    one_half=1; assert(!call(START,1) && allocs==frees); one_half=0;
    reject=2;assert(!call(START,1) && allocs==frees && ends==1);reject=-1;
    task_ok=1;assert(!call(START,1) && allocs==frees);task_ok=2;
    assert(call(START,1) && !call(START,1) && !call(NEXT,2) && !call(STOP,2));
    available=1;slot=frames[0];
    assert(call(NEXT,1) && part==4 && released==1);
    assert(call(STOP,1) && allocs==frees);monitor(NULL);
    assert(call(START,1)); monitor(NULL);assert(!active && allocs==frees);
    assert(call(START,1) && !call(NEXT,1) && allocs==frees);monitor(NULL);
    assert(call(START,1)); RECORDING_H264_STARTED=0; monitor(NULL);
    assert(!active && allocs==frees);RECORDING_H264_STARTED=1;
    assert(call(START,1));
    RECORDING_H264_STARTED=0;
    queued[0]=frames[0];queued[1]=frames[1];remaining=2;
    unsigned before=ends;
    for(draining=1;draining<=2;draining++){
        part=0;slot=queued[draining-1];
        assert(call(NEXT,1) && delivered[draining-1]==(unsigned)draining-1 && part==4);
        assert(ends==before+1 && allocs==frees+count);
    }
    draining=0;
    assert(call(STOP,1) && allocs==frees && ends==before+1);
    monitor(NULL);RECORDING_H264_STARTED=1;
    assert(call(START,1)); available=1; slot=frames[0];part=0;fail=2;pin=4;
    assert(!call(NEXT,1) && poisoned && !active && held && released==1);
    assert(allocs==frees+2 && !call(START,1));
    puts("ownership tests passed");
}
