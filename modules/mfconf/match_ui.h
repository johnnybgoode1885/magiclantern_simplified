#include "match.h"
#include "photo_grid.h"
static int photo_pattern;
static struct photo_grid grid;
static struct menu_entry grid_menu[] = {{
    .name = "Photo grid", .priv = &photo_pattern, .max = 3,
    .choices = CHOICES("OFF","Thirds","Golden ratio","Crosshair"),
    .help = "Dotted guides for normal 3:2 photo Live View on the LCD.",
}};

static void grid_poll(void)
{
    if (gui_menu_shown()) return;
    if (!photo_pattern && !grid.mode) return;
    unsigned mode=photo_pattern && can_draw() && LV_NON_PAUSED && !hdmi_code &&
        !is_movie_mode() && !RECORDING && lv_dispsize==1 && !get_halfshutter_pressed()
        ? photo_pattern : 0;
    if ((mode || grid.mode) && grid_paint(&grid,bmp_vram(),BMPPITCH,mode,COLOR_CYAN))
        ml_refresh_display_needed=1;
}

static int reference_ev, have_reference, speed_index=2, cap_index=3;
static int match_ready(void)
{
    return bracket_ready() && lens_info.raw_aperture && lens_info.raw_iso>=72 &&
           lens_info.raw_iso<=139;
}
static int current_ev8(void)
{
    return settings_ev8(lens_info.raw_shutter,lens_info.raw_aperture,lens_info.raw_iso);
}
static MENU_SELECT_FUNC(match_save)
{
    if (match_ready() && !get_halfshutter_pressed())
    {
        reference_ev=current_ev8();
        have_reference=1;
    }
}

static MENU_UPDATE_FUNC(match_reference)
{
    if (!match_ready()) { MENU_SET_VALUE("M, fixed ISO, Av"); return; }
    if (!have_reference) { MENU_SET_VALUE("Press SET"); return; }
    int v=reference_ev;
    int tenths=((v<0 ? -v : v)*10+4)/8;
    MENU_SET_VALUE("%s%d.%d EV100",v<0 ? "-" : "",tenths/10,tenths%10);
}
static struct menu_entry match_rows[];
static MENU_UPDATE_FUNC(match_result)
{
    if (!match_ready() || !have_reference) { MENU_SET_VALUE("--"); return; }
    int delta=reference_ev-current_ev8();
    if (entry==&match_rows[1])
    {
        int tenths=((delta<0 ? -delta : delta)*10+4)/8;
        MENU_SET_VALUE("%s%d.%d EV",delta<0 ? "-" : "+",tenths/10,tenths%10);
    }
    else if (entry==&match_rows[2])
    {
        int tv=lens_info.raw_shutter+delta;
        if (tv<16 || tv>160) MENU_SET_VALUE("Outside range");
        else MENU_SET_VALUE("~%s",lens_format_shutter(round_shutter(tv,16)));
    }
    else
    {
        int iso=match_iso(lens_info.raw_iso-delta);
        if (!iso) MENU_SET_VALUE("Outside range");
        else MENU_SET_VALUE("~ISO %d",iso==139 ? 32000 : raw2iso(iso));
    }
}

static MENU_UPDATE_FUNC(speed_result)
{
    if (!match_ready()) { MENU_SET_VALUE("M, fixed ISO, Av"); return; }
    struct speed_plan p=speed_for(lens_info.raw_shutter,lens_info.raw_iso,
                                   96+8*speed_index,96+8*cap_index);
    if (p.over) MENU_SET_VALUE("Over ISO cap");
    else MENU_SET_VALUE("~%s ISO %d",lens_format_shutter(p.tv),raw2iso(p.iso));
}

static struct menu_entry match_rows[] = {
    { .name="Save exposure", .select=match_save, .update=match_reference,
      .help="SET stores exposure settings in photo M. ISO 100 to 32000." },
    { .name="Change", .update=match_result, .icon_type=IT_ALWAYS_ON,
      .help="Positive means brighter than saved at the same light level." },
    { .name="Match shutter", .update=match_result, .icon_type=IT_ALWAYS_ON,
      .help="To restore exposure, change only shutter to this value." },
    { .name="Match ISO", .update=match_result, .icon_type=IT_ALWAYS_ON,
      .help="Alternatively, leave shutter alone and set this ISO." },
    MENU_EOL,
};
static struct menu_entry match_menu[] = {
    { .name="Exposure match", .children=match_rows, .icon_type=IT_ALWAYS_ON,
      .help="Q to compare manual settings. No scene metering or writes." },
    { .name="Motion freeze", .icon_type=IT_ALWAYS_ON,
      .help="Q for a faster shutter and matching ISO at fixed aperture.",
      .children=(struct menu_entry[]){
        { .name="Shutter floor", .priv=&speed_index, .max=7,
          .choices=CHOICES("1/30","1/60","1/125","1/250","1/500","1/1000","1/2000","1/4000") },
        { .name="ISO ceiling", .priv=&cap_index, .max=5,
          .choices=CHOICES("800","1600","3200","6400","12800","25600") },
        { .name="Suggested", .update=speed_result, .icon_type=IT_ALWAYS_ON,
          .help="Set both by hand. Open the aperture if above the cap." },
        MENU_EOL,
      }},
};
