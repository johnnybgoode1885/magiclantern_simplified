/* Included from the shared dual encoder after the DryOS and RAW headers. */
#include "tasks.h"
#include "menu.h"
#include "lens.h"
#include "gui-common.h"
#include "debug.h"
extern uint32_t raw_5d4_write_ticks(void), raw_5d4_write_edmac8(void);
extern int hpcopy_reserve(int *channel), hpcopy_release(int channel);
extern int xdmac_copy_sync(int channel,void *dst,void *src,unsigned size);
extern void PauseLiveView(void);
extern int ResumeLiveView(void);
static int jp_movie(void){
    return lv && !lv_paused && !RECORDING && is_movie_mode() &&
        lv_movie_select==2 && video_mode_resolution==3 && video_mode_fps==25 &&
        !video_mode_crop && lv_dispsize==1 && !ml_shutdown_requested &&
        !sensor_cleaning && !lens_info.job_state && !gui_menu_shown() &&
        !gui_state && !get_halfshutter_pressed();
}
static int jp_geometry(void){
    return jp_movie() && raw_lv_is_enabled() &&
        (uintptr_t)lv_raw_get_buffer()==0x46201988u &&
        lv_raw_get_width()==4248 && lv_raw_get_height()==2214 &&
        lv_raw_get_bits_per_pixel()==14 && ram(0xd92408)==0x06201988 &&
        ram(0xd92410)==0x08a41d0a && ram(0xda324c)==32;
}
#include "jp_capture.h"
#ifdef JP_QUEUE
static unsigned jp_input[6],jp_index;
static void *jp_grants[6];
static struct jp_frame jp_frames[2];
static unsigned jp_verified;
#include "jp_queue.h"
#else
static unsigned jp_input[2],jp_index;
static void *jp_grants[3];
static struct jp_frame jp_frames[2];
static unsigned jp_verified;
#ifdef JP_BANK
#include "jp_bank.h"
#elif defined(JP_LIVE)
#include "jp_live.h"
static int parked(void){
    return jp_verified && jp_index<2 && jp_input[jp_index]==JP_CANON &&
        (raw_lv_is_enabled()?jp_geometry():jp_movie());
}
static int jp_acquire(void){
    if(!jp_movie()||raw_lv_is_enabled())return JP_MODE;
    raw_lv_request();msleep(350);
    if(jp_movie() && raw_lv_is_enabled() && (jp_geometry() ||
       (ram(0xd92410)==0x03751270 && ram(0xda324c)==0x120))){
        PauseLiveView();msleep(500);
        if(lv_paused && ResumeLiveView()){
            msleep(1500);
            if(jp_geometry()){
                jp_input[0]=jp_input[1]=JP_CANON;
                return JP_OK;
            }
        }
    }
    raw_lv_release();msleep(350);
    return JP_MODE;
}
#else
static int parked(void){
    return jp_verified && jp_index<2 && jp_input[jp_index] &&
        lv && !lv_paused && !RECORDING_STATE && !ml_shutdown_requested &&
        !raw_lv_is_enabled() && !READ(0xd0026400) &&
        lv_movie_select==2 && video_mode_resolution==3 && video_mode_fps==25;
}

static int jp_idle_source(void){
    return jp_movie() && !raw_lv_is_enabled() &&
        (uintptr_t)lv_raw_get_buffer()==0x46201988u &&
        lv_raw_get_width()==4248 && lv_raw_get_height()==2214 &&
        lv_raw_get_bits_per_pixel()==14 && ram(0xd92408)==0x06201988 &&
        ram(0xd92410)==0x08a41d0a && ram(0xda324c)==32;
}
#include "jp_stage.h"
static int jp_acquire(void){
    if(!jp_movie()||raw_lv_is_enabled())return JP_MODE;
    for(unsigned i=0;i<2;i++){
        jp_grants[i]=fio_malloc(JP_BYTES+192);
        unsigned p=(unsigned)(uintptr_t)jp_grants[i];
        if(p<0x40010000u||p>0x7fffffffu-JP_BYTES-192)return JP_ALLOC;
        jp_input[i]=(p+127)&~63u;
        *U(jp_input[i]-4)=0xbeef6210;
        *U(jp_input[i]+JP_BYTES)=0xbeef6211;
    }
    if(!jp_movie()||raw_lv_is_enabled())return JP_MODE;
    for(unsigned i=0;i<2;i++){
        unsigned before=raw_5d4_write_completions();
        if(!jp_movie()||raw_lv_is_enabled())return JP_MODE;
        raw_lv_request();
        msleep(350);
        int valid=1;
        if(jp_movie() && raw_lv_is_enabled() &&
           ((ram(0xd92410)==0x03751270&&ram(0xda324c)==0x120)||
            (ram(0xd92410)==0x08a41d0a&&ram(0xda324c)==32))){
            PauseLiveView();
            msleep(500);
            valid=lv_paused && ResumeLiveView();
            if(valid)msleep(1500);
        }
        valid=valid && jp_geometry() && jp_moving();
        raw_lv_release();
        msleep(350);
        if(!valid || !jp_idle_source())return JP_MODE;
        int channel=-1;
        if(hpcopy_reserve(&channel))return JP_CHANNEL;
        int result=jp_stage(jp_input[i],channel,&jp_frames[i],before,i?&jp_frames[0]:NULL);
        if(hpcopy_release(channel))return JP_RELEASE;
        if(*U(jp_input[i]-4)!=0xbeef6210 || *U(jp_input[i]+JP_BYTES)!=0xbeef6211)
            return JP_GUARD;
        if(result!=JP_OK)return result;
    }
    return JP_OK;
}
#endif
#endif
