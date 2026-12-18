/* One-shot 5D4 menu round trip. No capture, persistent properties or tasks. */
#ifndef MENU_TEST
#include "dryos.h"
#include "propvalues.h"
#include "menu.h"
#include "debug.h"
#include "tasks.h"
#include "lens.h"
#include "mem.h"
#include "ml-cbr.h"
#include "../rawusb/rawprobe.h"
#include "../usbplus/remote.h"
static int idle(void)
{
    struct remote_raw r = {.action=REMOTE_STATUS};
    ml_notify_cbr(REMOTE_RAW_EVENT,&r);
    return r.accepted && !r.pending && !r.busy && !RECORDING && !lv &&
           !sensor_cleaning && !ml_shutdown_requested && !lens_info.job_state &&
           !get_halfshutter_pressed() && !is_movie_mode() && lv_movie_select==1 &&
           !gui_menu_shown() && !gui_state;
}
const uint32_t rawprobe_abi=RAWUSB_PROBE_ABI;
#endif
static const struct row {const char *group,*item; int low,high;} rows[]={
{"HDR shot plan","EV spacing",0,1},
{"HDR range","Max spacing",0,4},
{"Shutter planner","Target angle",0,6},
{"Shutter planner","Lighting",0,2},
{"HDR shot plan","Store center",1,0},
{"HDR shot plan","Pair 1",1,0},
{"HDR shot plan","Pair 2",1,0},
{"HDR shot plan","Pair 3",1,0},
{"HDR range","Save first Tv",1,0},
{"HDR range","Shot count",1,0},
{"HDR range","Open time",1,0},
{"Series review","HDR coverage",1,0},
{"ND by duration","Filter needed",1,0},
{"Shutter planner","Movie rate",1,0},
{"Shutter planner","Suggested Tv",1,0},
{"Shutter planner","Current light fit",1,0},
{"Shutter planner","Compensate ISO",1,0},
{"Depth of field","Near limit",1,0},
{"Depth of field","Far limit",1,0},
{"Depth of field","Hyperfocal",1,0},
{"Depth of field","Airy diameter",1,0},
{"Timelapse plan","Output length",1,0},
{"Photo sequence","Shot capacity",1,0},
};
static unsigned pos;
static struct menu_display_info info;
void rawprobe_run(uint32_t out[4])
{
    memset(out,0,16);
    if (!idle()) return;
    if (!pos++) {
#ifndef MENU_TEST
        out[2]=video_mode_resolution;
        out[3]=video_mode_fps;
#endif
        return;
    }
    unsigned i=pos-2;
    if(i>=sizeof(rows)/sizeof(rows[0]))return;
    const struct row *r=&rows[i];
    const char *g=r->group,*e=r->item;
    if(r->high<r->low){
        const char *s=menu_get_str_value_from_script(g,e,&info);
        if(s) snprintf((char*)out,16,"%s",s);
        return;
    }
    int old=menu_get_value_from_script(g,e);
    out[0]=i+1; out[1]=old;
    if(old<r->low || old>r->high)return;
    int step=r->high-r->low>40?r->high-r->low:1;
    for(int v=r->low;v<=r->high;v+=step){
        if(menu_set_value_from_script(g,e,v)!=1 || menu_get_value_from_script(g,e)!=v) break;
        out[2]++;
    }
    if(menu_set_value_from_script(g,e,old)==1 && menu_get_value_from_script(g,e)==old)out[3]=1;
    else pos=10000;
}
