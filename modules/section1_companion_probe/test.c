#define MENU_TEST
typedef unsigned uint32_t;
#include "../usbplus/remote.h"
#include "plan.h"
static int enabled,ticks,active,keys,bad,vals[20],lost,stuck;
#define RECORDING_RAW active
#define RECORDING_H264 0
#define RECORDING active
static int ready(void){return enabled&&!active;}
static int fail,ends,unsafe;
#define RECORDING_H264_STARTED active
static int safe_movie(void){return !(unsafe && active);}
static void canon_key(void){keys++;if(!fail && !stuck)active=!active;}
static void msleep(int n){ticks++;if(ends && ticks==8)active=0;}
static struct remote_raw status(void){struct remote_raw r={.accepted=!(lost && ticks==5),.busy=active,.pending=active,.format=vals[1],.enabled=1,.sound=vals[3]};return r;}
static int menu_get_value_from_script(const char*g,const char*e);
static int menu_set_value_from_script(const char*g,const char*e,int v);
#define get_config_var(e) menu_get_value_from_script(0,e)
#define set_config_var(e,v) menu_set_value_from_script(0,e,v)
static void *memset(void*p,int v,unsigned n){while(n)((char*)p)[--n]=v;return p;}
static int hidden;
static void NotifyBoxHide(void){hidden++;}
#define BMPPITCH 960
static unsigned char bitmap[480*BMPPITCH];
static unsigned char *bmp_vram(void){return bitmap;}
static int hdmi_code;
static int display_is_on(void){return 1;}
static int gui_menu_shown(void){return 0;}
#ifdef SD_WAIT_PROFILE
#include "../sd_wait_probe/transfer_test.h"
#define get_ms_clock() (ticks*100)
#endif
#include "body.c"
static int find(const char*e){for(int i=0;i<N;i++)if(e==settings[i].e)return i;return 19;}
static int menu_get_value_from_script(const char*g,const char*e){return vals[find(e)];}
static int menu_set_value_from_script(const char*g,const char*e,int v){if(bad&&find(e)==5)return 0;vals[find(e)]=v;return 1;}
int test(void){
 uint32_t o[4];vals[3]=1;vals[7]=2;vals[14]=RES!=0;
 rawprobe_run(o);if(done||keys)return 1;
 enabled=bad=1;rawprobe_run(o);if(!done||keys||vals[3]!=1)return 2;
 done=bad=0;rawprobe_run(o);
 if(keys!=2||active||o[0]!=6||o[1]!=STOP_AT||o[3]!=(1u<<N)-1||vals[14]!=(RES!=0)||vals[7]!=2||vals[3]!=1)return 3;
 rawprobe_run(o);if(keys!=2)return 4;
 fail=1;keys=done=ticks=0;rawprobe_run(o);if(keys!=1||o[0]!=4||active)return 5;
 fail=keys=done=ticks=0;ends=1;rawprobe_run(o);if(active||keys!=1||o[0]!=5)return 6;
 ends=keys=done=ticks=0;unsafe=1;rawprobe_run(o);
 if(!active||keys!=1||!(o[0]&RESTORE_DEFERRED))return 7;
 active=unsafe=0;rawprobe_run(o);
 if(keys!=1||o[3]!=(1u<<N)-1||vals[3]!=1)return 8;
 return 0;
}
#ifdef __arm__
void _start(void){int rc=test();asm volatile("mov r0,%0;mov r7,#1;svc 0"::"r"(rc):"r0","r7");}
#else
int main(void){return test();}
#endif
