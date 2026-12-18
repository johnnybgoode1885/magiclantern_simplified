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
#ifndef MENU_TEST
#include "bmp.h"
#endif
static unsigned index_mode;
static const char *group="Overlay", *aid="LCD aid", *draw="Global Draw";
void rawprobe_run(uint32_t out[4])
{
    memset(out,0,16);
    if(!idle() || index_mode>19)return;
    int mode=index_mode++;
    int d=menu_get_value_from_script(group,draw);
    int a=menu_get_value_from_script(group,aid);
    out[0]=0x4c000000|(mode<<16)|((d&255)<<8)|(a&255);
    if(d<0||d>3||a<0||a>19)return;
    if(menu_set_value_from_script(group,draw,1)==1 && menu_set_value_from_script(group,aid,mode)==1){
        for(int k=0;k<5;k++){
            msleep(240);
            if(!idle())break;
            uint8_t *p=bmp_vram();
            if(!p)continue;
            unsigned n=0,col=0,hash=0;
            for(int y=0;y<54;y++)for(int x=0;x<96;x++){
                unsigned c=p[(152+y*2)*BMPPITCH+16+x*2];
                hash=hash*33+c;
                n+=!!c;
                col+=c==5||c==6||c==7||c==8||c==11||c==15;
            }
            if(n>=(out[1]&65535)){out[1]=n|(col<<16);out[2]=hash;}
            out[3]+=!!n;
        }
    }
    menu_set_value_from_script(group,aid,a);
    menu_set_value_from_script(group,draw,d);
    if(menu_get_value_from_script(group,draw)==d && menu_get_value_from_script(group,aid)==a)out[3]|=256;
}
