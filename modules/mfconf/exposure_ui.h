#include "exposure_plans.h"
/* The precise rate is a 5D4 core extension. Keep mfconf loadable elsewhere. */
extern volatile int video_mode_fps_x1000 __attribute__((weak));
extern int fps_get_current_x1000(void);

static unsigned planned_fps(void)
{
    if (&video_mode_fps_x1000==0) return 0;
    int fps=video_mode_fps_x1000;
    return is_movie_mode() && fps>=1000 && fps<=120000 ? fps : 0;
}

#include "angle_control.h"

static MENU_SELECT_FUNC(angle_toggle)
{
    angle_toggle_lock();
}

static MENU_UPDATE_FUNC(angle_lock_status)
{
    if (!angle_enabled)
    {
        MENU_SET_VALUE("%s", angle_fault ? "Off: check Tv" : "Off");
        if (!angle_normal() || !movie_min_den(planned_fps()))
            MENU_SET_RINFO("Movie M only");
        return;
    }
    unsigned fps = planned_fps();
    struct angle_plan p = angle_lock_plan(fps, angle_target(), values_shutter);
    MENU_SET_VALUE("On");
    if (!angle_normal() || !p.tv) MENU_SET_RINFO("Paused");
    else if (RECORDING) MENU_SET_RINFO("REC hold");
    else if (!angle_read_tv()) MENU_SET_RINFO("Waiting for Tv");
    else if (angle_read_tv() == p.tv) MENU_SET_RINFO("Matched");
    else MENU_SET_RINFO("Close menu");
}

static MENU_UPDATE_FUNC(angle_current_status)
{
    unsigned fps = planned_fps(), tv = angle_read_tv();
    if (!fps || !tv) { MENU_SET_VALUE("--"); return; }
    unsigned den = values_shutter[tv-15];
    unsigned a = (3600*fps + den*500)/(den*1000);
    MENU_SET_VALUE("1/%u  %u.%u deg", den, a/10, a%10);
}

static struct angle_plan movie_plan(void)
{
    unsigned hz=light_index==1 ? 50 : light_index==2 ? 60 : 0;
    return angle_for(planned_fps(),angle_target(),hz,values_shutter);
}

static MENU_UPDATE_FUNC(plan_fps_status)
{
    unsigned fps=planned_fps();
    if (!fps) { MENU_SET_VALUE("Movie only"); return; }
    MENU_SET_VALUE("%u.%03u fps",fps/1000,fps%1000);
    int live_rate=LV_NON_PAUSED ? fps_get_current_x1000() : 0;
    if (live_rate>0 && live_rate!=(int)fps)
        MENU_SET_RINFO("LV %d.%03d",live_rate/1000,live_rate%1000);
}

static MENU_UPDATE_FUNC(plan_shutter_status)
{
    struct angle_plan p=movie_plan();
    if (!planned_fps()) { MENU_SET_VALUE("--"); return; }
    if (!p.tv) { MENU_SET_VALUE("No match"); return; }
    MENU_SET_VALUE("1/%u  %u.%u deg",p.den,p.angle10/10,p.angle10%10);
    int diff=(int)p.angle10-(int)angle_target();
    if (diff)
    {
        unsigned mag=diff<0 ? -diff : diff;
        MENU_SET_RINFO("%s%u.%u deg",diff<0?"-":"+",mag/10,mag%10);
    }
}

static MENU_UPDATE_FUNC(light_status)
{
    unsigned tv=lens_info.raw_shutter;
    if (!light_index || !planned_fps() || tv<88 || tv>160)
    { MENU_SET_VALUE("--"); return; }
    unsigned den=values_shutter[tv-15];
    unsigned rate=light_index==1 ? 100 : 120;
    if (!den || den*1000<planned_fps()) MENU_SET_VALUE("Check frame rate");
    else if (rate%den) MENU_SET_VALUE("Partial cycle");
    else MENU_SET_VALUE("%u whole cycles",rate/den);
}

