#include "cine_ei.h"

/* Volatile session settings only. No ISO, exposure, panel or file setter. */
static int ei_mode, ei_step=EI_ZERO;
static struct ei_overlay *ei_layer;
static uint32_t ei_tick;
static int ei_visible, ei_no_memory;

static unsigned ei_manual_iso(void)
{
    return lens_info.raw_iso>=72 && lens_info.raw_iso<=139 ? lens_info.iso : 0;
}

static MENU_UPDATE_FUNC(ei_status)
{
    unsigned iso=ei_manual_iso(), rated=ei_rating(iso,ei_step);
    if (!rated) MENU_SET_VALUE("Fixed ISO required");
    else MENU_SET_VALUE("ISO %u > EI %u",iso,rated);
    if (ei_no_memory) MENU_SET_RINFO("No memory");
    else if (!angle_normal() || video_mode_resolution || planned_fps()!=25000)
        MENU_SET_RINFO("FHD25 Movie M");
    else if (RECORDING) MENU_SET_RINFO("REC hold");
    else if (!(get_config_var("5d4.scopes")&1)) MENU_SET_RINFO("Global Draw off");
}

static struct menu_entry ei_menu[]={{
    .name="Cine EI", .priv=&ei_mode, .max=EI_WARN,
    .choices=CHOICES("OFF","Color","Luma","Warnings"),
    .help="Compare ISO and rated EI. Q adjusts monitor gain.",
    .help2="Global Draw, FHD25 Movie M, fixed ISO, idle LCD at 1x.",
    .children=(struct menu_entry[]){
        { .name="Monitor gain", .priv=&ei_step, .max=EI_MAX,
          .choices=CHOICES("-3 EV","-2 2/3 EV","-2 1/3 EV","-2 EV","-1 2/3 EV",
            "-1 1/3 EV","-1 EV","-2/3 EV","-1/3 EV","0 EV","+1/3 EV",
            "+2/3 EV","+1 EV","+1 1/3 EV","+1 2/3 EV","+2 EV","+2 1/3 EV",
            "+2 2/3 EV","+3 EV"),
          .help="Right preview only. +1 EV doubles the rated EI.",
          .help2="Leaves camera exposure, RAW and recording unchanged." },
        { .name="Monitor rating", .update=ei_status, .icon_type=IT_ALWAYS_ON,
          .help="Based on manual ISO. Half-press hides the comparison.",
          .help2="Red/blue: LCD white/black. Yellow: EI-only white." },
        MENU_EOL,
    }
}};

static int ei_ready(void)
{
    return ei_mode>=EI_COLOR && ei_mode<=EI_WARN && angle_normal() &&
        video_mode_resolution==0 && planned_fps()==25000 && lv_dispsize==1 &&
        !ml_shutdown_requested && !hdmi_code && NOT_RECORDING && can_draw() &&
        !get_halfshutter_pressed() && !lens_info.job_state && !sensor_cleaning &&
        (!angle_raw_busy || !angle_raw_busy()) && zebra_should_run();
}

static void ei_hide(void)
{
    if (!ei_visible) return;
    BMP_LOCK(
        uint8_t *dst=bmp_vram();
        if (dst)
        {
            if (ei_paint(ei_layer,dst,BMPPITCH,0)) ml_refresh_display_needed=1;
            ei_visible=0;
        }
    )
}

static void ei_release(void)
{
    ei_hide();
    if (ei_layer) { free(ei_layer); ei_layer=0; }
    ei_visible=0;
    ei_no_memory=0;
}

static void ei_poll(void)
{
    if (!ei_mode) { if (ei_layer || ei_no_memory) ei_release(); return; }
    unsigned iso=ei_manual_iso(), step=ei_step, mode=ei_mode;
    if (!ei_ready() || !ei_rating(iso,step))
    {
        ei_hide();
        if (RECORDING || !lv || ml_shutdown_requested) ei_release();
        return;
    }
    uint32_t now=get_ms_clock();
    if (now-ei_tick<(ei_no_memory ? 2000u : 160u)) return;
    ei_tick=now;
    if (!ei_layer)
    {
        ei_layer=malloc(sizeof(*ei_layer));
        ei_no_memory=!ei_layer;
        if (!ei_layer) return;
        memset(ei_layer->owned,0,sizeof(ei_layer->owned));
    }

    /* Borrow the current completed Imac frame for this poll only. Stage
     * everything before the lock and reject a rotated or late sample. */
    uint32_t start=get_us_clock();
    struct vram_info *vr=get_yuv422_vram();
    const void *src=vr ? vr->vram : 0;
    if (!src || src!=get_lcd_422_buf() ||
        !ei_render(ei_layer->next,src,vr->width,vr->height,vr->pitch,iso,step,mode))
    {
        ei_hide();
        return;
    }
    BMP_LOCK(
        uint8_t *dst=bmp_vram();
        int show=dst && ei_ready() && iso==ei_manual_iso() && step==(unsigned)ei_step &&
            mode==(unsigned)ei_mode && src==get_lcd_422_buf() &&
            (uint32_t)get_us_clock()-start<40000;
        if (ei_paint(ei_layer,dst,BMPPITCH,show)) ml_refresh_display_needed=1;
        if (dst) ei_visible=show;
    )
}
