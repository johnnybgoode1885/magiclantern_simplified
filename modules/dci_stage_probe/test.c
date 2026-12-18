#define MENU_TEST
typedef unsigned uint32_t;
typedef unsigned uintptr_t;
static unsigned t,change,freed;
#define READ(a) ((a)==0xd0026408u?0x06201988u+7434u*2213:0)
#define RECORDING 0
#define ready(x) (x)
#define safe_movie() 1
#define lv_raw_get_width() 4248
#define lv_raw_get_height() 2214
#define lv_raw_get_bits_per_pixel() 14
#define lv_raw_get_buffer() 0x46201988
#define rawprobe_fingerprint(a,b,c,d,e,f,g,i,h) (*(h)=change?t:1,1)
#define msleep(x) (t+=(x))
#define get_us_clock() t
#define fio_malloc(x) ((void*)1)
#define memcpy(a,b,n) (t+=10)
#define memcmp(a,b,n) 0
#define fio_free(x) (freed++)
static unsigned shamem_read(unsigned a){
    if(a==0xd0026410)return 0x08a41d0a;
    if(a==0xd003724c)return 32;
    return a==0xd0026408?0x06201988:t/40;
}
#include "body.c"
static int test(void){
    uint32_t o[4];
    rawprobe_run(o);
    if(o[3] || freed || data[2][0]!=64)return 1;
    rawprobe_run(o);rawprobe_run(o);rawprobe_run(o);
    if(freed!=1 || !data[3][1])return 2;
    for(int i=0;i<5;i++)for(int j=0;j<4;j++)data[i][j]=0;
    page=0;change=1;rawprobe_run(o);
    return o[3]!=4 || !data[2][1] || freed!=1;
}
#ifdef __arm__
void _start(void){int rc=test();asm volatile("mov r0,%0;mov r7,#1;svc 0"::"r"(rc):"r0","r7");}
#else
int main(void){return test();}
#endif
