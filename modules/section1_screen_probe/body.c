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
extern struct semaphore *winsys_sem;
extern struct surface5d4 { unsigned signature,*bitmap;void *opacity;unsigned flags,width,height; } *rgb_vram_info;
#define MODE (*(volatile unsigned *)0x6fc0)
#define MENU_MODE (gui_state==GUISTATE_PLAYMENU && MODE==2)
static int safe(void){
 struct remote_raw r={.action=REMOTE_STATUS};
 ml_notify_cbr(REMOTE_RAW_EVENT,&r);
 return !RECORDING && !sensor_cleaning && !ml_shutdown_requested && !lens_info.job_state &&
    !get_halfshutter_pressed() && lv_movie_select==2 && !gui_menu_shown() &&
    !hdmi_code && display_is_on() && r.accepted && !r.busy && !r.pending &&
    (video_mode_resolution==0 || video_mode_resolution==3) && video_mode_fps==25;
}
#endif
#include "plan.h"
static unsigned char pack[60000];
static unsigned used,pos,consumed;
static int encode(const unsigned *pixels){
 unsigned run=0,last=8;
 for(int i=0;i<480*270;i++){
  unsigned p=pixels[1920*(i/480)+2*(i%480)];
  unsigned r=p>>16&255,g=p>>8&255,b=p&255;
  unsigned c=(r>120?4:0)|(g>120?2:0)|(b>120?1:0);
  if(!c && r+g+b>135)c=1;
  if(c==last && run<32){pack[used-1]+=8;run++;}
  else{
   if(used>=sizeof(pack)){used=0;return 0;}
   pack[used++]=c;run=1;last=c;
  }
 }
 return 1;
}
#ifndef MENU_TEST
static int snap(void){
 struct semaphore *s=winsys_sem;
 if(!s||take_semaphore(s,50))return 0;
 struct surface5d4 *v=rgb_vram_info;
 int ok=v&&v->width==960&&v->height==540&&v->bitmap&&encode(v->bitmap);
 give_semaphore(s);
 return ok;
}
#endif
void rawprobe_run(uint32_t out[4]){
 for(int j=0;j<4;j++)out[j]=0;
 if(consumed){
  for(int j=0;j<16 && pos<used;j++)((unsigned char*)out)[j]=pack[pos++];
  return;
 }
 consumed=1;
 if(!safe())return;
 out[1]=MODE;out[2]=gui_state;
 if(KEY){
  if(KEY==6 && !EXIT_MENU){
   if(gui_state||!lv||lv_paused||!is_movie_mode())return;
  }else if(!MENU_MODE)return;
  fake_simple_button(KEY);
  if(KEY!=6){msleep(70);fake_simple_button(KEY==4?5:0x2e);}
  msleep(800);
 }
 out[3]=(MODE&65535)|((gui_state&255)<<16)|((!!lv)<<24);
 if(snap())out[0]=used;
}
