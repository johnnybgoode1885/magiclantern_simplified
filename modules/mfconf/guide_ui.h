#include "pull_guide.h"
#include "stack_guide.h"

static int pull_enabled,pull_seconds=3,stack_dense,stack_overlay,stack_index=1;
static int guide_drawn;
static struct pull_run pull,last_pull;
static struct stack_plan plan;

static unsigned stack_um(void)
{
    return diffraction ? defocus_um(coc_um(),lens_info.aperture) : coc_um();
}

static MENU_SELECT_FUNC(plan_make)
{
    if (RECORDING || is_movie_mode() || get_halfshutter_pressed()) return;
    struct focus_marks marks;
    marks_current(&marks);
    stack_build(&plan,&marks,lens_info.aperture,stack_um(),stack_dense);
    stack_index=1;
}

static int plan_current(const struct focus_marks *sample)
{
    return stack_matches(&plan,sample,lens_info.aperture,stack_um(),stack_dense);
}

static unsigned plan_target(const struct focus_marks *sample)
{
    return plan.state==STACK_READY && stack_index>0 && (unsigned)stack_index<=plan.count &&
           plan_current(sample) ? plan.targets[stack_index-1] : 0;
}

static MENU_UPDATE_FUNC(plan_result)
{
    struct focus_marks marks;
    marks_current(&marks);
    if (is_movie_mode()) MENU_SET_VALUE("Photo LV only");
    else if (!marks.cm[0] || !marks.cm[1]) MENU_SET_VALUE("Set A and B");
    else if (plan.state==STACK_EMPTY || !plan_current(&marks)) MENU_SET_VALUE("Press SET");
    else if (plan.state==STACK_LONG) MENU_SET_VALUE("Over 128 targets");
    else if (plan.state==STACK_FINE) MENU_SET_VALUE("Step below 1 cm");
    else if (plan.state==STACK_OPTICS) MENU_SET_VALUE("Check DOF limits");
    else MENU_SET_VALUE("%u targets",plan.count);
}

static MENU_SELECT_FUNC(plan_move)
{
    struct focus_marks marks;
    marks_current(&marks);
    if (plan.state!=STACK_READY || !plan_current(&marks)) return;
    stack_index+=delta<0 ? -1 : 1;
    if (stack_index<1) stack_index=plan.count;
    if ((unsigned)stack_index>plan.count) stack_index=1;
}

static MENU_UPDATE_FUNC(plan_distance)
{
    struct focus_marks marks;
    marks_current(&marks);
    unsigned cm=plan_target(&marks);
    char buf[12];
    if (!cm) { MENU_SET_VALUE("--"); return; }
    MENU_SET_VALUE("%s",marks_label(cm,buf));
    MENU_SET_RINFO("%d/%u",stack_index,plan.count);
}

static MENU_UPDATE_FUNC(plan_overlap)
{
    struct focus_marks marks;
    marks_current(&marks);
    unsigned cm=plan_target(&marks);
    if (!cm || stack_index<2) { MENU_SET_VALUE("--"); return; }
    struct dof_range prev=dof_range_at(marks.mm,plan.n10,plan.um,plan.targets[stack_index-2]);
    struct dof_range cur=dof_range_at(marks.mm,plan.n10,plan.um,cm);
    if (prev.far_mm==~0u && cur.far_mm==~0u) MENU_SET_VALUE("To infinity");
    else if (prev.far_mm<=cur.near_mm) MENU_SET_VALUE("Check gap");
    else MENU_SET_VALUE("%u mm",prev.far_mm-cur.near_mm);
}

static MENU_UPDATE_FUNC(pull_result)
{
    if (!last_pull.goal) { MENU_SET_VALUE("--"); return; }
    MENU_SET_VALUE("%u ms",last_pull.elapsed);
    MENU_SET_RINFO("%s",last_pull.overshoot?"Passed":"Reached");
}

static MENU_UPDATE_FUNC(pull_error)
{
    if (!last_pull.goal) { MENU_SET_VALUE("--"); return; }
    int diff=(int)last_pull.elapsed-(int)last_pull.goal;
    MENU_SET_VALUE("%s%d ms",diff>=0?"+":"",diff);
    MENU_SET_RINFO("%u backsteps",last_pull.turns);
}

