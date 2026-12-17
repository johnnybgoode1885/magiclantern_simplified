#include "shot_math.h"

static int nd_half = 20, interval_sec = 5, window_min = 30, playback_index = 1;
static unsigned nd_tv, nd_iso, nd_av;

static uint64_t shutter_duration(unsigned tv, unsigned half_ev)
{
    if (tv < SHUTTER_30s || tv > SHUTTER_1_8000) return 0;
    return nd_duration_us(tv,values_shutter[tv-15],half_ev);
}

static MENU_SELECT_FUNC(nd_save)
{
    if (!bracket_ready() || get_halfshutter_pressed()) return;
    nd_tv = lens_info.raw_shutter;
    nd_av = lens_info.raw_aperture;
    nd_iso = lens_info.raw_iso;
}

static MENU_UPDATE_FUNC(nd_reference)
{
    if (nd_tv) MENU_SET_VALUE("%s",lens_format_shutter(nd_tv));
    else MENU_SET_VALUE("Press SET");
    if (!bracket_ready()) MENU_SET_RINFO("Photo M, fixed ISO");
    else MENU_SET_RINFO("Now %s",lens_format_shutter(lens_info.raw_shutter));
}

static MENU_UPDATE_FUNC(nd_stops)
{
    MENU_SET_VALUE("%d.%d EV",nd_half/2,nd_half%2*5);
}

static MENU_UPDATE_FUNC(nd_result)
{
    uint64_t us = shutter_duration(nd_tv,nd_half);
    if (!us) MENU_SET_VALUE("Store reference");
    else if (is_movie_mode() || RECORDING) MENU_SET_VALUE("Photo only");
    else if (nd_iso != lens_info.raw_iso || nd_av != lens_info.raw_aperture)
        MENU_SET_VALUE("ISO or Av changed");
    else if (us < 100000) MENU_SET_VALUE("~1/%u s",(unsigned)((1000000+us/2)/us));
    else if (us <= 30000000)
    {
        unsigned ms = (us+500)/1000;
        MENU_SET_VALUE("%u.%03u s",ms/1000,ms%1000);
    }
    else
    {
        unsigned tenths = (us+50000)/100000;
        MENU_SET_VALUE("Bulb %u.%u s",tenths/10,tenths%10);
    }
}

static unsigned interval_playback_rate(void)
{
    static const unsigned rates[] = {24,25,30,50,60};
    return (unsigned)playback_index < COUNT(rates) ? rates[playback_index] : 25;
}

static MENU_UPDATE_FUNC(interval_result)
{
    unsigned fps = interval_playback_rate();
    struct interval_plan plan = interval_plan_for(interval_sec,window_min*60,fps);
    MENU_SET_VALUE("%u shots, %u.%u s",plan.frames,plan.playback10/10,plan.playback10%10);
}

static MENU_UPDATE_FUNC(interval_check)
{
    uint64_t us = shutter_duration(lens_info.raw_shutter,0);
    if (!us || !bracket_ready()) MENU_SET_VALUE("Use M, fixed ISO");
    else if (us >= (uint64_t)interval_sec*1000000) MENU_SET_VALUE("Shutter too long");
    else
    {
        unsigned spare = (interval_sec*1000000ULL-us)/1000;
        MENU_SET_VALUE("%u.%03u s spare",spare/1000,spare%1000);
        if (!lens_info.wb_mode) MENU_SET_RINFO("Auto WB");
        else if (lens_info.raw_aperture_min && lens_info.raw_aperture > lens_info.raw_aperture_min)
            MENU_SET_RINFO("Stopped down");
        else if (us < 10000) MENU_SET_RINFO("Fast shutter");
    }
}

static struct menu_entry shot_menu[] = {
    { .name = "ND exposure", .icon_type = IT_ALWAYS_ON,
      .help = "Q to calculate shutter time with a neutral density filter.",
      .children = (struct menu_entry[]) {
        { .name = "Save unfiltered", .select = nd_save, .update = nd_reference,
          .help = "SET in photo M with fixed ISO before fitting the filter." },
        { .name = "Filter strength", .priv = &nd_half, .max = 32, .update = nd_stops,
          .help = "Half-stop increments. Use the filter's rated light loss." },
        { .name = "Filtered time", .icon_type = IT_ALWAYS_ON, .update = nd_result,
          .help = "Set manually. Keep the same aperture and ISO." },
        MENU_EOL,
    }},
    { .name = "Timelapse plan", .icon_type = IT_ALWAYS_ON,
      .help = "Q to estimate a sequence. Set Canon's interval timer by hand.",
      .children = (struct menu_entry[]) {
        { .name = "Spacing (s)", .priv = &interval_sec, .min = 1, .max = 3600 },
        { .name = "Window (min)", .priv = &window_min, .min = 1, .max = 1440 },
        { .name = "Playback FPS", .priv = &playback_index, .max = 4,
          .choices = CHOICES("24","25","30","50","60") },
        { .name = "Output length", .update = interval_result, .icon_type = IT_ALWAYS_ON,
          .help = "Start at zero. Excludes a shot exactly at window end." },
        { .name = "Timing check", .update = interval_check, .icon_type = IT_ALWAYS_ON,
          .help = "Time after exposure for readout and writing. Allow margin.",
          .help2 = "Auto WB, fast shutter and iris changes can cause flicker." },
        MENU_EOL,
    }},
};
