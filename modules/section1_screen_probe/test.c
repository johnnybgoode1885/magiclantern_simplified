#define MENU_TEST
typedef unsigned uint32_t;
#include "plan.h"
static int allow,gui_state,lv=1,lv_paused,keys,mode;
#define MODE mode
#define MENU_MODE (gui_state==1&&mode==2)
static int safe(void){return allow;}
static int is_movie_mode(void){return 1;}
static void fake_simple_button(int key){keys++;}
static void msleep(int n){}
static int snap(void);
#include "body.c"
static unsigned pixels[540*960];
static int snap(void){return encode(pixels);}
static int test(void){
 unsigned o[4];rawprobe_run(o);if(o[0]||keys)return 1;
 allow=1;consumed=0;
 if((KEY!=6 || EXIT_MENU) && KEY){rawprobe_run(o);if(keys||o[0])return 2;consumed=0;gui_state=1;mode=2;}
 rawprobe_run(o);
 if(o[0]!=4050||keys!=(KEY==6?1:KEY?2:0))return 3;
 rawprobe_run(o);if(o[0]!=0xf8f8f8f8||keys!=(KEY==6?1:KEY?2:0))return 4;
 used=0;for(int i=0;i<960*540;i+=4)pixels[i]=0xffffff;
 if(encode(pixels)||used)return 5;
 return 0;
}
#ifdef __arm__
void _start(void){int rc=test();asm volatile("mov r0,%0;mov r7,#1;svc 0"::"r"(rc):"r0","r7");}
#else
int main(void){return test();}
#endif
