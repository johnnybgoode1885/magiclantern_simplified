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
static void msleep(int ms){img[152*960+16]=a?8:0;}
static void *memset(void*p,int v,unsigned n){while(n)((char*)p)[--n]=v;return p;}
#include "body.c"
int test(void){
 uint32_t o[4];rawprobe_run(o);if(index_mode)return 1;ready=1;
 for(int i=0;i<20;i++){rawprobe_run(o);if(a||d||o[1]!=(i?65537:0)||o[3]!=(i?261:256))return 2;}
 return 0;
}
#ifdef __arm__
void _start(void){int rc=test();asm volatile("mov r0,%0;mov r7,#1;svc 0"::"r"(rc):"r0","r7");}
#else
int main(void){return test();}
#endif
