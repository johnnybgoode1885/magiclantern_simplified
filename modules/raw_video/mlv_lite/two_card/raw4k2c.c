/* 5D4 1.3.3: RAW video 2304 x 1296, 14 bit, 25 fps, uncompressed, on both cards at once. Movie menu, then Canon's record button.
 * Needs movie mode at 4K 25p, photo quality RAW, Movie Servo AF off. No sound. RAM only.
 */
#ifndef MOCK_PHASE
#include "module.h"
#include "menu.h"
#include "config.h"
#include "bmp.h"
#include "gui-common.h"
#include "notify_box.h"
#include "powersave.h"
#include "property.h"
extern int task_create_optional(const char *, uint32_t, uint32_t, void (*)(void *), void *);
#endif
enum { IDLE, STARTS, RUNS, SAVES };
static volatile int status;
static void draw_take(unsigned s);
#define DRAW_TAKE(s) draw_take(s)
#include "engine.h"

enum { REC=0x1e, LINE_X=40, LINE_Y=36 }; /* BGMT_REC, as in mlv_lite_5d4.c */
#ifdef MOCK_PHASE
static int raw_5d4_two_card;
static int recorder_busy;
#define mlv_lite_5d4_busy() recorder_busy
#else
extern int raw_5d4_two_card;
extern int mlv_lite_5d4_busy(void);
#endif
#ifndef MOCK_PHASE
extern int continuous_af_movie;
#endif
static unsigned last_error;
static unsigned generation;
static char completed[sizeof(lname)];

/* The USB service can correlate a start with its own completed take.
 * A refusal, a recording in progress or a failed save never returns an old path. */
unsigned raw4k2c_last_clip(char *path, unsigned cap)
{
    uint32_t irq = WIDE_LOCK();
    unsigned g = generation;
    if (path && cap) {
        size_t n = strlen(completed);
        if (n < cap) memcpy(path, completed, n + 1);
        else path[0] = 0;
    }
    WIDE_UNLOCK(irq);
    return g;
}
static char last_take[60]="none";