static MENU_UPDATE_FUNC(angle_iso_status)
{
    struct angle_plan p=movie_plan();
    int iso=lens_info.raw_iso,tv=lens_info.raw_shutter;
    if (!p.tv || tv<88 || tv>160 || iso<72 || iso>139)
    { MENU_SET_VALUE("--"); return; }
    int required=iso+(int)p.tv-tv;
    int rounded=match_iso(required);
    if (rounded) MENU_SET_VALUE("~ISO %d",rounded==139 ? 32000 : raw2iso(rounded));
    else if (required<72)
    {
        int tenths=((72-required)*10+4)/8;
        MENU_SET_VALUE("ISO 100 + ND %d.%d",tenths/10,tenths%10);
    }
    else MENU_SET_VALUE("Above ISO 32000");
}

static struct menu_entry angle_menu[]={{
    .name="Shutter planner", .icon_type=IT_ALWAYS_ON,
    .help="Q to plan shutter speed or lock the angle in Movie M.",
    .children=(struct menu_entry[]){
        { .name="Movie rate", .update=plan_fps_status, .icon_type=IT_ALWAYS_ON,
          .help="Canon mode rate drives the plan. LV may run differently.",
          .help2="Does not account for RAW frame skipping or playback FPS." },
        { .name="Target angle", .priv=&angle_index, .max=6,
          .choices=CHOICES("360","270","180","172.8","144","90","45") },
        { .name="Angle lock", .select=angle_toggle, .update=angle_lock_status,
          .help="SET in Movie M. Close menu to set Tv and follow FPS.",
          .help2="Third stops. Paused in REC. OFF leaves the last Tv." },
        { .name="Current Tv", .update=angle_current_status, .icon_type=IT_ALWAYS_ON,
          .help="Angle estimated from Canon Tv and selected movie FPS.",
          .help2="Use 1/3 stops. Lock uses nearest speed, not Lighting." },
        { .name="Lighting", .priv=&light_index, .max=2,
          .choices=CHOICES("Any","50 Hz","60 Hz"),
          .help="Planner only. Check 100 or 120 Hz cycles on set.",
          .help2="Assumes twice mains frequency. LED dimmers may differ." },
        { .name="Suggested Tv", .update=plan_shutter_status, .icon_type=IT_ALWAYS_ON,
          .help="Nearest angle using nominal third-stop shutter labels.",
          .help2="A lighting constraint can shift the angle substantially." },
        { .name="Current light fit", .update=light_status, .icon_type=IT_ALWAYS_ON,
          .help="Checks current shutter label against chosen light cycles." },
        { .name="Compensate ISO", .update=angle_iso_status, .icon_type=IT_ALWAYS_ON,
          .help="Fixed aperture and manual ISO. ND estimate in stops." },
        MENU_EOL,
    }
}};

static unsigned range_a,range_b,range_av,range_iso;
static int range_spacing=2,range_position=1,nd_seconds=10;

static MENU_SELECT_FUNC(range_start)
{
    if (!match_ready() || get_halfshutter_pressed()) return;
    range_a=lens_info.raw_shutter;
    range_b=0;
    range_av=lens_info.raw_aperture;
    range_iso=lens_info.raw_iso;
    range_position=1;
}

static int range_ready(void)
{
    return range_a && match_ready() && lens_info.raw_aperture==range_av &&
           lens_info.raw_iso==range_iso;
}

static MENU_SELECT_FUNC(range_end)
{
    if (!range_ready() || get_halfshutter_pressed()) return;
    range_b=lens_info.raw_shutter;
    range_position=1;
}

static struct range_plan selected_range(void)
{
    static const unsigned spacing[]={1,2,3,6,9};
    return range_for(range_a,range_b,spacing[range_spacing]);
}

static MENU_UPDATE_FUNC(range_mark)
{
    unsigned tv=entry->select==range_start ? range_a : range_b;
    if (!match_ready()) { MENU_SET_VALUE("M, fixed ISO, Av"); return; }
    if (entry->select==range_end && !range_ready())
    { MENU_SET_VALUE("%s",range_a ? "Restore ISO/Av" : "Set first"); return; }
    if (!tv) MENU_SET_VALUE("Press SET");
    else if (dial_index(tv)<0) MENU_SET_VALUE("Use third stops");
    else MENU_SET_VALUE("%s",lens_format_shutter(tv));
}

