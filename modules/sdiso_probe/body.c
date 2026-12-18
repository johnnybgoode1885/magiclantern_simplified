#ifndef MENU_TEST
#include "dryos.h"
#include "propvalues.h"
#include "menu.h"
#include "debug.h"
#include "tasks.h"
#include "lens.h"
#include "mem.h"
#include "ml-cbr.h"
#include "../rawusb/rawprobe.h"
#include "../usbplus/remote.h"
#include "config.h"
#include "fio-ml.h"
#include "gui-common.h"
#include "bmp.h"
extern int display_is_on(void);
extern void NotifyBoxHide(void);
const uint32_t rawprobe_abi=RAWUSB_PROBE_ABI;
static int ready(void){
    uint64_t n=0;
    return !RECORDING && lv && !lv_paused && !sensor_cleaning && !ml_shutdown_requested &&
        !lens_info.job_state && !get_halfshutter_pressed() && is_movie_mode() &&
        lv_movie_select==2 && !gui_menu_shown() && !gui_state && !video_mode_resolution &&
        video_mode_fps==25 && shamem_read(0xd0026410u)==0x04f00f5e &&
        get_shooting_card()==get_card(CARD_B) && get_card_free_bytes(get_card(CARD_B),&n) && n>8ull*1024*1024*1024;
}
static struct remote_raw status(void){
    struct remote_raw r={.action=REMOTE_STATUS};
    ml_notify_cbr(REMOTE_RAW_EVENT,&r);
    return r;
}
#endif
#include "plan.h"
#ifndef WRITE_POLICY
#define WRITE_POLICY 1
#endif
#if WRITE_POLICY < 0 || WRITE_POLICY > 2
#error Invalid write policy
#endif
#if FORMAT != 1 && FORMAT != 2 && FORMAT != 6
#error Custom tables suspended pending hardware diagnosis
#endif
#ifndef WARM
#define WARM 0
#endif
#if defined(EXTRA_RAW_BUFFER) && (EXTRA_RAW_BUFFER < 0 || EXTRA_RAW_BUFFER > 4)
#error Invalid extra RAW buffer mode
#endif
static const struct setting {const char *g,*e;int value,max;} settings[]={
 {0,"raw.5d4.lj_area",AREA,3},{0,"raw.5d4.lossless",FORMAT,6},
 {"RAW video","RAW card",1,1},{"RAW video","Sound",SOUND,1},
 {"RAW video","Verify LJ92",1,1},{"RAW video","Log settings",1,1},
 {"RAW video","RAW histogram",METER,13},{"RAW video","Adaptive writes",WRITE_POLICY,2},
 {"RAW video","Pre trigger",0,3},{"RAW video","Pre-record",PRE,4},
 {"Take controls","Stop on loss",0,3},{"Take controls","Take timer",PRE?0:1,8},
 {"Clip timing","Lens timeline",1,1},{"Audio monitor","Peak meter",SOUND,1},
#ifdef EXTRA_RAW_BUFFER
 {"RAW video","Extra RAW buffer",EXTRA_RAW_BUFFER,4},
 {"RAW video","Profile LJ92",1,1},
#endif
{"RAW video","Profile batch",0,4},
#if 1
 {0,"raw.5d4.prewrite2",0,1}
#endif
};
enum { N=sizeof(settings)/sizeof(settings[0]) };
static int get(int i){
 const struct setting *s=&settings[i];
 return s->g?menu_get_value_from_script(s->g,s->e):get_config_var(s->e);
}
static int put(int i,int v){
 const struct setting *s=&settings[i];
 int ok=s->g?menu_set_value_from_script(s->g,s->e,v):set_config_var(s->e,v);
 return ok && get(i)==v;
}
/* First call snapshots, second applies, subsequent calls only restore.
 * No callbacks, task, capture trigger or persistent file access. */
static int stage,old[N];
static int matches(int use_old){
 for(int i=0;i<N;i++)if(get(i)!=(use_old?old[i]:settings[i].value))return 0;
 return 1;
}
static void restore(uint32_t out[4]){
 uint32_t missing=0;
 for(int i=N-1;i>=0;i--)
   if(get(i)!=old[i] && !put(i,old[i]))missing|=1u<<i;
 stage=missing||!matches(1)?3:4;
 out[1]=missing;
}
void rawprobe_run(uint32_t out[4]){
 memset(out,0,16);
 out[0]=0x53444900;
 struct remote_raw r=status();
 if(!r.accepted||!r.enabled||r.busy||r.pending||RECORDING)return;
 if(stage>=2){
   if(stage!=4)restore(out);
 }else{
   if(!ready()||r.format!=1)return;
   if(stage==0){
     for(int i=0;i<N;i++){
       old[i]=get(i);
       if(old[i]<0||old[i]>settings[i].max){out[1]=i;return;}
       out[1+i/8]|=(uint32_t)old[i]<<(4*(i%8));
     }
     stage=1;
   }else{
     if(!matches(1)){stage=4;out[1]=0xffffffff;return;}
     stage=2;
     for(int i=0;i<N;i++)
       if(get(i)!=settings[i].value && !put(i,settings[i].value)){
         out[2]=i+1; restore(out);break;
       }
     if(stage==2 && !matches(0)){out[2]=N+1;restore(out);}
   }
 }
 out[0]|=stage;
}
