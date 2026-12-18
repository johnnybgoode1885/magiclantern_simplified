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
    return r.accepted && !r.pending && !r.busy && !RECORDING && lv &&
           !sensor_cleaning && !ml_shutdown_requested && !lens_info.job_state &&
           !get_halfshutter_pressed() && is_movie_mode() && lv_movie_select==2 &&
           !gui_menu_shown() && !gui_state;
}
const uint32_t rawprobe_abi=RAWUSB_PROBE_ABI;
#endif
static const struct row {const char *group,*item; int low,high;} rows[]={
#define RAW(x,m) {"RAW video",x,0,m}
#define SHOW(g,x) {g,x,0,-1}
 RAW("Verify LJ92",1),RAW("Verify RAW copy",1),
 SHOW("RAW video","1080p format"),SHOW("RAW video","Huffman table"),
 SHOW("RAW video","Resolution"),
 {"Card warm-up","Before LJ92 take",0,1},{"Card warm-up","At startup",0,7},
 RAW("Adaptive writes",1),RAW("Pre-record",4),RAW("Pre trigger",3),
 {"Take controls","Take timer",0,8},{"Take controls","Stop on loss",0,3},
 SHOW("Take controls","Last take"),RAW("Log settings",1),RAW("Time left",1),
 {"Clip timing","Lens timeline",0,1},{"Audio monitor","Peak meter",0,1},
 RAW("Profile LJ92",1),RAW("Profile batch",4),RAW("RAW histogram",13),
 {"Overlay","LCD aid",0,19},{"LCD aid","Large preview",0,2},{"LCD aid","Focus point",0,8},
 SHOW("LCD aid","Level (test)"),{"Overlay","Movie framing",0,6},{"Overlay","Photo grid",0,3},
 {"Cropmark guides","Movie guide",0,3},{"Cropmark guides","Photo guide",0,3},
 {"Cropmark guides","Guide color",0,1},
 {"Shutter planner","Target angle",0,6},{"Shutter planner","Lighting",0,2},
 SHOW("Shutter planner","Movie rate"),SHOW("Shutter planner","Suggested Tv"),
 SHOW("Shutter planner","Current light fit"),SHOW("Shutter planner","Compensate ISO"),
 {"Scene watch","Motion zone",0,9},{"Scene watch","Change threshold",1,100},
 {"Scene watch","Steady time (s)",1,10},SHOW("Scene watch","Change events"),
 {"Canon REC monitor","Buffer alert",10,100},SHOW("Canon REC monitor","Average rate"),
 SHOW("Focus marks","Store A"),{"Pull rehearsal","Duration (s)",1,30},
 {"Focus sequence","Next leg (s)",1,30},SHOW("Focus","Focus preset"),
 {"Depth of field","Circle of confusion",0,2},{"Depth of field","DOF model",0,1},
 SHOW("Depth of field","Near limit"),SHOW("Depth of field","Far limit"),
 SHOW("Depth of field","Hyperfocal"),SHOW("Depth of field","Airy diameter"),
 {"Stack guide","Spacing",0,1},{"Focus travel","Rack step number",1,8},
 SHOW("OVF focus log","First lock"),
 {"Motion freeze","Shutter floor",0,7},{"Motion freeze","ISO ceiling",0,5},
 {"Exposure ramp","Start (1/3 EV)",-18,18},{"Exposure ramp","Middle (1/3 EV)",-18,18},
 {"Exposure ramp","End (1/3 EV)",-18,18},{"Exposure ramp","Preview position",0,100},
 {"ND exposure","Filter strength",0,32},{"ND by duration","Wanted seconds",1,3600},
 {"HDR range","Max spacing",0,4},{"HDR shot plan","EV spacing",0,1},
 {"Photo sequence","Sequence goal",0,3},SHOW("Photo sequence","Shot capacity"),
 SHOW("Series review","HDR coverage"),{"Timelapse plan","Spacing (s)",1,3600},
 {"Timelapse plan","Window (min)",1,1440},{"Timelapse plan","Playback FPS",0,4},
 SHOW("Timelapse plan","Output length"),{"Interval cues","Delay (s)",1,60},
 {"Interval cues","Counter guard",0,1},SHOW("Timelapse review","Spacing range"),
 SHOW("Shoot","Burst monitor"),SHOW("Shot continuity","Target ISO")
};
static unsigned pos;
static struct menu_display_info info;
void rawprobe_run(uint32_t out[4])
{
    memset(out,0,16);
    if (!idle()) return;
    if (!pos++) {
#ifndef MENU_TEST
        out[0]=shamem_read(0xd0026410u);
        out[1]=shamem_read(0xd0026408u);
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
