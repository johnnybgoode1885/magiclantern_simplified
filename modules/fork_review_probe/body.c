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
#ifndef MENU_TEST
extern int display_is_on(void);
extern int ml_started,liveview_display_idle(void);
extern volatile int idle_globaldraw_disable;
extern void *get_lcd_422_buf(void);
extern int zebra_should_run(void);
extern int get_global_draw(void);
#endif
static unsigned page;
void rawprobe_run(uint32_t out[4])
{
    memset(out,0,16);
    if (!idle() || page>=3 || hdmi_code || !display_is_on()) return;
    int mode=++page;
    const char *group=mode==3?"Overlay":"RAW video";
    const char *item=mode==3?"Global Draw":"FHD review";
    int old=menu_get_value_from_script(group,item);
    if (menu_get_value_from_script("RAW video","FHD review")!=0 ||
        old<0 || old>3) return;
    out[0]=mode | (old<<8);
    unsigned last=0;
    if (menu_set_value_from_script(group,item,mode==3?1:mode)==1)
    {
        for(int i=0;i<24;i++)
        {
            msleep(100);
            if(!idle() || hdmi_code || !display_is_on()) break;
            out[3]++;
            if(menu_get_value_from_script(group,item)==(mode==3?1:mode)) out[3]+=256;
            if(mode==3)
            {
                unsigned flags=!!get_global_draw();
                if(zebra_should_run()) flags|=2;
                if(ml_started) flags|=4;
                if(get_lcd_422_buf()) flags|=8;
                if(!lv_disp_mode) flags|=16;
                if(!idle_globaldraw_disable) flags|=32;
                if(bmp_is_on()) flags|=64;
                if(!lv_paused) flags|=128;
                if(job_state_ready_to_take_pic()) flags|=256;
                if(liveview_display_idle()) flags|=512;
                if(bmp_vram()) flags|=1024;
                out[1]|=flags;
                out[2]|=2047u^flags;
                continue;
            }
            const uint8_t *p=bmp_vram();
            if (!p) continue;
            unsigned hash=0,n=0;
            for(int y=169;y<301;y+=3)
                for(int x=231;x<470;x+=3)
                {
                    unsigned c=p[y*BMPPITCH+x];
                    hash=hash*33+c;
                    n+=!!c;
                }
            if(n>out[1]) out[1]=n;
            if(n && last && last!=hash) out[2]++;
            last=hash;
        }
    }
    menu_set_value_from_script(group,item,old);
    msleep(500);
    if(menu_get_value_from_script(group,item)==old) out[0]|=65536;
}
