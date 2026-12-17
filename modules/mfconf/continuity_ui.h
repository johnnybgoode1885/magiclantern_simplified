#include "continuity.h"

/* Same reported fields as the ML movie log. Independent, RAM-only
 * references for still and movie Live View. */
static struct continuity continuity_slots[2];

static struct continuity continuity_read(void)
{
    return (struct continuity){lens_info.wb_mode,lens_info.kelvin,
        lens_info.wbs_gm,lens_info.wbs_ba,lens_info.focal_len,
        lens_info.aperture,lens_info.raw_shutter,lens_info.raw_iso};
}

static int continuity_ready(void)
{
    return lv && NOT_RECORDING && !get_halfshutter_pressed() &&
        lens_info.raw_shutter>=SHUTTER_30s && lens_info.raw_shutter<=SHUTTER_1_8000;
}

static MENU_SELECT_FUNC(continuity_save)
{
    if (continuity_ready()) continuity_slots[!!is_movie_mode()]=continuity_read();
}

static struct menu_entry continuity_rows[];
static MENU_UPDATE_FUNC(continuity_display)
{
    int movie=!!is_movie_mode();
    struct continuity target=continuity_slots[movie];
    if (!continuity_ready()) { MENU_SET_VALUE("Idle LV required"); return; }
    if (!target.tv) { MENU_SET_VALUE("%s SET to save",movie?"Movie":"Photo"); return; }
    unsigned diff=continuity_diff(target,continuity_read());
    if (entry->name==continuity_rows[0].name)
    {
        int count=0;
        for (;diff;diff>>=1) count+=diff&1;
        MENU_SET_VALUE("%s: %d changed",movie?"Movie":"Photo",count);
        return;
    }
    int row=1;
    while (row<=6 && continuity_rows[row].name!=entry->name) row++;
    switch (row)
    {
        case 1:
        {
            static const char *const names[]={"Auto","Sun","Cloud","Tungsten","Fluor","Flash","Custom"};
            if (target.wb==9 && target.kelvin) MENU_SET_VALUE("%uK",target.kelvin);
            else if (target.wb<7) MENU_SET_VALUE("%s",names[target.wb]);
            else if (target.wb==8) MENU_SET_VALUE("Shade");
            else MENU_SET_VALUE("WB mode %u",target.wb);
            break;
        }
        case 2:
            MENU_SET_VALUE("%s%d %s%d",target.ba<0?"B":"A",ABS(target.ba),
                           target.gm<0?"M":"G",ABS(target.gm));
            break;
        case 3:
            if (target.focal) MENU_SET_VALUE("%u mm",target.focal);
            else MENU_SET_VALUE("--");
            break;
        case 4:
            if (target.aperture) MENU_SET_VALUE("f/%u.%u",target.aperture/10,target.aperture%10);
            else MENU_SET_VALUE("--");
            break;
        case 5: MENU_SET_VALUE("%s",lens_format_shutter(target.tv)); break;
        case 6:
            if (target.iso) MENU_SET_VALUE("ISO %d",target.iso==139?32000:raw2iso(target.iso));
            else MENU_SET_VALUE("Auto ISO");
            break;
        default: return;
    }
    if (diff & (1u<<(row-1))) MENU_SET_RINFO("Changed");
}

static struct menu_entry continuity_rows[]={
    { .name="Save reference", .select=continuity_save, .update=continuity_display,
      .help="SET replaces this mode's reference until power off." },
    { .name="Target WB", .update=continuity_display,
      .help="Compares mode and Kelvin. Auto and Custom compare mode only." },
    { .name="Target WB shift", .update=continuity_display },
    { .name="Target focal length", .update=continuity_display },
    { .name="Target aperture", .update=continuity_display },
    { .name="Target shutter", .update=continuity_display },
    { .name="Target ISO", .update=continuity_display },
    MENU_EOL
};
static struct menu_entry continuity_menu[]={{
    .name="Shot continuity", .children=continuity_rows, .icon_type=IT_ALWAYS_ON,
    .help="Q to compare saved photo or movie Live View settings.",
    .help2="Changed flags show which settings to restore by hand.",
}};
