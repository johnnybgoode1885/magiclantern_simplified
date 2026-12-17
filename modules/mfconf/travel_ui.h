#include "travel.h"
static struct travel rehearsal;
static int rehearsal_mode,travel_movie,rack_step=1;
static int travel_source,travel_step;
static volatile int travel_request;
static MENU_SELECT_FUNC(travel_start) { travel_request=1; }
static MENU_SELECT_FUNC(travel_clear) { travel_request=-1; }
/* The live rack index restarts when the menu opens. Choose an explicit
 * leg for rehearsal instead of silently aiming at the first mark. */
static unsigned travel_target(int movie, const struct focus_marks *sample)
{
    if (rehearsal_mode==0 || rehearsal_mode==1) return sample->cm[rehearsal_mode];
    if (rehearsal_mode==2) return movie?0:plan_target(sample);
    if (!movie || rack_step<1 || rack_step>PATH_MAX ||
        (unsigned)rack_step>focus_path.count || !path_same(&focus_path,sample)) return 0;
    return focus_path.cm[rack_step-1];
}
static void travel_poll(void)
{
    int request=take_menu_request(&travel_request);
    if (request<0) { rehearsal=(struct travel){0}; return; }
    if (!request && rehearsal.state!=TR_SEEK && rehearsal.state!=TR_HOLD) return;
    struct focus_marks marks;
    unsigned cm=marks_current(&marks),now=get_ms_clock();
    int movie=is_movie_mode();
    int blocked=RECORDING || get_halfshutter_pressed() || lens_info.job_state ||
                hdmi_code || lv_dispsize!=1 || !LV_NON_PAUSED;
    if (request)
    {
        unsigned target=travel_target(movie,&marks);
        travel_source=rehearsal_mode;
        travel_step=rack_step;
        travel_movie=movie;
        if (blocked || !travel_begin(&rehearsal,&marks,cm,target,now))
            rehearsal=(struct travel){.state=TR_ABORT};
        return;
    }
    blocked=blocked || travel_source!=rehearsal_mode ||
            (travel_source==3 && travel_step!=rack_step) || travel_target(movie,&marks)!=rehearsal.target;
    travel_update(&rehearsal,&marks,cm,now,blocked || movie!=travel_movie);
    if (rehearsal.state>=TR_DONE && !blocked && display_is_on())
        NotifyBox(1600,"Focus %s  %u ms",rehearsal.state==TR_DONE?"settled":
                  rehearsal.state==TR_CROSS?"overshoot":"stopped",rehearsal.elapsed);
}
static MENU_UPDATE_FUNC(travel_status)
{
    static const char *const label[]={"Ready","Seek","Hold","Settled","Overshoot","Wrong way","Timeout","Blocked"};
    unsigned state=rehearsal.state;
    MENU_SET_VALUE("%s %u ms",state==TR_SEEK?(rehearsal.direction>0?"Nearer":"Farther"):
                   label[state],rehearsal.elapsed);
}
static struct menu_entry travel_menu[]={{
    .name="Focus travel",.priv=&rehearsal_mode,.max=3,
    .choices=CHOICES("Mark A","Mark B","Stack step","Rack step"),
    .help="Q for a timed manual move. Lens motor remains off.",
    .children=(struct menu_entry[]){
        {.name="Rack step number",.priv=&rack_step,.min=1,.max=PATH_MAX,
         .help="In Rack step mode, choose a stored sequence mark."},
        {.name="Start travel",.select=travel_start,.update=travel_status,
         .help="SET then turn ring. Stop at target for three polls."},
        {.name="Clear travel",.select=travel_clear},MENU_EOL}
}};
