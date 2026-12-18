#define MENU_TEST
typedef unsigned uint32_t;
static unsigned active,t,interrupt,requests,lv_paused,cycles,fail,packed,parked;
static void PauseLiveView(void){lv_paused=1;}
static int ResumeLiveView(void){lv_paused=0;cycles++;packed=!fail;return !fail;}
#define RECORDING (interrupt && active)
static unsigned ready(unsigned on){return on && !active;}
static unsigned safe_movie(void){return 1;}
static void raw_lv_request(void){active++;requests++;}
static void raw_lv_release(void){active--;}
static void msleep(unsigned ms){t+=ms;}
static unsigned shamem_read(unsigned a){
    if(a==0xd0026410)return (active || parked) && packed?0x08a41d0a:0x03751270;
    if(a==0xd003724c)return (active || parked) && packed?32:0x120;
    return a==0xd0026408?t/40:0;
}
static unsigned raw_lv_is_enabled(void){return active;}
static unsigned flag;static unsigned unpack(unsigned n){return flag=n;}
static unsigned measurements;
static void rawprobe_measure(unsigned *o){
    measurements++;
    o[0]=2000; o[1]=50; o[2]=42; o[3]=21;
    msleep(2000);
}
#include "body.c"
static int test(void){
    unsigned o[4]={0};
    for(unsigned i=0;i<3;i++){
        rawprobe_run(o);
        if(active || requests!=1 || o[3] || o[2]<7 || o[2]>8 || o[1]!=(i==1?32:0x120))return 1;
    }
    rawprobe_run(o);
    if(o[0]!=2000 || o[1]!=50 || o[2]!=42 || o[3]!=21 || measurements!=1)return 3;
    rawprobe_run(o);
    if(o[3]!=16 || requests!=1)return 2;
    cursor=0;interrupt=1;
    rawprobe_run(o);rawprobe_run(o);
    if(measurements!=1 || active || requests!=2 || o[3]!=1 || cycles!=1)return 4;
    cursor=0;interrupt=0;packed=0;fail=1;
    for(unsigned i=0;i<4;i++)for(unsigned j=0;j<4;j++)rows[i][j]=0;
    rawprobe_run(o);
    if(active || o[3]!=32 || requests!=3 || cycles!=2 || measurements!=1)return 5;
    cursor=0;fail=0;packed=1;parked=1;
    for(unsigned i=0;i<4;i++)for(unsigned j=0;j<4;j++)rows[i][j]=0;
    rawprobe_run(o);
    return flag||active!=0 || cycles!=3 || measurements!=2;
}
#ifdef __arm__
void _start(void){int rc=test();asm volatile("mov r0,%0;mov r7,#1;svc 0"::"r"(rc):"r0","r7");}
#else
int main(void){return test();}
#endif
