/* One-shot 5D4 menu round trip. No capture, persistent properties or tasks. */
#ifndef MENU_TEST
#include "dryos.h"
#include "propvalues.h"
#include "menu.h"
#include "debug.h"
#include "tasks.h"
#include "lens.h"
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
           !gui_menu_shown() && !gui_state && battery_level_bars>=2;
}
const uint32_t rawprobe_abi=RAWUSB_PROBE_ABI;
#endif
static const struct row {const char *group, *item; int min, max;} rows[] = {
    {"RAW video","Pre-record",0,4},
    {"Card warm-up","Before LJ92 take",0,1},
    {"Card warm-up","At startup",0,7},
    {"RAW video","Pre trigger",0,3},
    {"RAW video","Profile LJ92",0,1},
    {"RAW video","Profile batch",0,4},
    {"RAW video","RAW histogram",0,13},
    {"MF Confirm","Box size",0,2},
    {"MF Confirm","Tolerance",1,20},
    {"ND exposure","Filter strength",0,32},
    {"Timelapse plan","Spacing (s)",1,3600},
    {"Timelapse plan","Window (min)",1,1440},
    {"Timelapse plan","Playback FPS",0,4}
};
enum { NROWS = sizeof(rows)/sizeof(*rows) };
static int get(int i){return menu_get_value_from_script(rows[i].group, rows[i].item);}
static int set(int i,int v){return menu_set_value_from_script(rows[i].group,rows[i].item,v);}
static struct menu_display_info info;
static int done;
#ifndef MENU_TEST
static char output[48];
static int part;
#endif
void rawprobe_run(uint32_t out[4])
{
    int initial[NROWS];
#ifndef MENU_TEST
    if (done && part<3) {
        memcpy(out,output+16*part++,16);
        return;
    }
#endif
    out[0]=0x4d4e5531;
    out[1]=out[2]=out[3]=0;
    if (done || !idle()) return;
    done=1;
    for (int i=0;i<NROWS;i++) {
        initial[i]=get(i);
        if (initial[i]<rows[i].min || initial[i]>rows[i].max) return;
    }
    for (int i=0;i<NROWS && idle();i++) {
        int ok=1;
        int values[]={rows[i].min,rows[i].max};
        int n=rows[i].max<=32 ? rows[i].max-rows[i].min+1 : 2;
        for (int j=0;j<n && ok;j++) {
            int v=rows[i].max<=32 ? rows[i].min+j : values[j];
            ok=set(i,v)==1 && get(i)==v;
        }
        if (ok && set(i,rows[i].max+1)==0 && get(i)==rows[i].max)
            out[2]|=1u<<i;
        if (set(i,initial[i])!=1 || get(i)!=initial[i]) break;
        if (ok) out[1]|=1u<<i;
    }
    if (idle() && set(10,5)==1 && set(11,10)==1 && set(12,1)==1) {
        const char *s=menu_get_str_value_from_script("Timelapse plan","Output length",&info);
#ifndef MENU_TEST
        if (s) snprintf(output,sizeof(output),"%s",s);
#endif
        if (s && !strcmp(s,"120 shots, 4.8 s")) out[3]|=1u<<16;
    }
    for (int i=0;i<NROWS;i++) {
        if (get(i)!=initial[i]) set(i,initial[i]);
        if (get(i)==initial[i]) out[3]|=1u<<i;
    }
}
