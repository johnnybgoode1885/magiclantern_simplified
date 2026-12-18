#ifndef MENU_TEST
#include "dryos.h"
#include "module.h"
#include "ptp.h"
#include "propvalues.h"
#include "mem.h"
#include "timer.h"
#include "raw.h"
extern int raw_lv_is_enabled(void);
extern uint32_t raw_5d4_write_ticks(void);
#define READ(a) (*(volatile uint32_t *)(uintptr_t)(a))
#include "menu.h"
#include "lens.h"
#include "ml-cbr.h"
#include "../rawusb/rawprobe.h"
#include "../usbplus/remote.h"
#include "config.h"
#include "fio-ml.h"
#include "gui-common.h"
#include "debug.h"
const uint32_t rawprobe_abi=RAWUSB_PROBE_ABI;
static int safe_movie(void){
 return lv && !lv_paused && is_movie_mode() && lv_movie_select==2 &&
        video_mode_resolution==3 && video_mode_fps==25 && !ml_shutdown_requested;
}
static int free_recorder(int enabled){
 struct remote_raw r={.action=REMOTE_STATUS};
 ml_notify_cbr(REMOTE_RAW_EVENT,&r);
 return r.accepted && r.enabled==(unsigned)enabled && !r.format && !r.pending && !r.busy;
}
static int ready(int enabled){
 uint64_t n=0;
 return !RECORDING && safe_movie() && !sensor_cleaning && !lens_info.job_state &&
  !get_halfshutter_pressed() && !gui_menu_shown() && !gui_state && !raw_lv_is_enabled() &&
  shamem_read(0xd0058010u)==0x0875180c && shamem_read(0xd0058c10u)==0x0875180c &&
  get_shooting_card()==get_card(CARD_B) && get_card_free_bytes(get_card(CARD_B),&n) &&
  n>8ull*1024*1024*1024 && free_recorder(enabled);
}
#endif
/* No job dispatch. Check that a complete packed source can be retained
 * after the request is released, independently of the moving preview. */
#define SIZE14 (7434u*2213u)
#define BAND (12068u*320u)
#define SOURCE 0x46201988u
#include "../ptp_5d4.h"
#define OP 0xa1ed
#define BASE 0x52340050u
#define OUTMAX (5u<<20)
#define SH 0x40d6c000u
#define U(a) ((volatile uint32_t *)(uintptr_t)(a))
static volatile uint32_t count,record,stamp,pm_end;
static uint32_t pm_start,awake,polls;
/* Byte i contains the low byte of the shared JpCore i gate mirror. */
static uint32_t gates[4];
static uint32_t gate_snapshot(void){
    uint32_t v=0;
    for(unsigned i=0;i<3;i++)
        v|=(READ(SH+0x75410+4*i)&255u)<<(8*i);
    return v;
}
static uint32_t pm_state(void){
    return READ(0x4880)==0xfef218d1 ? (READ(0x5a44)<<16)|(READ(0x4884)&65535) : ~0u;
}
static uint32_t phase,attached,stage,used,bytes,wait_us,elapsed,err;
static uint32_t B,input,output;
static void *allocation;
static void done(uint32_t unused,uint32_t rec){
    stamp=get_us_clock(); record=rec; pm_end=pm_state(); count++;
}
static int retained(void){
    return ready(1) && !READ(0xa054) && READ(0x9fe8)==SH &&
        READ(0x41ac14b8)==(SH&0x3fffffff) &&
        shamem_read(0xd0026410)==0x08a41d0a && shamem_read(0xd003724c)==32 &&
        shamem_read(0xd0026408)==(SOURCE&0x3fffffff) &&
        (uintptr_t)lv_raw_get_buffer()==SOURCE && lv_raw_get_width()==4248 &&
        lv_raw_get_height()==2214 && lv_raw_get_bits_per_pixel()==14 &&
        (READ(0xd0026408)|0x40000000)==SOURCE+SIZE14 && !READ(0xd0026400);
}
static int prepare(void){
    if(!retained())return 1;
    void *high[5];unsigned n=0;
    while(n<5){
        void *ptr=fio_malloc(0xc40000);
        if(!ptr)break;
        uint32_t start=((uintptr_t)ptr+4095)&~4095u;
        if(start>=0x40010000 && start<=0x7f3c0000){allocation=ptr;B=start;break;}
        high[n++]=ptr;
    }
    while(n)fio_free(high[--n]);
    if(!allocation)return 11;
    input=B+0x20000;
    output=B+0x420000;
    return 0;
}
static int lj_job_released(int started, int completed, uint32_t callbacks, uint32_t registered)
{
    return !registered && (started ? completed && callbacks == 1 : callbacks == 0);
}

