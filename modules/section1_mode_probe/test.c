#define MENU_TEST
typedef unsigned uint32_t;
#include "plan.h"
static int allow,fmt=FROM,changed,paused;
static int idle(void){return allow;}
static int format(void){return fmt;}
static int change(int n){fmt=n;changed++;return 1;}
static unsigned geom(void){return fmt?0x04f00f5e:paused==2?0x03050e40:0;}
static void PauseLiveView(void){paused=1;}
static void ResumeLiveView(void){if(paused)paused++;}
static void msleep(int n){}
#include "body.c"
static int test(void){
 uint32_t o[4];rawprobe_run(o);if(changed||o[0])return 1;
 allow=1;rawprobe_run(o);if(changed!=1||o[0]!=3||o[2]!=TO)return 2;
 rawprobe_run(o);if(changed!=1||o[0])return 3;
 return 0;
}
#ifdef __arm__
void _start(void){int rc=test();asm volatile("mov r0,%0;mov r7,#1;svc 0"::"r"(rc):"r0","r7");}
#else
int main(void){return test();}
#endif
