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
#define BAND (7434u*544u)
#define SOURCE 0x46201988u
static uint32_t data[5][4];
static unsigned page;
static void survey(void){
    uint32_t *s=data[0], *b=data[1], *r=data[2], *j=data[4];
    if(!ready(1)){s[3]=1;return;}
    s[0]=shamem_read(0xd0026410);
    s[1]=shamem_read(0xd003724c);
    s[2]=shamem_read(0xd0026408);
    b[0]=(uintptr_t)lv_raw_get_buffer();
    b[1]=READ(0xd0026408);
    b[2]=READ(0xd0026400);
    b[3]=READ(0xa054);
    j[0]=READ(0x9fe8);j[1]=READ(0x41ac14b8);
    j[2]=lv_raw_get_width();j[3]=lv_raw_get_height();
    if(s[0]!=0x08a41d0a || s[1]!=32 || (s[2]|0x40000000)!=SOURCE ||
       b[0]!=SOURCE || b[3] || j[2]!=4248 || j[3]!=2214 ||
       lv_raw_get_bits_per_pixel()!=14){s[3]=2;return;}
    uint32_t last=0,edge=shamem_read(0xd0058c08);
    for(unsigned i=0;i<64;i++){
        if(!safe_movie() || RECORDING || READ(0xa054) ||
           shamem_read(0xd0026410)!=s[0] || shamem_read(0xd0026408)!=s[2]){
            s[3]=3;return;
        }
        uint32_t h=0, pos=READ(0xd0026408),state=READ(0xd0026400);
        uint32_t e=shamem_read(0xd0058c08);
        if(e!=edge){r[3]++;edge=e;}
        if((state&8) || pos!=b[1])r[2]++;
        if(rawprobe_fingerprint(SOURCE,4248,2214,14,s[2],s[0],state,
                                 raw_5d4_write_completions(),&h)){
            if(r[0] && h!=last)r[1]++;
            last=h;r[0]++;
        }
        msleep(10);
    }
    if(r[0]<60 || r[1] || r[2] || r[3]<10 ||
       (b[1]|0x40000000)!=SOURCE+SIZE14){s[3]=4;return;}
}
static void copy_band(void){
    uint32_t *q=data[3], *s=data[0];
    if(s[3] || !ready(1) || READ(0xa054) || (READ(0xd0026400)&8) ||
       READ(0xd0026408)!=data[1][1] || shamem_read(0xd0026410)!=s[0] ||
       shamem_read(0xd0026408)!=s[2]){q[3]=6;return;}
    void *copy=fio_malloc(BAND+64);
    if(!copy){q[3]=5;return;}
    uint32_t t=get_us_clock();
    memcpy(copy,(void*)(SOURCE+26*7434),BAND);
    q[0]=(uint32_t)get_us_clock()-t;
    q[1]=memcmp(copy,(void*)(SOURCE+26*7434),BAND)==0;
    q[2]=READ(0xd0026408);
    q[3]=READ(0xd0026400);
    fio_free(copy);
}
void rawprobe_run(uint32_t out[4]){
    if(!page)survey();
    if(page==3)copy_band();
    if(page>=5){out[3]=99;return;}
    for(unsigned i=0;i<4;i++)out[i]=data[page][i];
    page++;
}
