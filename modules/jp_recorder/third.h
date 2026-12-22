#include "../rawusb/rawprobe.h"
#include "module.h"
#include "ptp.h"
#include "timer.h"
#include "raw.h"
#include "../ptp_5d4.h"
extern int raw_lv_is_enabled(void);
#include "mem.h"
#include "fio-ml.h"
#define U(a) ((volatile uint32_t *)(uintptr_t)(a))
#define OUTMAX (16u<<20)
#include "job.h"
static volatile unsigned count,rec,stamp;
static unsigned feed;
static unsigned size,output_addr,attached,pinned;
static void *allocation,*second;
static void *extra0,*extra2;
static unsigned previous[4];
static unsigned bottom_addr,bottom_size;
#define OP 0xa1ed
#define DCI_ROW 1440
#define INPUT (UPPER_DATA-112u+DCI_ROW*7434u)
#define LOWER_DMA ((INPUT+112u)&0x3fffffffu)
#ifdef JP_RECORDER
#include "../raw_video/mlv_lite/jp_source.h"
static int publish_pair(void){return 1;}
#else
static int publish_pair(void);
#endif
#ifndef JP_RECORDER
static int parked(void){
    return lv && !RECORDING_STATE && !raw_lv_is_enabled() &&
      (uintptr_t)lv_raw_get_buffer()==0x46201988u && lv_raw_get_width()==4248 &&
      lv_raw_get_bits_per_pixel()==14 && !READ(0xd0026400) &&
      (READ(0xd0026408)|0x40000000)==0x46201988u+7434u*2213;
}
#endif
#ifdef JP_QUEUE
static int jp_send_buffer(struct ptp_context *ctx, unsigned address, unsigned size)
{
    if (jp_send_uncertain) return 0;
    if (ctx->send_data(ctx->handle, (void *)(uintptr_t)address, size, size, 0, 0, 0)) {
        jp_send_uncertain = 1;
#ifdef JP_ROLL
        jr.io_error = JP_RELEASE;
#endif
        return 0;
    }
    return 1;
}
#endif
static int stream(void *unused,struct ptp_context *ctx,uint32_t op,
 uint32_t session,uint32_t trans,uint32_t key,uint32_t a,uint32_t b,uint32_t c,uint32_t d){
 if(!ctx||!ctx->send_resp)return 1;
 struct ptp_msg r={.id=PTP_RC_GeneralError,.session=session,.transaction=trans};
#ifdef JP_ROLL
 /* Direct mode exports only fully observed, unrecycled writer grants.
  * The PTP task is serialized. Hold the lease through Canon completion. */
 if(jr.direct){
    if(session && ctx->send_data && key==0x52340202u && a==jp_sent &&
       a<jp_ready_count && !jr.io_error && b<=0x3fffffffu &&
       (a ? (b==jp_goal || !b) : b>=6)){
        __asm__ volatile("":::"memory");
        unsigned slot=a%6,ptr=jp_input[slot],hash=jp_seq[slot][2];
        if(!a)jp_goal=b;
        if(!b)jp_stop=1;
        if(!jp_safe(slot) || jp_stride_hash(ptr)!=hash){
            jr.io_error=JP_GUARD;
        }else{
            unsigned start=get_us_clock();
            int sent=jp_send_buffer(ctx,ptr,JP_BYTES);
            unsigned elapsed=get_us_clock()-start;
            if(!sent || !jp_safe(slot) || jp_stride_hash(ptr)!=hash){
                jr.io_error=sent?JP_CHANGED:JP_RELEASE;
            }else{
                r.param[0]=JP_BYTES;r.param[1]=a;r.param[2]=jp_seq[slot][0];
                r.param[3]=hash;r.param[4]=elapsed;
                r.param_count=5;r.id=PTP_RC_OK;
                __asm__ volatile("":::"memory");
                jp_sent=a+1;
            }
        }
    }
 }else
 /* The first strip sets the run length. Zero on a later strip requests
  * graceful stop after the last already armed pass. */
 if(session && ctx->send_data && key==0x52340200u && a==jp_sent &&
    a/2<jp_ready_count && b<=0x3fffffffu && (a || b>=6)){
    unsigned i=a/2,part=a&1;
    __asm__ volatile("":::"memory");
    unsigned n=jp_out[i%6][2+part],address=jp_out[i%6][part];
    if(!a)jp_goal=b;
    if(!b)jp_stop=1;
    if(n && jp_send_buffer(ctx,address,n)){
        r.param[0]=n;r.param[1]=a;
        for(unsigned j=0;j<3;j++)r.param[2+j]=jr.metadata[i%2][part*3+j];
        r.param_count=5;r.id=PTP_RC_OK;
        __asm__ volatile("":::"memory");
        jp_sent=a+1;
    }
 }else if(session && ctx->send_data && key==0x52340201u &&
          a<jr.tail && jr.tail-a<=6 && jp_sent==2*jr.tail &&
          !raw_lv_is_enabled() && jp_safe(a%6) &&
          jp_stride_hash(jp_input[a%6])==jp_seq[a%6][2]){
    if(jp_send_buffer(ctx,jp_input[a%6],JP_BYTES)){
        r.param[0]=JP_BYTES;r.param[1]=a;r.param_count=2;r.id=PTP_RC_OK;
    }
 }
#elif defined(JP_QUEUE)
 unsigned k=key-0x52340100u;
 unsigned n=0,address=0;
 if(k<12 && k==jp_sent && k/2<jp_ready_count){
    __asm__ volatile("":::"memory");
    address=jp_out[k/2][k&1];n=jp_out[k/2][2+(k&1)];
 }else if(k>=12 && k<18 && jp_sent==12 && jp_verified && !pinned && size && parked()){
    address=jp_input[k-12];n=JP_BYTES;
 }
 if(session && n && ctx->send_data &&
    jp_send_buffer(ctx,address,n)){
    if(k<12)jp_sent=k+1;
    r.param[0]=n;r.param_count=1;r.id=PTP_RC_OK;
 }
#else
 unsigned n=key==0x52340050?7434*1440:key==0x52340051?size:
            key==0x52340052?7434*720:key==0x52340053?bottom_size:0;
 unsigned address=key==0x52340050?INPUT-1440*7434:key==0x52340051?output_addr:
                  key==0x52340052?INPUT:bottom_addr;
 if(key==0x52340054||key==0x52340055){address=previous[key&1];n=previous[2+(key&1)];}
#ifdef JP_LIVE
 if(key==0x52340050||key==0x52340052)n=0;
#elif defined(JP_RECORDER)
 if(key==0x52340056||key==0x52340057){
    address=jp_input[key&1];n=JP_BYTES;
 }
#endif
#ifdef JP_OVERLAP
 if(key==0x52340050 || key==0x52340052 || (key==0x52340057 && !words[103][2]))n=0;
#endif
 if(session && allocation && n && size && !pinned && ctx->send_data && parked() &&
    !ctx->send_data(ctx->handle,(void*)address,n,n,0,0,0)){
    r.param[0]=n;r.param_count=1;r.id=PTP_RC_OK;
 }
#endif
 return ctx->send_resp(ctx->handle,&r);
}
static void cleanup(void){
    canon_ptp_handler h=NULL;
    if(attached && !ptp_5d4_find_operation(OP,&h) && h==stream && !ptp_5d4_remove_operation(OP,0))attached=0;
    if(!attached&&!pinned&&allocation){fio_free(allocation);allocation=NULL;}
    if(!attached&&!pinned&&second){fio_free(second);second=NULL;}
    if(!attached&&!pinned&&extra0){fio_free(extra0);extra0=NULL;}
    if(!attached&&!pinned&&extra2){fio_free(extra2);extra2=NULL;}
    words[49][0]=attached;words[49][1]=pinned;words[49][2]=!!allocation||!!second||!!extra0||!!extra2;
}
#ifndef JP_RECORDER
static int publish_pair(void){
    canon_ptp_handler h=NULL;
    attached=ptp_5d4_find_operation(OP,&h)==25&&!ptp_5d4_add_operation(OP,stream,0);
    return attached;
}
#endif