static struct menu_entry guide_menu[]={
    { .name="Pull rehearsal", .priv=&pull_enabled, .max=1,
      .help="Movie standby. Hold either focus mark, then turn by hand.",
      .help2="Q sets duration. White cue is time, green is lens position.",
      .children=(struct menu_entry[]){
        { .name="Duration (s)", .priv=&pull_seconds, .min=1, .max=30,
          .help="Pace is linear in inverse distance. Lens reports may lag." },
        { .name="Last pull", .update=pull_result, .icon_type=IT_ALWAYS_ON,
          .help="Time from last start report to reaching or passing target." },
        { .name="Timing error", .update=pull_error, .icon_type=IT_ALWAYS_ON,
          .help="Positive means late. Backsteps count opposite reports." },
        MENU_EOL,
    }},
    { .name="Stack guide", .icon_type=IT_ALWAYS_ON,
      .help="Photo LV. Set focus marks and DOF, then build with SET.",
      .children=(struct menu_entry[]){
        { .name="Spacing", .priv=&stack_dense, .max=1,
          .choices=CHOICES("Standard","Dense"),
          .help="Dense adds intermediate targets where resolution allows." },
        { .name="Build stack", .select=plan_make, .update=plan_result,
          .help="Near to far, at most 128 targets. No motor or shutter." },
        { .name="Target number", .priv=&stack_index, .min=1, .max=STACK_LIMIT, .select=plan_move,
          .help="Select the next shot manually. Rebuild after changes." },
        { .name="Focus distance", .update=plan_distance, .icon_type=IT_ALWAYS_ON,
          .help="Approximate distance at selected number." },
        { .name="DOF overlap", .update=plan_overlap, .icon_type=IT_ALWAYS_ON,
          .help="Estimated common depth with preceding target." },
        { .name="Show target", .priv=&stack_overlay, .max=1,
          .help="Show selected distance and direction in photo standby." },
        MENU_EOL,
    }},
};

static void guide_erase(void)
{
    if (guide_drawn && can_draw()) bmp_fill(COLOR_EMPTY,120,92,480,30);
    guide_drawn=0;
}

static void guide_poll(void)
{
    if (!pull_enabled && !stack_overlay && !guide_drawn && !pull.from) return;
    int movie=is_movie_mode();
    struct focus_marks marks;
    unsigned cm=marks_current(&marks);
    unsigned target=movie ? 0 : plan_target(&marks);
    int ready=cm && can_draw() && !RECORDING && !get_halfshutter_pressed() &&
        !hdmi_code && lv_dispsize==1 && marks.cm[0] && marks.cm[1] &&
        (movie ? pull_enabled : stack_overlay && target);
    struct vram_info *vr=ready && movie ? get_yuv422_vram() : 0;
    if (!vr || !vr->vram || !movie) pull=(struct pull_run){0};
    if (!ready || (movie && (!vr || !vr->vram))) { guide_erase(); return; }
    if (guide_drawn && guide_drawn!=(movie ? 1 : 2)) guide_erase();
    char now[12],goal[12];
    if (movie)
    {
        enum pull_state before=pull.state;
        pull_sample(&pull,marks.cm[0],marks.cm[1],cm,pull_seconds*1000,get_ms_clock());
        if (pull.state==PULL_DONE && before!=PULL_DONE) last_pull=pull;
        const char *label=pull.state==PULL_WAIT?"Hold A/B":pull.state==PULL_READY?"Ready":
            pull.state==PULL_DONE?(pull.overshoot?"Passed":"Reached"):"Moving";
        unsigned pos=pull_percent(pull.from,pull.to,cm);
        unsigned cue=pull.goal && pull.elapsed<pull.goal ? 100*pull.elapsed/pull.goal :
                     pull.goal ? 100 : 0;
        bmp_printf(FONT_SMALL,120,92,"%-8s to %-8s %3u%% %5u ms   ",label,
                   marks_label(pull.to,goal),pos,pull.elapsed);
        bmp_fill(COLOR_BLACK,120,112,404,8);
        if (pos) bmp_fill(COLOR_GREEN1,120,114,pos*4,4);
        bmp_fill(COLOR_WHITE,120+4*cue,112,3,8);
    }
    else
    {
        bmp_printf(FONT_SMALL,120,92,"%3d/%3u %-8s to %-8s %-7s  ",stack_index,plan.count,
                   marks_label(cm,now),marks_label(target,goal),
                   cm==target?"At mark":cm<target?"Farther":"Nearer");
    }
    guide_drawn=movie ? 1 : 2;
}
