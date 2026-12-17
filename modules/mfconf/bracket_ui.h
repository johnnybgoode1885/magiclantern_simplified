#include "bracket.h"

static int bracket_step;
static struct { unsigned tv, av, iso; } bracket_base;

static int bracket_ready(void)
{
    return shooting_mode == SHOOTMODE_M && !is_movie_mode() && NOT_RECORDING &&
           lens_info.raw_iso && lens_info.raw_shutter >= SHUTTER_30s &&
           lens_info.raw_shutter <= SHUTTER_1_8000;
}

static MENU_SELECT_FUNC(bracket_store)
{
    if (!bracket_ready() || get_halfshutter_pressed()) return;
    bracket_base.tv = lens_info.raw_shutter;
    bracket_base.av = lens_info.raw_aperture;
    bracket_base.iso = lens_info.raw_iso;
}

static MENU_UPDATE_FUNC(bracket_center)
{
    if (!bracket_ready())
    {
        MENU_SET_VALUE("Photo M, fixed ISO");
        return;
    }
    if (bracket_base.tv) MENU_SET_VALUE("%s", lens_format_shutter(bracket_base.tv));
    else MENU_SET_VALUE("Press SET");
    MENU_SET_RINFO("Now %s", lens_format_shutter(lens_info.raw_shutter));
}

static struct menu_entry bracket_rows[];
static MENU_UPDATE_FUNC(bracket_show)
{
    int pair = entry == &bracket_rows[2] ? 1 : entry == &bracket_rows[3] ? 2 : 3;
    int ev = pair * (bracket_step + 1);
    if (!bracket_ready() || !bracket_base.tv)
    {
        MENU_SET_VALUE("--");
        return;
    }
    if (lens_info.raw_iso != bracket_base.iso || lens_info.raw_aperture != bracket_base.av)
    {
        MENU_SET_VALUE("ISO or Av changed");
        return;
    }
    struct bracket_pair p = bracket_targets(bracket_base.tv,ev);
    if (!p.dark)
    {
        MENU_SET_VALUE("+/-%d EV exceeds range", ev);
        return;
    }
    /* lens_format_shutter returns a shared static buffer. */
    char dark[16];
    snprintf(dark,sizeof(dark),"%s",lens_format_shutter(p.dark));
    MENU_SET_VALUE("+/-%d EV  %s  %s",ev,dark,lens_format_shutter(p.bright));
    if (lens_info.raw_shutter == p.dark) MENU_SET_RINFO("At -%d EV",ev);
    if (lens_info.raw_shutter == p.bright) MENU_SET_RINFO("At +%d EV",ev);
}

static struct menu_entry bracket_rows[] = {
    { .name = "Store center", .select = bracket_store, .update = bracket_center,
      .help = "Photo M, fixed ISO. Release half-press and SET to save Tv." },
    { .name = "EV spacing", .priv = &bracket_step, .max = 1,
      .choices = CHOICES("1 EV", "2 EV") },
    { .name = "Pair 1", .update = bracket_show, .icon_type = IT_ALWAYS_ON,
      .help = "Dark then bright shutter. Add to center for 3 shots." },
    { .name = "Pair 2", .update = bracket_show, .icon_type = IT_ALWAYS_ON,
      .help = "Add to center and pair 1 for 5 shots." },
    { .name = "Pair 3", .update = bracket_show, .icon_type = IT_ALWAYS_ON,
      .help = "Add to center and pairs 1 and 2 for 7 shots." },
    MENU_EOL,
};

static struct menu_entry bracket_menu[] = {{
    .name = "HDR shot plan", .children = bracket_rows, .icon_type = IT_ALWAYS_ON,
    .help = "Q to plan manual brackets. Set shutter and shoot by hand.",
    .help2 = "Keep ISO, aperture and lighting fixed. Disable Canon AEB.",
}};
