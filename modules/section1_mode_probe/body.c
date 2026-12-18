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
#include "powersave.h"
static int idle(void){
 struct remote_raw r={.action=REMOTE_STATUS};
 ml_notify_cbr(REMOTE_RAW_EVENT,&r);
 return !RECORDING && lv && !lv_paused && !sensor_cleaning && !ml_shutdown_requested &&
        !lens_info.job_state && !get_halfshutter_pressed() && is_movie_mode() &&
        lv_movie_select==2 && !gui_menu_shown() && !gui_state && !video_mode_resolution &&
        video_mode_fps==25 && !hdmi_code && r.accepted && r.enabled && !r.busy && !r.pending;
}
static int format(void){return get_config_var("raw.5d4.lossless");}
static int change(int fmt){return menu_set_value_from_script("RAW video","1080p format",fmt);}
static unsigned geom(void){return shamem_read(0xd0026410u);}
#endif
#include "plan.h"
static int consumed;
void rawprobe_run(uint32_t out[4]){
 out[0]=out[1]=out[2]=out[3]=0;
 if(!idle())return;
 out[1]=geom();out[2]=format();
 if(consumed++ || format()!=FROM)return;
 out[0]=1;
 if(!change(TO)||format()!=TO)return;
 out[0]=2;
 /* Actual Live View geometry must settle before recording. */
 if(!TO && idle() && geom()!=0x03050e40u){
  PauseLiveView();msleep(300);ResumeLiveView();
 }
 for(int i=0;i<65;i++){
  msleep(100);
  if(idle() && geom()==(TO?0x04f00f5eu:0x03050e40u)){out[0]=3;break;}
 }
 out[2]=format();out[3]=geom();
}
