#define MENU_TEST
typedef unsigned uint32_t;
static unsigned fake_time;
#define READ(a) ((a)==0xd0058000u?8:0x03b50000u)
#define RECORDING 0
#define GET_DIGIC_TIMER() (fake_time&0xfffff)
static int ready(int on){return on;}
static unsigned raw_5d4_write_completions(void){return 1+fake_time/40000;}
static unsigned raw_5d4_write_ticks(void){return fake_time-fake_time%40000;}
static void msleep(unsigned ms){fake_time+=ms*1000;}
#include "timing.h"
static int test(void){
 unsigned o[4];fake_time=1040000;
 for(unsigned i=0;i<100;i++){
  rawprobe_run(o);
  if(o[0]!=27+i/4||o[2]!=(i%4)*10000||o[3]!=0x83b50000)return 1;
 }
 rawprobe_run(o);if(o[0])return 2;
 return 0;
}
#ifdef __arm__
void _start(void){int rc=test();asm volatile("mov r0,%0;mov r7,#1;svc 0"::"r"(rc):"r0","r7");}
#else
int main(void){return test();}
#endif
