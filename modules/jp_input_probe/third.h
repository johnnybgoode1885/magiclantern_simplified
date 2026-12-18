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
static unsigned bottom_addr,bottom_size;
#define OP 0xa1ed
#define DCI_ROW 1280
#define INPUT (0x46201988u+(28+DCI_ROW)*7434u)
static int parked(void){
    return lv && !RECORDING_STATE && !raw_lv_is_enabled() &&
      (uintptr_t)lv_raw_get_buffer()==0x46201988u && lv_raw_get_width()==4248 &&
      lv_raw_get_bits_per_pixel()==14 && !READ(0xd0026400) &&
      (READ(0xd0026408)|0x40000000)==0x46201988u+7434u*2213;
}
static int stream(void *unused,struct ptp_context *ctx,uint32_t op,
 uint32_t session,uint32_t trans,uint32_t key,uint32_t a,uint32_t b,uint32_t c,uint32_t d){
 if(!ctx||!ctx->send_resp)return 1;
 struct ptp_msg r={.id=PTP_RC_GeneralError,.session=session,.transaction=trans};
 unsigned n=key==0x52340050?7434*1280:key==0x52340051?size:
            key==0x52340052?7434*880:key==0x52340053?bottom_size:0;
 unsigned address=key==0x52340050?INPUT-1280*7434:key==0x52340051?output_addr:
                  key==0x52340052?INPUT:bottom_addr;
 if(session && allocation && n && size && !pinned && ctx->send_data && parked() &&
    !ctx->send_data(ctx->handle,(void*)address,n,n,0,0,0)){
    r.param[0]=n;r.param_count=1;r.id=PTP_RC_OK;
 }
 return ctx->send_resp(ctx->handle,&r);
}
static void cleanup(void){
    canon_ptp_handler h=NULL;
    if(attached && !ptp_5d4_find_operation(OP,&h) && h==stream && !ptp_5d4_remove_operation(OP,0))attached=0;
    if(!attached&&!pinned&&allocation){fio_free(allocation);allocation=NULL;}
    if(!attached&&!pinned&&second){fio_free(second);second=NULL;}
    words[49][0]=attached;words[49][1]=pinned;words[49][2]=!!allocation||!!second;
}
