#ifndef MENU_TEST
#include "sender.h"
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
void rawprobe_run(uint32_t out[4]){
 void *p[9];
 unsigned n=0;
 out[0]=out[1]=out[2]=out[3]=0;
 while(n<9 && ready(1)){
  p[n]=fio_malloc(BYTES+128);
  if(!p[n]) break;
  unsigned half=!!((((uintptr_t)p[n]+127)&~(uintptr_t)63)&0x20000000);
  out[half]++;
  out[2]|=half<<n;
  n++;
  if(out[0]>=3 && out[1]>=3)break;
 }
 out[3]=n;
 while(n)fio_free(p[--n]);
}
