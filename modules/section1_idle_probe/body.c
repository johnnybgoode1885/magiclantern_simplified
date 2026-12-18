#ifndef MENU_TEST
#include "dryos.h"
#include "module.h"
#include "ptp.h"
#include "propvalues.h"
#include "mem.h"
#include "timer.h"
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
#define BYTES (6156u*2166)
#define PART (4u*1024*1024)
#define MASK 0xfffffu
static const uint32_t bank[2]={0x43b50000,0x761a8000};
static unsigned previous,frames,timestamp,tick_prev,prev_slot,reason;
static unsigned witness(uint32_t addr){
 unsigned h=0x54414b45;
 for(unsigned i=0;i<64;i++){
  unsigned off=(i*(BYTES/64))&~3u;
  h=(h*33)^READ(addr+off);
 }
 return (h*33)^READ(addr+BYTES-4);
}
static int idle_ok(void){
 return safe_movie() && !RECORDING && !raw_lv_is_enabled() && !gui_state &&
  shamem_read(0xd0058010u)==0x0875180c && shamem_read(0xd0058c10u)==0x0875180c;
}
static int send_idle(struct ptp_context *ctx,struct ptp_msg *r){
 uint32_t begin=get_us_clock();
 reason=1;
 while((uint32_t)get_us_clock()-begin<100000u && idle_ok()){
  unsigned seq=raw_5d4_write_completions(),tick=raw_5d4_write_ticks();
  uint32_t age=(GET_DIGIC_TIMER()-tick)&MASK;
  /* A request can arrive late while channel 22 is still parked at
   * its exact endpoint. Preserve the fixed deadline for the entire read.
   * Report each distinct missed-window cause instead of guessing. */
  if(frames && seq!=previous && seq-previous!=1){reason=2;return 0;}
  if(frames && seq!=previous && age>11000){reason=5;return 0;}
  if(seq==previous || age>11000){
   if(age<27000 && age>7000)msleep(10);
   continue;
  }
  uint32_t end=READ(0xd0058008)|0x40000000u;
  unsigned slot=end==bank[1]+BYTES;
  if(end!=bank[slot]+BYTES || (READ(0xd0058000)&8))continue;
  if(raw_5d4_write_completions()!=seq || raw_5d4_write_ticks()!=tick)continue;
  unsigned step=(tick-tick_prev)&MASK;
  if(frames && slot==prev_slot){reason=6;return 0;}
  if(frames && (step<35000 || step>45000)){reason=7;return 0;}
  uint32_t addr=bank[slot],h=witness(addr),t=get_us_clock();
  if(raw_5d4_write_completions()!=seq || !idle_ok())return 0;
  for(unsigned off=0;off<BYTES;off+=PART){
   unsigned len=BYTES-off<PART?BYTES-off:PART;
   if(ctx->send_data(ctx->handle,(void *)(uintptr_t)(addr+off),len,off?0:BYTES,0,0,0)){
    reason=3;return 0;
   }
  }
  unsigned elapsed=(uint32_t)get_us_clock()-t;
  if(!idle_ok() || raw_5d4_write_completions()-seq>1){reason=8;return 0;}
  if(witness(addr)!=h){reason=4;return 0;}
  if(age+elapsed>=49000){reason=9;return 0;}
  timestamp=frames?timestamp+step:tick;
  previous=seq;tick_prev=tick;prev_slot=slot;
  r->param[0]=frames++;r->param[1]=timestamp;r->param[2]=slot;
  r->param[3]=h;r->param[4]=elapsed;r->param_count=5;
  reason=0;return 1;
 }
 return 0;
}
#ifndef MENU_TEST
#include "module.h"
#include "ptp.h"
#include "../ptp_5d4.h"
#define OP 0xa1ed
#define HELLO 0x52340030u
static unsigned attached,used,owner;
static int idle_handler(void *ignored,struct ptp_context *ctx,uint32_t op,
 uint32_t session,uint32_t trans,uint32_t page,uint32_t a,uint32_t b,uint32_t c,uint32_t d){
 if(!ctx||!ctx->send_resp)return 1;
 struct ptp_msg r={.id=PTP_RC_GeneralError,.session=session,.transaction=trans};
 if(page==HELLO){
  r.param[0]=HELLO;r.param[1]=BYTES;r.param[2]=idle_ok();r.param[3]=!!owner;
  r.param_count=5;r.id=PTP_RC_OK;
 }else if(page==HELLO+1 && !owner && !frames && session && ready(1)){
  previous=raw_5d4_write_completions();owner=session;
  r.param[0]=2;r.param_count=1;r.id=PTP_RC_OK;
 }else if(owner && owner==session && page==HELLO+2 && ctx->send_data && frames<1500 && send_idle(ctx,&r)){
  r.id=PTP_RC_OK;
 }else if(owner && owner==session && page==HELLO+3){
  owner=0;r.param[0]=frames;r.param[1]=frames;r.param[4]=reason;r.param_count=5;r.id=PTP_RC_OK;
 }
 return ctx->send_resp(ctx->handle,&r);
}
void rawprobe_run(uint32_t out[4]){
 canon_ptp_handler h=NULL;
 if(!used){
  used=1;
  if(ready(1) && is_camera("5D4","1.3.3") && ptp_5d4_find_operation(OP,&h)==25 &&
     !ptp_5d4_add_operation(OP,idle_handler,0))attached=1;
 }else if(attached && !ptp_5d4_find_operation(OP,&h) && h==idle_handler &&
          !ptp_5d4_remove_operation(OP,0))attached=0;
 out[0]=attached;out[1]=frames;out[2]=reason;out[3]=RECORDING;
}
#endif