static MENU_UPDATE_FUNC(range_summary)
{
    struct range_plan p=selected_range();
    if (!range_ready() || !p.count) { MENU_SET_VALUE("--"); return; }
    unsigned span=p.first>p.last ? p.first-p.last : p.last-p.first;
    unsigned tenths=(span*10+1)/3;
    MENU_SET_VALUE("%u shots, %u.%u EV",p.count,tenths/10,tenths%10);
    int remaining=avail_shot;
    if (remaining>0 && (unsigned)remaining<p.count) MENU_SET_RINFO("Short %u",p.count-remaining);
}

static MENU_SELECT_FUNC(range_move)
{
    struct range_plan p=selected_range();
    if (!range_ready() || !p.count) return;
    range_position+=delta<0?-1:1;
    if (range_position<1) range_position=p.count;
    if ((unsigned)range_position>p.count) range_position=1;
}

static MENU_UPDATE_FUNC(range_target)
{
    struct range_plan p=selected_range();
    if (!range_ready() || !p.count) { MENU_SET_VALUE("--"); return; }
    if ((unsigned)range_position>p.count) range_position=1;
    unsigned tv=range_tv(p,range_position-1);
    MENU_SET_VALUE("%d/%u %s",range_position,p.count,lens_format_shutter(tv));
    if (lens_info.raw_shutter==tv) MENU_SET_RINFO("Matched");
}

static MENU_UPDATE_FUNC(range_time)
{
    struct range_plan p=selected_range();
    if (!range_ready() || !p.count) { MENU_SET_VALUE("--"); return; }
    uint64_t us=0;
    for (unsigned i=0;i<p.count;i++) us+=shutter_duration(range_tv(p,i),0);
    unsigned ms=(us+999)/1000;
    MENU_SET_VALUE("%u.%03u s",ms/1000,ms%1000);
}

static MENU_UPDATE_FUNC(nd_needed)
{
    if (nd_tv<16 || nd_tv>160) { MENU_SET_VALUE("Save ND reference"); return; }
    if (!bracket_ready() || nd_av!=lens_info.raw_aperture || nd_iso!=lens_info.raw_iso)
    { MENU_SET_VALUE("Check M, ISO, Av"); return; }
    int half=nd_for_time(nd_tv,values_shutter[nd_tv-15],nd_seconds);
    if (half<0) { MENU_SET_VALUE("Outside ND range"); return; }
    unsigned ms=(shutter_duration(nd_tv,half)+500)/1000;
    MENU_SET_VALUE("%d.%d stops",half/2,half%2*5);
    MENU_SET_RINFO("~%u.%03u s",ms/1000,ms%1000);
}

static struct menu_entry exposure_menu[]={
    { .name="HDR range", .icon_type=IT_ALWAYS_ON,
      .help="Q to plan between two shutter speeds in photo M.",
      .children=(struct menu_entry[]){
        { .name="Save first Tv", .select=range_start, .update=range_mark,
          .help="SET starts a new plan. Use fixed ISO, Av and third stops." },
        { .name="Save last Tv", .select=range_end, .update=range_mark,
          .help="Change only shutter. Store a different value with SET." },
        { .name="Max spacing", .priv=&range_spacing, .max=4,
          .choices=CHOICES("1/3 EV","2/3 EV","1 EV","2 EV","3 EV"),
          .help="Includes both ends. The final step may be smaller." },
        { .name="Shot count", .update=range_summary, .icon_type=IT_ALWAYS_ON,
          .help="Exposure span and capacity warning if count is known." },
        { .name="Browse shots", .select=range_move, .update=range_target,
          .help="Step through shutter targets manually. No capture." },
        { .name="Open time", .update=range_time, .icon_type=IT_ALWAYS_ON,
          .help="Sum of nominal exposures. Excludes camera overhead." },
        MENU_EOL,
      }},
    { .name="ND by duration", .icon_type=IT_ALWAYS_ON,
      .help="Save unfiltered in ND exposure first. Q for filter choice.",
      .children=(struct menu_entry[]){
        { .name="Wanted seconds", .priv=&nd_seconds, .min=1, .max=3600 },
        { .name="Filter needed", .update=nd_needed, .icon_type=IT_ALWAYS_ON,
          .help="Nearest half stop from 0 to 16. Hold ISO and Av fixed." },
        MENU_EOL,
      }},
};
