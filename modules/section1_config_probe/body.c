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
static unsigned rate(unsigned bytes){
 const char *clip="B:/DCIM/100EOS5D/R185717.MLV";
 uint32_t size;
 if(FIO_GetFileSize(clip,&size)||size!=1732533720u)return 0;
 void *buf=fio_malloc(bytes);
 if(!buf)return 0;
 FILE *f=FIO_OpenFile(clip,O_RDONLY|O_SYNC);
 unsigned us=0;
 if(f){
  unsigned t=get_us_clock();
  unsigned n=0;
  while(n<64*1024*1024 && !RECORDING && !ml_shutdown_requested && (unsigned)get_us_clock()-t<6000000){
   if(FIO_ReadFile(f,buf,bytes)!=(int)bytes)break;
   n+=bytes;
  }
  if(n==64*1024*1024)us=get_us_clock()-t;
  FIO_CloseFile(f);
 }
 fio_free(buf);
 return us;
}
#endif
#include "plan.h"
static int consumed;
static char config[]="B:/ML/SETTINGS/mlv_lite.cfg";
static char buf[sizeof(expected)];
static char value[2]="0";
static int matches(int v){
 uint32_t n=sizeof(expected)-1,size;
 if(FIO_GetFileSize(config,&size)||size!=n)return 0;
 FILE *f=FIO_OpenFile(config,O_RDONLY|O_SYNC);
 if(!f)return 0;
 int ok=FIO_ReadFile(f,buf,n)==(int)n;
 FIO_CloseFile(f);
 return ok && buf[OFFSET]=='0'+v && !memcmp(buf,expected,OFFSET) &&
         !memcmp(buf+OFFSET+1,expected+OFFSET+1,n-OFFSET-1);
}
void rawprobe_run(uint32_t out[4]){
 for(int i=0;i<4;i++)out[i]=0;
 if(consumed++||!idle()||format()!=0||!matches(FROM))return;
 out[0]=1;
 if(FROM){
  out[1]=rate(1<<20);out[2]=rate(4<<20);
 }
 if(!idle()||format()!=0||!matches(FROM))return;
 FILE *f=FIO_OpenFile(config,O_RDWR|O_SYNC);
 if(!f)return;
 value[0]='0'+TO;
 int ok=FIO_SeekSkipFile(f,OFFSET,SEEK_SET)==OFFSET && FIO_WriteFile(f,value,1)==1;
 FIO_CloseFile(f);
 out[0]=2;
 out[3]=matches(TO);
 if(ok&&out[3])out[0]=3;
}
