#include "ovf_watch.h"
static int watch_on;
static volatile int reset_watch;
static struct ovf_watch watch;

static void watch_poll(void)
{
    if (reset_watch) { watch=(struct ovf_watch){0}; reset_watch=0; }
    if (!watch_on && !watch.active && !watch.armed) return;
    int eligible=watch_on && !lv && !is_movie_mode() && !RECORDING &&
                 !gui_menu_shown() && lens_info.lens_exists;
    int half=eligible && get_halfshutter_pressed();
    ovf_sample(&watch,eligible,half,half && get_focus_confirmation(),
               half ? (uint32_t)get_ms_clock() : 0);
}

static MENU_SELECT_FUNC(watch_clear) { reset_watch=1; }
static MENU_UPDATE_FUNC(watch_time)
{
    if (!watch.locks) MENU_SET_VALUE("--");
    else MENU_SET_VALUE("%u ms",watch.first);
}
static MENU_UPDATE_FUNC(watch_hold)
{
    if (!watch.samples) MENU_SET_VALUE("--");
    else MENU_SET_VALUE("%u ms, %u locks",watch.longest,watch.locks);
}
static MENU_UPDATE_FUNC(watch_ratio)
{
    MENU_SET_VALUE("%u of %u presses",watch.hits,watch.presses);
    if (watch.samples) MENU_SET_RINFO("%u/%u polls",watch.positive,watch.samples);
}
static struct menu_entry watch_menu[] = {{
    .name="OVF focus log", .priv=&watch_on, .max=1,
    .help="Photo viewfinder, electronic lens. Half-press and release.",
    .help2="Q to check Canon focus reports. No AF drive or release.",
    .children=(struct menu_entry[]){
        { .name="First lock", .update=watch_time, .icon_type=IT_ALWAYS_ON,
          .help="Delay from observed half-press to first sustained report." },
        { .name="Longest hold", .update=watch_hold, .icon_type=IT_ALWAYS_ON,
          .help="Two consecutive positive polls qualify. Last press only." },
        { .name="Lock frequency", .update=watch_ratio, .icon_type=IT_ALWAYS_ON,
          .help="Presses with confirmation. This cannot measure sharpness." },
        { .name="Clear focus log", .select=watch_clear },
        MENU_EOL,
    }
}};

static MENU_UPDATE_FUNC(series_targets)
{
    if (!review.step || !review.center) MENU_SET_VALUE("No HDR plan");
    else if (review.outside) MENU_SET_VALUE("Outside range");
    else MENU_SET_VALUE("%u/%u unique",series_covered(&review),review.goal);
}
static MENU_UPDATE_FUNC(series_misses)
{
    if (!review.step || !review.center || review.outside) MENU_SET_VALUE("--");
    else MENU_SET_VALUE("%u repeat, %u off",review.duplicates,review.missed);
}
static MENU_UPDATE_FUNC(series_drift)
{
    unsigned c=review.changes;
    if (!review.samples) MENU_SET_VALUE("--");
    else if (!c) MENU_SET_VALUE("No change");
    else MENU_SET_VALUE("%s%s%s%s",c&DRIFT_TV?"Tv ":"",c&DRIFT_AV?"Av ":"",
                        c&DRIFT_ISO?"ISO ":"",c&DRIFT_WB?"WB":"");
    if (review.auto_wb) MENU_SET_RINFO("Auto WB");
}
static MENU_UPDATE_FUNC(series_range)
{
    if (!review.samples || review.unknown) MENU_SET_VALUE("--");
    else
    {
        int tenths=((review.high-review.low)*10+4)/8;
        MENU_SET_VALUE("%d.%d EV",tenths/10,tenths%10);
    }
    if (review.unknown) MENU_SET_RINFO("%u unknown",review.unknown);
}
static struct menu_entry review_menu[] = {{
    .name="Series review", .icon_type=IT_ALWAYS_ON,
    .help="Q for Photo sequence checks. Verify files and EXIF.",
    .children=(struct menu_entry[]){
        { .name="HDR coverage", .update=series_targets, .icon_type=IT_ALWAYS_ON,
          .help="Store HDR center before starting a 3, 5 or 7 shot series." },
        { .name="HDR exceptions", .update=series_misses, .icon_type=IT_ALWAYS_ON,
          .help="Repeated targets or shutter, ISO or aperture off plan." },
        { .name="Settings changed", .update=series_drift, .icon_type=IT_ALWAYS_ON,
          .help="Checks Av, ISO and WB mode. Also checks Tv on timelapses." },
        { .name="Exposure span", .update=series_range, .icon_type=IT_ALWAYS_ON,
          .help="Range from reported settings. Unknown data hides the span." },
        MENU_EOL,
    }
}};