static const char *reason(unsigned e)
{
    switch(e){
    case 20: return "not in idle 4K 25p Live View";
    case 25: return "no memory";
    case 47: return "shutter too slow, use 1/30 or faster";
    case 52: return "no photo memory, set quality to RAW";
    case 61: return "a card hangs, restart the camera";
    case 62: return "CF missing or full";
    case 63: return "SD missing or full";
    case 64: return "no free file name";
    case 65: return "no frame saved";
    case 66: return "a card failed, take is cut short";
    case 67: return "card full, take saved";
    case 68: return "Live View stopped, take saved";
    default: return "failed";
    }
}
static void line(int red,const char *s)
{
    if(gui_menu_shown())return;
    bmp_fill(red?COLOR_RED:COLOR_BLACK,LINE_X,LINE_Y,640,28);
    bmp_printf(FONT(FONT_MED_LARGE,COLOR_WHITE,red?COLOR_RED:COLOR_BLACK),LINE_X+8,LINE_Y,"%s",s);
}
static void draw_take(unsigned s)
{
    char t[60];
    snprintf(t,sizeof(t),"RAW 2304x1296 %d:%02d  lost %d",s/60,s%60,lnoslot+lnocell+llate+ldma);
    line(1,t);
}
static void write_log(unsigned error)
{
    FILE *f=FIO_CreateFileOrAppend("ML/LOGS/RAW4K2C.LOG");
    if(!f)return;
    my_fprintf(f,"%s status %d ms %d frames %d cf %d sd %d files %d no_slot %d no_cell %d late %d dma %d cells %d least_free %d cut_max_us %d write_max_us %d %d slow_writes %d %d fail %d %d start_ms %d pinned %d\n",
        lname+9,error,ltaken/1000,lput,split.lane[0].frames,split.lane[1].frames,lparts,lnoslot,lnocell,llate,ldma,split.count,llow,lcutmax,
        split.lane[0].max_us,split.lane[1].max_us,split.lane[0].stalls,split.lane[1].stalls,split.lane[0].failed,split.lane[1].failed,(lready-lpress)/1000,pinned);
    FIO_CloseFile(f);
}
static void take_task(void *arg)
{
    unsigned lost;
    lput=lnoslot=lnocell=llate=ldma=ltaken=lparts=0;lready=lpress;
    memset(&split,0,sizeof(split));
    powersave_prohibit();
    line(0,"RAW starts, do not touch the camera");
    unsigned e=cards_ready();
    if(!e)e=take();
    last_error=e;
    lost=lnoslot+lnocell+llate+ldma;
    snprintf(last_take,sizeof(last_take),"%s: %d frames, %d lost",lname+9,split.lane[0].frames+split.lane[1].frames,lost);
    if (!e && !pinned && !ltasks && (split.lane[0].frames || split.lane[1].frames)) {
        uint32_t irq = WIDE_LOCK();
        memcpy(completed, lname, sizeof(completed));
        WIDE_UNLOCK(irq);
    }
    set_recording_custom(CUSTOM_RECORDING_NOT_RECORDING);
    if(lput)write_log(e);
    powersave_permit();
    if(pinned)NotifyBox(20000,"RAW %d: %s. Restart the camera.",e,reason(e));
    else if(e)NotifyBox(8000,"RAW %d: %s",e,reason(e));
    else if(lost)NotifyBox(5000,"RAW saved, %d frames lost",lost);
    else NotifyBox(3000,"RAW saved");
    redraw();
    status=IDLE;
}
static const char *blocked(void)
{
    if(pinned||ltasks||suite)return "restart the camera first";
    if(video_mode_fps!=25||video_mode_resolution!=3||video_mode_crop)return "set movie size to 4K 25p";
    if(lv_dispsize!=1)return "leave the magnified view";
    if(continuous_af_movie)return "turn Movie Servo AF off";
    if(pic_quality!=PICQ_RAW)return "set photo quality to RAW";
    if(mlv_lite_5d4_busy())return "wait for RAW save";
    if(get_config_var("raw.video.enabled"))return "turn RAW video off first";
    if(raw_lv_is_enabled())return "turn RAW video and RAW overlays off";
    return 0;
}
unsigned int raw4k2c_key(unsigned int raw)
{
    int p=((struct event *)(uintptr_t)raw)->param;
    if(status!=IDLE){
        if(p==REC){lask=1;return 0;}
        /* Menu, Play, zoom or the wheels would restart or leave Live View under the take. Canon's internal events pass. */
        return !module_translate_key(p,MODULE_KEY_PORTABLE);
    }
    if(!raw_5d4_two_card||p!=REC||video_mode_resolution!=3||!lv||lv_paused||!is_movie_mode()||gui_menu_shown()||gui_state!=0||RECORDING)return 1;
    const char *why=blocked();
    if(why){NotifyBox(4000,"4K RAW: %s",why);return 0;}
    lask=0;status=STARTS;lpress=us();
    uint32_t irq = WIDE_LOCK();
    completed[0] = 0;
    if (!++generation) generation = 1;
    WIDE_UNLOCK(irq);
    set_recording_custom(CUSTOM_RECORDING_RAW);
    if (!task_create_optional("raw4k2c",0x1c,0x4000,take_task,0)) {
        set_recording_custom(CUSTOM_RECORDING_NOT_RECORDING);
        status=IDLE;
        NotifyBox(4000, "RAW: no task slot");
    }
    return 0;
}
#ifndef MOCK_PHASE
static MENU_UPDATE_FUNC(show_state)
{
    const char *why=blocked();
    if(raw_5d4_two_card&&why)MENU_SET_WARNING(MENU_WARN_NOT_WORKING,"To record: %s.",why);
    else MENU_SET_WARNING(MENU_WARN_INFO,"Last take: %s.",last_take);
}
static struct menu_entry menu[]={{
    .name="Two-card RAW",
    .priv=&raw_5d4_two_card,
    .max=1,
    .update=show_state,
    .depends_on=DEP_MOVIE_MODE,
    .help="Record button: 2304x1296 14-bit 25p on CF and SD together, no sound.",
    .help2="Copy both RAW4K folders into one folder on the computer.",
}};
void raw4k2c_menu(void)
{
    menu_add("Movie", menu, COUNT(menu));
}
#endif
