#ifndef MENU_TEST
#include "dryos.h"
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
static uint32_t rows[100][4],cursor,n;
void rawprobe_run(uint32_t out[4]){
 if(!n && ready(1)){
  for(unsigned i=0;i<100 && !RECORDING;i++){
   uint32_t before=raw_5d4_write_completions();
   uint32_t tick=raw_5d4_write_ticks();
   uint32_t t=GET_DIGIC_TIMER();
   uint32_t state=READ(0xd0058000);
   uint32_t ptr=READ(0xd0058008)&0x3fffffff;
   if(before==raw_5d4_write_completions()){
    rows[n][0]=before;
    rows[n][1]=tick;
    rows[n][2]=(t-tick)&0xfffff;
    rows[n++][3]=ptr|((state&8)?0x80000000u:0);
   }
   msleep(10);
  }
 }
 if(cursor<n){
  for(unsigned j=0;j<4;j++)out[j]=rows[cursor][j];
  cursor++;
 }else{out[0]=out[1]=out[2]=out[3]=0;}
}