static int lj_completion_record(uint32_t address)
{
    /* Canon allocates three aligned words. Accept both RAM banks and
     * their uncached aliases, excluding wrap and non-RAM addresses. */
    uint32_t physical = address & 0x3fffffffu;
    return !(address & 0x80000003u) && physical >= 0x1000 &&
           physical <= 0x40000000u - 3 * sizeof(uint32_t);
}

#include "job.h"
static uint32_t edge(void){
    uint32_t t=get_us_clock(),v=READ(SH+0x58c08);
    while((uint32_t)get_us_clock()-t<60000)
        if(READ(SH+0x58c08)!=v)return get_us_clock();
    return 0;
}
static unsigned dst,src,addr,post,changed,soi,front,tail;
static unsigned pinned, marker, endmarker, reported;
static int encode(void){
    if(!retained() || count || !used)return 5;
    volatile uint32_t *args=configure(B,input,output);
    volatile uint8_t *o=(void*)output;
    for(unsigned i=0;i<OUTMAX;i+=4096)*U(output+i)=0x5a5a0000;
    void (*set)(volatile uint32_t *,void (*)(uint32_t,uint32_t))=(void*)0xfe55e61f;
    void (*start)(void)=(void*)0xfe55e641;
    void (*stop)(void)=(void*)0xfe55e65b;
    uint32_t a=edge(),b=0;
    for(unsigned i=0;i<5;i++){
        msleep(10);
        b=edge();
        if(a && b && b-a>=37000 && b-a<=43000)break;
        a=b;
    }
    if(!a || !b || b-a<37000 || b-a>43000){wait_us=b-a;return 6;}
    if(!retained())return 12;
    msleep(10);
    b=edge();
    if(!b)return 13;
    uint32_t edge_addr=READ(SH+0x58c08);
    gates[0]=gate_snapshot();
    if(gates[0])return 14;
    *U(SH+0x371fc)=0;
    uint32_t t=get_us_clock();
    pinned=1;
    set(args,done);
    while(READ(SH+0x371fc)!=32 && (uint32_t)get_us_clock()-t<12000){}
    wait_us=(uint32_t)get_us_clock()-t;
    unsigned started=0,complete=0,size=0;
    if(READ(SH+0x371fc)!=32)msleep(100);
    /* A valid packer mirror may precede channel assignment. Recheck the
       destination at the actual launch phase, without crossing LV events. */
    while((uint32_t)get_us_clock()-b<4000){}
    while((uint32_t)get_us_clock()-b<7500 &&
          (gate_snapshot()!=0x30000 || READ(SH+0x58608)!=(output&0x3fffffff))){}
    dst=READ(SH+0x58608);
    src=READ(SH+0x58d08);
    addr=READ(B+0xc00);
    if(dst==(output&0x3fffffff) && src==(input&0x3fffffff)+112 &&
       addr==dst && READ(SH+0x371fc)==32 && READ(0xa054)==(uint32_t)done && !count){
        uint32_t e=b;
        if(e){

            phase=(uint32_t)get_us_clock()-e;
            if(phase<=8500 && safe_movie() && !RECORDING && !count){
                gates[1]=gate_snapshot();
                if(gates[1]!=0x30000 || READ(SH+0x58608)!=dst ||
                   READ(SH+0x58d08)!=src || READ(SH+0x58c08)!=edge_addr)goto release;
                pm_start=pm_state();
                started=1;
                t=get_us_clock();
                start();
                if(awake){
                    while(!count && (uint32_t)get_us_clock()-t<21000)polls++;
                }
                while(!count && (uint32_t)get_us_clock()-t<180000)msleep(10);
                if(count==1 && lj_completion_record(record)){
                    elapsed=stamp-t;
                    size=READ(record|0x40000000);
                    err=READ((record|0x40000000)+4);
                    complete=1;
                }
            }
        }
    }
release:
    gates[2]=gate_snapshot();
    post=READ(output);
    stop();
    if(!lj_job_released(started,complete,count,READ(0xa054)))return 7;
    for(unsigned i=0;i<5 && gate_snapshot();i++)msleep(10);
    gates[3]=gate_snapshot();
    pinned=0;
    if(!started)return 8;
    for(unsigned i=0;i<OUTMAX;i+=4096){
        uint32_t v=READ(output+i);
        if(v!=0x5a5a0000){if(!changed)front=i;tail=i;changed++;}
        if((v&0xffff)==0xd8ff)soi=i+1;
    }
    reported=size;
    marker=READ(output);
    if(size>=4 && size<=OUTMAX)endmarker=(o[size-2]<<8)|o[size-1];
    if(err || size<4096 || size>OUTMAX || o[0]!=255 || o[1]!=216 ||
       o[size-2]!=255 || o[size-1]!=217)return 9;
    bytes=size;
    return 0;
}
static int stream(void *unused,struct ptp_context *ctx,uint32_t op,
 uint32_t session,uint32_t trans,uint32_t page,uint32_t a,uint32_t b,uint32_t c,uint32_t d){
 if(!ctx||!ctx->send_resp)return 1;
 struct ptp_msg r={.id=PTP_RC_GeneralError,.session=session,.transaction=trans};
 if(session && allocation && page==BASE && stage==1 && !used &&
    (a==0 || a==540 || a==1080 || a==1616) && retained()){
    const void *start=(const void*)(SOURCE+(26+a)*7434);
    memcpy((void*)input,start,BAND);
    if(!memcmp((void*)input,start,BAND) && retained())used=3;
 }
 uint32_t n=page==BASE && stage==1 && used==3?BAND:page==BASE+1 && stage==9?bytes:0;
 if(session && page==BASE+2 && stage==1 && used==1 && a==0x44434931 && b<=1){
    awake=b;
    used=2;r.id=PTP_RC_OK;
 }
 if(session && allocation && n && !pinned && ctx->send_data &&
    !ctx->send_data(ctx->handle,(void*)(page==BASE?input:output),n,n,0,0,0)){
    if(page==BASE)used=1;
    r.param[0]=n;r.param_count=1;r.id=PTP_RC_OK;
 }
 return ctx->send_resp(ctx->handle,&r);
}
static unsigned status;
void rawprobe_run(uint32_t out[4]){
 canon_ptp_handler h=NULL;
 if(!stage){
    stage=1;
    status=prepare();
    if(!status){
        if(is_camera("5D4","1.3.3") && ptp_5d4_find_operation(OP,&h)==25 &&
           !ptp_5d4_add_operation(OP,stream,0))attached=1;
        else status=10;
    }
 }else if(stage==1 && attached && used==2){
    stage=2;status=encode();
 }else if(stage==2){
    stage=3;
    out[0]=phase;out[1]=count;out[2]=err;out[3]=pinned;
    return;
 }else if(stage==3){
    stage=5;
    out[0]=reported;out[1]=marker;out[2]=endmarker;out[3]=B;
    return;
 }else if(stage==5){
    stage=6;
    out[0]=dst;out[1]=src;out[2]=addr;out[3]=post;
    return;
 }else if(stage==6){
    stage=7;
    out[0]=changed;out[1]=soi;out[2]=front;out[3]=tail;
    return;
 }else if(stage==7){
    stage=8;
    for(unsigned i=0;i<4;i++)out[i]=gates[i];
    return;
 }else if(stage==8){
    stage=9;
    out[0]=pm_start;out[1]=pm_end;out[2]=awake;out[3]=polls;
    return;
 }else{
    if(attached && !ptp_5d4_find_operation(OP,&h) && h==stream &&
       !ptp_5d4_remove_operation(OP,0))attached=0;
    if(!attached && !pinned && allocation){fio_free(allocation);allocation=NULL;}
    stage=4;
    out[0]=attached;out[1]=pinned;out[2]=!!allocation;out[3]=READ(0xa054);
    return;
 }
 out[0]=status;out[1]=bytes;out[2]=wait_us;out[3]=elapsed;
}
