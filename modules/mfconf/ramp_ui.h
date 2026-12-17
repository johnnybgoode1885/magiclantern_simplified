#include "ramp.h"
static int ramp_start,ramp_middle,ramp_end,ramp_progress,ramp_source;
static int ramp_tv,ramp_iso,ramp_av;
static MENU_SELECT_FUNC(ramp_save)
{
    if (!match_ready() || get_halfshutter_pressed()) return;
    ramp_tv=lens_info.raw_shutter;
    ramp_av=lens_info.raw_aperture;
    ramp_iso=lens_info.raw_iso;
}
static MENU_UPDATE_FUNC(ramp_target)
{
    if (!match_ready()) { MENU_SET_VALUE("Photo M, fixed ISO"); return; }
    if (!ramp_iso) { MENU_SET_VALUE("Store base"); return; }
    if (ramp_av!=lens_info.raw_aperture) { MENU_SET_VALUE("Aperture changed"); return; }
    unsigned pos=ramp_progress,total=101;
    if (ramp_source)
    {
        if (sequence.state!=SEQ_ACTIVE || sequence.count>=sequence.goal || sequence.goal<2)
        { MENU_SET_VALUE("Start sequence"); return; }
        pos=sequence.count;
        total=sequence.goal;
    }
    int ev=ramp_ev8(ramp_start,ramp_middle,ramp_end,pos,total);
    int tv=ramp_tv-ev,iso=match_iso(ramp_iso+ev);
    if (ramp_source==2 || ramp_source==0)
    {
        if (tv<16 || tv>160) { MENU_SET_VALUE("Shutter limit"); return; }
        MENU_SET_VALUE("%s ISO %d",lens_format_shutter(round_shutter(tv,16)),
                       ramp_iso==139 ? 32000 : raw2iso(ramp_iso));
    }
    else if (!iso) MENU_SET_VALUE("ISO limit");
    else MENU_SET_VALUE("%s ISO %d",lens_format_shutter(ramp_tv),iso==139 ? 32000 : raw2iso(iso));
}
static struct menu_entry ramp_menu[]={{
    .name="Exposure ramp", .priv=&ramp_source, .max=2,
    .choices=CHOICES("Preview Tv","Sequence ISO","Sequence Tv"),
    .help="Q for next shot target. Set manually at fixed aperture.",
    .help2="Follow the photo sequence counter or preview by percent.",
    .children=(struct menu_entry[]){
        {.name="Store base", .select=ramp_save, .help="SET in photo M with fixed ISO. Keep aperture fixed."},
        {.name="Start (1/3 EV)", .priv=&ramp_start, .min=-18, .max=18},
        {.name="Middle (1/3 EV)", .priv=&ramp_middle, .min=-18, .max=18},
        {.name="End (1/3 EV)", .priv=&ramp_end, .min=-18, .max=18},
        {.name="Preview position", .priv=&ramp_progress, .max=100, .unit=UNIT_PERCENT},
        {.name="Target", .update=ramp_target, .help="Positive adds exposure. No shutter or ISO writes."},
        MENU_EOL
    }
}};
