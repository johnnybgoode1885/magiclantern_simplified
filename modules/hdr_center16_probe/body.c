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
static unsigned pos;
static struct menu_display_info info;
static char lines[7][32];
void rawprobe_run(uint32_t out[4])
{
    memset(out,0,16);
    if(!idle()) return;
    if(pos){
        if(pos<=14) memcpy(out,lines[(pos-1)/2]+16*((pos-1)%2),16);
        pos++;
        return;
    }
    pos=1;
    const char *g="HDR shot plan", *e="EV spacing", *center="Store center";
    const char *pairs[]={"Pair 1","Pair 2","Pair 3"};
    int old=menu_get_value_from_script(g,e);
    if(old<0 || old>1) return;
    const char *s=menu_get_str_value_from_script(g,center,&info);
    if(!s || strcmp(s,"Press SET"))return;
    int tv=lens_info.raw_shutter;
    char expect[16];
    snprintf(expect,sizeof(expect),"%s",lens_format_shutter(tv));
    if(menu_set_str_value_from_script(g,center,expect,(-2147483647-1))!=1)return;
    s=menu_get_str_value_from_script(g,center,&info);
    if(!s || strcmp(s,expect))return;
    snprintf(lines[0],32,"%s",s);
    out[0]=tv;out[1]=old;
    for(int i=0;i<2;i++){
        if(!idle() || menu_set_value_from_script(g,e,i)!=1) break;
        for(int j=0;j<3;j++){
            s=menu_get_str_value_from_script(g,pairs[j],&info);
            if(s){snprintf(lines[1+i*3+j],32,"%s",s);out[2]++;}
        }
    }
    out[3]=menu_set_value_from_script(g,e,old)==1 && menu_get_value_from_script(g,e)==old;
}
