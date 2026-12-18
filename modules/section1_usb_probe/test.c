#define MENU_TEST
typedef unsigned uint32_t;
static int busy,active,watchdog,poisoned,rec,enable=1,ok=1,nt,keys,err,task=2;
#define RECORDING rec
static int icu_uilock,reason,unlock,external_stop,late;
static int get_halfshutter_pressed(void){return 0;}
#define RECORDING_H264_STARTED (rec==2)
static int safe_movie(void){return ok;}
static int free_recorder(int on){return enable==on;}
static int ready(int on){return enable==on&&ok&&!rec;}
static void toggle_raw(int v){enable=v;}
static int raw4_init(void){return err;}
static int raw4_deinit(void){return busy;}
static int task_create(const char*s,int p,int z,void (*f)(void*),void*arg){return task;}
static void fake_simple_button(int k){keys++;rec=rec?0:2;}
static void msleep(int n){nt++;if(late && nt==late)rec=2;if(unlock && nt==unlock)icu_uilock=0;if(external_stop&&nt==external_stop)rec=0;}
static int reserved;
static void cancel_pool(void){reserved=0;}
struct movie_5d4_stats {unsigned frames,bytes,usage;};
static int movie_5d4_read(struct movie_5d4_stats *m){m->frames=nt;m->bytes=nt*10;m->usage=50;return 1;}
static unsigned last;
static unsigned get_us_clock(void){if(active==1)last=nt*50000;return nt*50000;}
#include "body.c"
static int test(void){
 unsigned o[4];
 ok=0;rawprobe_run(o);if(keys||changed)return 1;
 phase=0;ok=1;err=1;rawprobe_run(o);rawprobe_run(o);if(keys||!enable||attached)return 2;
 phase=err=0;task=1;rawprobe_run(o);rawprobe_run(o);if(keys||!enable||attached||reserved)return 3;
 phase=0;task=2;rawprobe_run(o);if(keys!=1||enable||reserved||!attached||phase!=2)return 4;
 nt=0;deadline(0);
 if(keys!=2||nt!=160||!started||!stopped||guard_alive||rec)return 5;
 busy=1;rawprobe_run(o);if(!attached||enable)return 6;
 busy=0;rawprobe_run(o);if(reserved||attached||!enable||phase!=4)return 7;
 rawprobe_run(o);if(keys!=2||nsample!=161||o[3]!=50)return 8;
 rawprobe_run(o);if(o[0]!=50000||o[1]!=1||o[2]!=10||o[3]!=50)return 15;
 for(int i=2;i<=161;i++)rawprobe_run(o);
 if(o[0]!=5||o[1]!=161||keys!=2)return 16;
 phase=started=stopped=stop_now=keys=0;rawprobe_run(o);
 rec=0;deadline(0);poisoned=1;rawprobe_run(o);
 if(keys!=1||enable||attached||!changed)return 9;
 nt=keys=0;rec=2;stop_now=1;deadline(0);
 if(nt!=30||keys!=1||rec||stopped!=2)return 10;
 nt=keys=0;rec=2;icu_uilock=2;unlock=54;deadline(0);
 if(nt!=54||keys!=1||rec||stopped!=2)return 11;
 stop_key=0;nt=keys=0;rec=2;external_stop=10;deadline(0);
 if(nt!=10||keys||rec||stop_key||deadline_limit)return 12;
 nt=keys=rec=stop_now=external_stop=started=stopped=0;late=150;deadline(0);
 if(nt!=310||!deadline_limit||!stop_key||keys!=1||rec||!started||stopped!=2)return 14;
 nt=keys=stop_now=external_stop=started=stopped=late=nsample=0;active=1;rec=2;deadline(0);
 if(nt!=1300||nsample!=1300||keys!=1||rec)return 17;
 nt=keys=stop_now=external_stop=started=stopped=late=nsample=last=0;active=2;rec=2;deadline(0);
 if(nt!=160||keys!=1||rec)return 18;
 return 0;
}
#ifdef __arm__
void _start(void){int rc=test();asm volatile("mov r0,%0;mov r7,#1;svc 0"::"r"(rc):"r0","r7");}
#else
int main(void){return test();}
#endif
