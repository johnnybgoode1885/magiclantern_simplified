#define MENU_TEST
typedef unsigned uint32_t;
#include "../usbplus/remote.h"
#include "plan.h"
static int enabled,ticks,active,keys,bad,vals[20],lost,stuck;
#define RECORDING_RAW active
#define RECORDING_H264 0
#define RECORDING active
static int ready(void){return enabled&&!active;}
static int key(void){keys++;active=!active||(PRE&&!TRIGGER&&keys==2);return 1;}
static void msleep(int n){ticks++;if((!PRE || lost) && !stuck && ticks==50)active=0;}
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
#ifdef SD_WAIT_PROFILE
 if(sdphase()!=31)return 14;
 test_sp=0xffffffff;if(sdphase())return 15;
 test_sp=0x397968;test_task=0;if(sdphase())return 16;
 test_task=0x2e3028;
#endif
 static unsigned rgba[480*960];
 for(int x=40;x<640;x++){bitmap[40*960+x]=8;rgba[60*960+x]=23;}
 red_scan(bitmap,rgba,23,3);
 if(nr!=1||samples[0][0]!=(41|(41<<10)|(75<<20))||samples[0][1]!=(61|(61<<10)|(75<<20)))return 21;
 memset(bitmap,0,sizeof(bitmap));nr=0;
 uint32_t o[4];vals[1]=0;vals[3]=1;rawprobe_run(o);if(keys||done)return 1;
 vals[7]=2;
 enabled=1;bad=1;rawprobe_run(o);if(keys||!done||vals[1]!=0||vals[3]!=1)return 2;
#ifdef EXTRA_RAW_BUFFER
 vals[14]=EXTRA_RAW_BUFFER==0 ? 1 : 0;
 int initial=vals[14];
#endif
#ifdef RAW_STANDBY
 int standby=14;
#ifdef EXTRA_RAW_BUFFER
 standby++;
#endif
 if(standby>=N)return 9;
 vals[standby]=!RAW_STANDBY;
#endif
 bitmap[METER>=11?136*960+8:70*960+40]=6;
 done=bad=0;rawprobe_run(o);if(active||keys!=(TRIGGER?2:PRE?3:1)||o[3]!=(1u<<N)-1||o[2]!=0xaa00)return 3;
 if(vals[7]!=2)return 7;
#ifdef EXTRA_RAW_BUFFER
 if(vals[14]!=initial)return 8;
#endif
#ifdef RAW_STANDBY
 if(vals[standby]!=!RAW_STANDBY)return 10;
#endif
 if((o[1]>>9)!=(1|(32<<11)))return 6;
 bitmap[40*960+40]=8;bitmap[414*960+40]=1;
 rawprobe_run(o);if(keys!=(TRIGGER?2:PRE?3:1)||o[1]!=1||o[3]!=1)return 4;
 hdmi_code=1;rawprobe_run(o);if(o[0]!=~0u)return 16;hdmi_code=0;
 rawprobe_run(o);rawprobe_run(o);if(o[0]!=55)return 17;
#if defined(HIDE_NOTICE) && HIDE_NOTICE
 if(hidden!=1)return 5;
#endif
 /* Lost status while active. Restore after idle without another REC. */
 done=ticks=keys=0;lost=1;rawprobe_run(o);
 if(active||keys!=1||o[3]!=(1u<<N)-1||vals[1]!=0||vals[3]!=1)return 11;
 done=ticks=keys=0;stuck=1;rawprobe_run(o);
 if(!active||keys!=1||!(o[0]&RESTORE_DEFERRED)||vals[1]!=FORMAT)return 12;
 active=stuck=lost=0;rawprobe_run(o);
 if(keys!=1||o[3]!=(1u<<N)-1||vals[1]!=0||vals[3]!=1)return 13;
 return 0;
}
#ifdef __arm__
void _start(void){int rc=test();asm volatile("mov r0,%0;mov r7,#1;svc 0"::"r"(rc):"r0","r7");}
#else
int main(void){return test();}
#endif
