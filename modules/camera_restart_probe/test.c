#define MENU_TEST
typedef unsigned uint32_t;
struct remote_raw {int action,accepted,pending,busy;};
static struct remote_raw state;
#define REMOTE_STATUS 1
#define ml_notify_cbr(event,r) (*(r)=state)
static int RECORDING,lv,sensor_cleaning,ml_shutdown_requested,half,movie,lv_movie_select,menu,gui_state,battery_level_bars;
static struct {int job_state;} lens_info;
#define get_halfshutter_pressed() half
#define is_movie_mode() movie
#define gui_menu_shown() menu
static int calls,reply;
static int ml_5d4_recovery_request(void){calls++;return reply;}
#include "body.c"
static int test(void)
{
    uint32_t o[4];
    int *flags[]={&state.accepted,&state.pending,&state.busy,&RECORDING,&lv,
        &sensor_cleaning,&ml_shutdown_requested,&lens_info.job_state,&half,&movie,
        &lv_movie_select,&menu,&gui_state,&battery_level_bars};
    state.accepted=lv=movie=1;
    lv_movie_select=battery_level_bars=2;
    for(unsigned i=0;i<sizeof(flags)/sizeof(*flags);i++){
        int old=*flags[i];
        *flags[i]=old==2?1:!old;
        consumed=0;
        rawprobe_run(o);
        *flags[i]=old;
        rawprobe_run(o);
        if(calls||o[0])return i+1;
    }
    for(reply=0;reply<2;reply++){
        consumed=calls=0;
        rawprobe_run(o);
        if(calls!=1||!o[0]||o[1]!=reply)return 20;
        rawprobe_run(o);
        if(calls!=1||o[0])return 21;
    }
    return 0;
}
#ifdef __arm__
void _start(void){int rc=test();asm volatile("mov r0,%0;mov r7,#1;svc 0"::"r"(rc):"r0","r7");}
#else
int main(void){return test();}
#endif
