#define MENU_TEST
typedef unsigned uint32_t;
typedef unsigned long uintptr_t;
static unsigned clk,base_time,seq,slot,alter,part,disabled,send_time=9000;
#define RECORDING disabled
static int gui_state;
static int safe_movie(void){return 1;}
static int raw_lv_is_enabled(void){return 0;}
static unsigned shamem_read(unsigned a){return 0x0875180c;}
#define GET_DIGIC_TIMER() (clk&0xfffff)
static unsigned get_us_clock(void){return clk++;}
static unsigned raw_5d4_write_completions(void){return seq;}
static unsigned raw_5d4_write_ticks(void){return base_time&0xfffff;}
static void msleep(unsigned n){clk+=1000*n;}
static unsigned read_value(unsigned a){
 if(a==0xd0058000)return 0;
 if(a==0xd0058008)return (slot?0x36e5f588:0x04807588);
 return a+(alter && part==4);
}
#define READ(a) read_value(a)
struct ptp_context {int handle;int (*send_data)(int,void *,unsigned,unsigned,int,int,int);};
struct ptp_msg {unsigned param[5],param_count;};
#include "body.c"
static int send_data(int h,void *p,unsigned len,unsigned total,int a,int b,int c){
 if((uintptr_t)p!=bank[slot]+part*PART || total!=(part?0:BYTES) ||
 len!=(part==3?BYTES-3*PART:PART))return 1;
 part++;clk+=send_time;return 0;
}
static int test(void){
 struct ptp_context ctx={0,send_data};struct ptp_msg r;
 base_time=clk=1040000;seq=34;
 if(!send_idle(&ctx,&r)||part!=4||r.param[1]!=1040000)return 1;
 part=0;seq++;slot=1;base_time=clk=1080000;
 if(!send_idle(&ctx,&r)||r.param[1]!=1080000||r.param[2]!=1)return 2;
 part=0;seq++;slot=0;base_time=clk=1120000;alter=1;
 if(send_idle(&ctx,&r)||reason!=4||frames!=2)return 3;
 part=alter=0;clk=base_time;send_time=13000;
 if(send_idle(&ctx,&r)||reason!=9)return 4;
 seq++;slot=1;part=0;clk=base_time;
 if(send_idle(&ctx,&r)||reason!=2||part)return 5;
 disabled=1;
 if(send_idle(&ctx,&r)||part)return 6;
 disabled=0;seq=previous+1;slot=0;send_time=9000;
 clk=base_time+12000;
 if(send_idle(&ctx,&r)||reason!=5||part)return 7;
 clk=base_time+8000;
 if(!send_idle(&ctx,&r)||part!=4||frames!=3)return 8;
 seq++;base_time+=40000;clk=base_time;part=0;
 if(send_idle(&ctx,&r)||reason!=6||part)return 9;
 slot=1;base_time+=6000;clk=base_time;
 if(send_idle(&ctx,&r)||reason!=7||part)return 10;
 return 0;
}
#ifdef __arm__
void _start(void){int rc=test();asm volatile("mov r0,%0;mov r7,#1;svc 0"::"r"(rc):"r0","r7");}
#else
int main(void){return test();}
#endif
