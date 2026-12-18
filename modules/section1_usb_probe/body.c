#ifndef MENU_TEST
#define RAW4_DIAGNOSTIC
#include "sender.h"
#include "../../platform/5D4.133/include/platform/live_buffers.h"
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
static void toggle_raw(int value){set_config_var("raw.video.enabled",value);}
#endif
/* Sample Canon counters from the guard. No card I/O during the run. */
static uint32_t samples[1320][4];
static unsigned nsample,page_index;
static void sample_movie(void){
 struct movie_5d4_stats m;
 if(nsample<1320 && movie_5d4_read(&m)){
  uint32_t *r=samples[nsample++];
  r[0]=get_us_clock();r[1]=m.frames;r[2]=(uint32_t)m.bytes;r[3]=m.usage;
 }
}
static volatile unsigned phase,stop_now,guard_alive,started,stopped;
static unsigned attached,changed;
static volatile unsigned stop_key,deadline_limit;
/* Canon records a normal movie while the USB receiver owns the RAW queue.
 * Never start unless an independent deadline task has been created. */
static void deadline(void *unused){
 for(unsigned i=0;i<300&&!RECORDING_H264_STARTED&&!stop_now;i++)msleep(50);
 if(RECORDING_H264_STARTED){
  started=1;
  /* Early abort is common if the pool cannot be reserved. Canon ignores
   * START/STOP during startup. Wait for at least 1.5 s and unlocked UI.
   * Do not consider the delivery successful until recording actually ends. */
  for(unsigned i=0;i<1300&&RECORDING_H264_STARTED;i++){
   sample_movie();
   if(i>=30 && stop_now)break;
   if(i>=160 && (!active || (uint32_t)get_us_clock()-last >= 1500000u))break;
   msleep(50);
  }
  deadline_limit=!stop_now && RECORDING_H264_STARTED;
  for(unsigned i=0;i<200&&RECORDING_H264_STARTED;i++){
   if(safe_movie() && !(icu_uilock & 0xfffe) && !get_halfshutter_pressed()){
    if(RECORDING_H264_STARTED){
     fake_simple_button(0x1e);
     stop_key=1;
     stopped=1;
    }
    break;
   }
   msleep(50);
  }
  for(unsigned i=0;i<120&&RECORDING;i++)msleep(50);
  if(!RECORDING)stopped=2;
 }
 guard_alive=0;
}
static void cleanup(void){
 if(guard_alive || RECORDING || busy || active || watchdog)return;
 if(attached){
  if(raw4_deinit())return;
  attached=0;
 }
 cancel_pool();
 if(changed && !poisoned && free_recorder(0)){
  toggle_raw(1);
  if(free_recorder(1))changed=0;
 }
 if(!changed)phase=4;
}
void rawprobe_run(uint32_t out[4]){
 if(phase==4){
  out[0]=5;out[1]=nsample;out[2]=out[3]=0;
  if(page_index<nsample){
   for(int j=0;j<4;j++)out[j]=samples[page_index][j];
   page_index++;
  }
  return;
 }
 if(!phase){
  phase=1;
  if(!ready(1))goto reply;
  changed=1;
  toggle_raw(0);
  if(!ready(0)||raw4_init())goto reply;
  attached=1;
  if(!ready(0))goto reply;
  guard_alive=1;
  unsigned id=task_create("raw4_stop",0x19,0x1800,deadline,0);
  if(!id||(id&1)){guard_alive=0;goto reply;}
  phase=2;
  fake_simple_button(0x1e);
  for(int i=0;i<65&&!started&&guard_alive;i++)msleep(50);
 }else{
  if((phase==2 || phase==3) && started)stop_now=1;
  if(phase!=4)phase=3;
  cleanup();
 }
reply:
 out[0]=phase;out[1]=started|(stop_key<<1)|(guard_alive<<2)|((stopped==2)<<3);
 out[2]=attached|(changed<<1)|(poisoned<<2)|(active<<3)|(watchdog<<4);
 out[3]=RECORDING_H264_STARTED | (reason<<8)|(deadline_limit<<1);
}
