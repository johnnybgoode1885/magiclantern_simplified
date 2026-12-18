#define MENU_TEST
typedef unsigned uint32_t;
typedef unsigned char uint8_t;
#define BMPPITCH 960
static int ready,d,a;
static int idle(void){return ready;}
static int menu_get_value_from_script(const char*g,const char*e){return *e=='G'?d:a;}
static int menu_set_value_from_script(const char*g,const char*e,int v){if(*e=='G')d=v;else a=v;return 1;}
static uint8_t img[960*480];
static uint8_t *bmp_vram(void){return img;}
static int hdmi_code, ticks;
static int display_is_on(void){return 1;}
static int get_global_draw(void){return d;}
static int zebra_should_run(void){return d;}
static void msleep(int ms){img[169*960+231]=a==2?1+(ticks++%2):a;}
static void *memset(void*p,int v,unsigned n){while(n)((char*)p)[--n]=v;return p;}
static int ml_started=1,lv_disp_mode,idle_globaldraw_disable,lv_paused;
static int liveview_display_idle(void){return 1;}
static int bmp_is_on(void){return 1;}
static int job_state_ready_to_take_pic(void){return 1;}
static void *get_lcd_422_buf(void){return img;}
#include "body.c"
int test(void){
 uint32_t o[4];rawprobe_run(o);if(page)return 1;ready=1;
 for(int i=1;i<=3;i++){
  rawprobe_run(o);
  if(a||d||o[0]!=65536+i||o[3]!=24*257||o[1]!=(i==3?2047:1)||o[2]!=(i==1?0:i==2?23:0))return 2;
 }
 rawprobe_run(o);if(o[0])return 3;
 page=2;lv_disp_mode=1;rawprobe_run(o);
 if(o[2]!=16 || o[1]!=2031 || d)return 4;
 return 0;
}
#ifdef __arm__
void _start(void){int rc=test();asm volatile("mov r0,%0;mov r7,#1;svc 0"::"r"(rc):"r0","r7");}
#else
int main(void){return test();}
#endif
