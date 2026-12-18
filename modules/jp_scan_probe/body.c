#ifndef MENU_TEST
#include "dryos.h"
#include "module.h"
#include "ptp.h"
#include "propvalues.h"
#include "mem.h"
#include "timer.h"
#include "raw.h"
extern int raw_lv_is_enabled(void);
extern void PauseLiveView(void);
extern int ResumeLiveView(void);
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
#define N 512
static unsigned rows[N][4],page;
static int geometry(void){
 return safe_movie()&&!RECORDING&&raw_lv_is_enabled()&&
    shamem_read(0xd0026408)==0x06201988 && shamem_read(0xd0026410)==0x08a41d0a &&
    shamem_read(0xd003724c)==32;
}
static void survey(void){
 unsigned start=get_us_clock(),last=start;
 for(unsigned i=0;i<N;i++){
    unsigned t=get_us_clock();
    while(i && t-last<800)t=get_us_clock();
    if(!geometry()||t-start>650000)return;
    unsigned *r=rows[i];
    r[0]=t-start+1;
    r[1]=READ(0xd0026408);
    r[1]=READ(0x18c30);r[2]=READ(0x56a34);r[3]=READ(0x476d8);
    last=t;
 }
}
void rawprobe_run(uint32_t out[4]){
 if(!page&&ready(1)){
    raw_lv_request();
    msleep(350);
    if(safe_movie()&&!RECORDING&&raw_lv_is_enabled()&&
       (geometry()||(shamem_read(0xd0026410)==0x03751270&&shamem_read(0xd003724c)==0x120))){
        PauseLiveView();msleep(500);
        if(lv_paused&&ResumeLiveView()){msleep(1500);if(geometry())survey();}
    }
    raw_lv_release();msleep(350);
 }
 if(page<N){
    for(unsigned j=0;j<4;j++)out[j]=rows[page][j];
    page++;
 }
}
