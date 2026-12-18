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
static unsigned unpack(unsigned n){call("lv_unpack_raw",n);return READ(0xed20);}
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
/* Compare only RAM shadows. Constant addresses cannot establish ownership. */
static uint32_t rows[4][4];
static unsigned cursor;
static void sample(uint32_t *out)
{
    const unsigned ports[]={0xd0026408,0xd0058608,0xd0058d08,0xd0030108};
    unsigned prev[4]={0};
    out[0]=shamem_read(0xd0026410);
    out[1]=shamem_read(0xd003724c);
    for(unsigned i=0;i<32;i++){
        if(!safe_movie() || RECORDING){out[3]=1;return;}
        if(shamem_read(0xd0026410)!=out[0] || shamem_read(0xd003724c)!=out[1])
            out[3]|=2;
        for(unsigned j=0;j<4;j++){
            unsigned v=shamem_read(ports[j]);
            if(i && v!=prev[j])out[2]+=1u<<(8*j);
            prev[j]=v;
        }
        msleep(10);
    }
}
void rawprobe_run(uint32_t out[4])
{
    if(cursor==0){
        if(!ready(1)){out[3]=4;cursor=4;return;}
        sample(rows[0]);
        if(rows[0][3] || !ready(1)){out[3]=8;cursor=4;return;}
        raw_lv_request();
        if(unpack(1)!=1){unpack(0);raw_lv_release();out[3]=64;cursor=4;return;}
        msleep(350);
        /* Canon latches the capture dimensions on LV initialization.
         * Re-arm once for a parked packed frame too. */
        if (((rows[0][0]==0x03751270 && rows[0][1]==0x120 &&
            shamem_read(0xd0026410)==0x03751270) ||
            (rows[0][0]==0x08a41d0a && rows[0][1]==32 &&
             shamem_read(0xd0026410)==0x08a41d0a && shamem_read(0xd003724c)==32)) && safe_movie() &&
            !RECORDING && raw_lv_is_enabled()) {
            PauseLiveView();
            msleep(500);
            if(!lv_paused || !ResumeLiveView()){
        unpack(0);
                raw_lv_release();
                out[3]=32;cursor=4;return;
            }
            msleep(1500);
        }
        sample(rows[1]);
        rows[3][0]=unpack(1);rows[3][1]=shamem_read(0xd0026408);rows[3][2]=shamem_read(0xd0026414);
        /* An unchanged pointer can hold fresh samples. Reuse rawusb's
         * 48-word witness in this same balanced request. */
        if(!rows[1][3] && rows[1][0]==0x08a41d0a && rows[1][1]==0x20 &&
           safe_movie() && !RECORDING && raw_lv_is_enabled())
            rawprobe_measure(rows[3]);
        unpack(0);
        raw_lv_release();
        msleep(350);
        sample(rows[2]);
        if(unpack(0))rows[2][3]|=128;
    }
    if(cursor>=4){out[3]=16;return;}
    for(unsigned i=0;i<4;i++)out[i]=rows[cursor][i];
    cursor++;
}
