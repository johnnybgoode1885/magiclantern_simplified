#define MENU_TEST
typedef unsigned uint32_t;
#include "../usbplus/remote.h"
#include "plan.h"
static int enabled,ticks,active,keys,bad,vals[20];
#define RECORDING_RAW active
#define RECORDING_H264 0
#define RECORDING active
static int ready(void){return enabled&&!active;}
static struct remote_raw status(void){struct remote_raw r={.accepted=1,.busy=active,.pending=active,.format=vals[1],.enabled=1,.sound=vals[3]};return r;}
static int menu_get_value_from_script(const char*g,const char*e);
static int menu_set_value_from_script(const char*g,const char*e,int v);
#define get_config_var(e) menu_get_value_from_script(0,e)
#define set_config_var(e,v) menu_set_value_from_script(0,e,v)
static void *memset(void*p,int v,unsigned n){while(n)((char*)p)[--n]=v;return p;}
#include "body.c"
static int find(const char*e){for(int i=0;i<N;i++)if(e==settings[i].e)return i;return 19;}
static int menu_get_value_from_script(const char*g,const char*e){return vals[find(e)];}
static int menu_set_value_from_script(const char*g,const char*e,int v){if(bad&&find(e)==5)return 0;vals[find(e)]=v;return 1;}
int test(void){
 uint32_t o[4];vals[1]=vals[3]=1;vals[7]=2;
 rawprobe_run(o);if(stage)return 1;
 enabled=1;rawprobe_run(o);if(stage!=1 || vals[7]!=2 || !matches(1))return 2;
 bad=1;rawprobe_run(o);if(stage!=4||!matches(1)||o[2]!=6)return 3;
 bad=stage=0;rawprobe_run(o);rawprobe_run(o);
 if(stage!=2||!matches(0)||vals[11]!=1||vals[15]!=1)return 4;
 active=1;rawprobe_run(o);if(stage!=2||!matches(0))return 5;
 active=0;rawprobe_run(o);if(stage!=4||!matches(1))return 6;
 rawprobe_run(o);if(stage!=4||!matches(1))return 7;
 return 0;
}
#ifdef __arm__
void _start(void){int rc=test();asm volatile("mov r0,%0;mov r7,#1;svc 0"::"r"(rc):"r0","r7");}
#else
int main(void){return test();}
#endif
