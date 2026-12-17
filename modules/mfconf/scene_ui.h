#include "scene_watch.h"
#include "series_cue.h"

static struct scene_watch scene;
static struct scene_grid scene_input;
static int scene_enabled,scene_zone,scene_limit=8,scene_hold=1,series_overlay;
static volatile int scene_clear;
static int scene_drawn;
static uint32_t scene_poll_ms;

static MENU_SELECT_FUNC(scene_reset) { scene_clear=1; }
static MENU_UPDATE_FUNC(scene_counts)
{
    MENU_SET_VALUE("%u events",scene.events);
    MENU_SET_RINFO("Max %u Y %u",scene.worst,scene.light_peak);
}
static MENU_UPDATE_FUNC(scene_best)
{
    MENU_SET_VALUE("%u.%u s",scene.longest/1000,scene.longest/100%10);
}

static struct menu_entry scene_menu[]={{
    .name="Scene watch", .priv=&scene_enabled, .max=1,
    .help="FHD or DCI 25p standby. Watch changes on the LCD.",
    .help2="Q for motion, light and steady checks. No auto release.",
    .children=(struct menu_entry[]){
        { .name="Motion zone", .priv=&scene_zone, .max=9,
          .choices=CHOICES("All","Upper left","Upper","Upper right","Left",
                           "Center","Right","Lower left","Lower","Lower right"),
          .help="Nine regions in reading order. Brightness is global." },
        { .name="Change threshold", .priv=&scene_limit, .min=1, .max=100,
          .help="Mean luma difference. Higher ignores smaller changes." },
        { .name="Steady time (s)", .priv=&scene_hold, .min=1, .max=10,
          .help="Time below both limits. Check focus separately." },
        { .name="Change events", .update=scene_counts, .icon_type=IT_ALWAYS_ON,
          .help="Bursts since reset. Max motion and global luma change." },
        { .name="Longest steady", .update=scene_best, .icon_type=IT_ALWAYS_ON,
          .help="Longest continuous quiet period across all settings." },
        { .name="Clear history", .select=scene_reset },
        MENU_EOL,
    }
}};

static struct menu_entry cue_menu[]={{
    .name="Sequence cues", .priv=&series_overlay, .max=1,
    .help="Photo LV. Show Photo sequence progress and next target.",
    .help2="Countdown from last file report. Late can mean delayed data.",
}};

static void scene_erase(void)
{
    if (scene_drawn && can_draw()) bmp_fill(COLOR_EMPTY,140,382,440,30);
    scene_drawn=0;
}

static void draw_sequence_cue(uint32_t now)
{
    char info[32];
    struct series_cue c=cue_at(&sequence,&review,now);
    if (sequence.state==SEQ_GAP) snprintf(info,sizeof(info),"File number gap");
    else if (sequence.state==SEQ_CHANGED) snprintf(info,sizeof(info),"Card/folder changed");
    else if (sequence.state==SEQ_NO_DATA) snprintf(info,sizeof(info),"No file counter");
    else if (sequence.state==SEQ_PAUSED) snprintf(info,sizeof(info),"Mode changed");
    else if (sequence.state==SEQ_DONE && !c.next) snprintf(info,sizeof(info),"Count reached");
    else if (c.next)
    {
        if (sequence.state==SEQ_DONE)
            snprintf(info,sizeof(info),"%u missing: %s",c.missing,lens_format_shutter(c.next));
        else if (lens_info.raw_iso!=review.iso || lens_info.raw_aperture!=review.av)
            snprintf(info,sizeof(info),"Restore ISO/Av");
        else snprintf(info,sizeof(info),"%s %s",lens_info.raw_shutter==c.next?"Ready":"Next",
                      lens_format_shutter(c.next));
    }
    else if (!sequence.interval_ms) snprintf(info,sizeof(info),"No HDR target");
    else if (!sequence.count) snprintf(info,sizeof(info),"Awaiting first");
    else snprintf(info,sizeof(info),"%s %u.%u s",c.late?"Late":"Next",c.tenths/10,c.tenths%10);
    bmp_fill(COLOR_BLACK,140,382,440,30);
    bmp_printf(FONT_SMALL,144,384,"%u/%u %s",sequence.count,sequence.goal,info);
    unsigned width=sequence.goal ? 432*sequence.count/sequence.goal : 0;
    int warn=c.late || (sequence.state!=SEQ_ACTIVE && (sequence.state!=SEQ_DONE || c.next));
    if (width) bmp_fill(warn ? COLOR_RED : COLOR_CYAN,
                        144,406,width,3);
}

static void draw_scene_watch(void)
{
    const char *state=scene.active==3 ? "Both" : scene.active==2 ? "Light" :
        scene.active ? "Motion" : scene.steady_ms>=1000u*scene_hold ? "Steady" : "Wait";
    bmp_fill(COLOR_BLACK,140,382,440,30);
    for (int i=0;i<9;i++)
    {
        int ink=scene.motion[i]>=scene.threshold ? COLOR_RED :
                !scene.zone || scene.zone==(unsigned)i+1 ? COLOR_CYAN : COLOR_WHITE;
        bmp_fill(ink,144+9*(i%3),384+9*(i/3),7,7);
    }
    bmp_printf(FONT_SMALL,180,386,"%s M%u Z%u Y%d %u.%us",state,scene.peak,
               scene.hot,scene.change,scene.steady_ms/1000,scene.steady_ms/100%10);
}

static void scene_poll(void)
{
    if (scene_clear) { scene=(struct scene_watch){0}; scene_clear=0; }
    if (!scene_enabled && !series_overlay && !scene_drawn && !scene.height) return;
    int movie=is_movie_mode();
    int show=can_draw() && LV_NON_PAUSED && !hdmi_code && lv_dispsize==1 &&
             !RECORDING && !get_halfshutter_pressed() && bmp_vram();
    if (!show || !movie || !scene_enabled) scene.height=0;
    if (!show || !(movie ? scene_enabled : series_overlay && sequence.state!=SEQ_IDLE))
    { scene_erase(); return; }
    uint32_t now=get_ms_clock();
    if (now-scene_poll_ms<100) return;
    scene_poll_ms=now;
    if (movie)
    {
        struct vram_info *vr=get_yuv422_vram();
        const void *src=vr ? vr->vram : 0;
        unsigned h=vr ? vr->height : 0;
        uint32_t start=get_us_clock();
        if (!src || !scene_read(&scene_input,src,vr->width,h,vr->pitch) ||
            get_lcd_422_buf()!=src || (uint32_t)get_us_clock()-start>=8000)
        {
            scene.height=0;
            scene_erase();
            return;
        }
        if (!scene_note(&scene,&scene_input,h,scene_zone,scene_limit,now))
        {
            if (!scene.valid || now-scene.tick>=250) scene_erase();
            return;
        }
        draw_scene_watch();
    }
    else draw_sequence_cue(now);
    scene_drawn=1;
}
