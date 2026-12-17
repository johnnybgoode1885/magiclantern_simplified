#include "focus_path.h"
static struct focus_path focus_path;
static struct stack_counter stack_counter;
static int path_on,path_seconds=3,path_drawn,stack_follow;

static MENU_SELECT_FUNC(path_store)
{
    if (!is_movie_mode() || !NOT_RECORDING || get_halfshutter_pressed()) return;
    struct focus_marks marks;
    unsigned cm=marks_current(&marks);
    if (path_add(&focus_path,&marks,cm,path_seconds)) path_on=1;
}
static MENU_SELECT_FUNC(path_reset) { path_restart(&focus_path); }
static MENU_SELECT_FUNC(path_clear) { focus_path=(struct focus_path){0}; path_on=0; }
static MENU_UPDATE_FUNC(path_count)
{
    char buf[12];
    unsigned n=focus_path.count;
    MENU_SET_VALUE("%u/8",n);
    if (n) MENU_SET_RINFO("%s",marks_label(focus_path.cm[n-1],buf));
}
static struct menu_entry path_menu[]={
    { .name="Focus sequence", .priv=&path_on, .max=1,
      .help="Movie LV. Q to add distances, then follow cues manually.",
      .help2="Hold each mark for three reports. Overrides pull rehearsal.",
      .children=(struct menu_entry[]){
        { .name="Next leg (s)", .priv=&path_seconds, .min=1,.max=30 },
        { .name="Add distance", .select=path_store, .update=path_count,
          .help="SET adds current distance with the chosen arrival time." },
        { .name="Restart sequence", .select=path_reset },
        { .name="Clear sequence", .select=path_clear },
        MENU_EOL
      }},
    { .name="Stack auto-next", .priv=&stack_follow, .max=1,
      .help="Stack guide advances on a file increment at the target.",
      .help2="Turn ring and shoot by hand. Check each image on card." }
};

static void path_erase(void)
{
    if (path_drawn && can_draw()) bmp_fill(COLOR_EMPTY,120,92,480,30);
    path_drawn=0;
}

static void path_poll(void)
{
    if (!path_on && !focus_path.count && !path_drawn && !stack_follow)
    { stack_counter.ready=0; guide_poll(); return; }
    struct focus_marks marks;
    unsigned cm=marks_current(&marks);
    int movie=is_movie_mode();
    if (focus_path.count && (!movie || !path_same(&focus_path,&marks))) path_clear(0,0);
    unsigned target=stack_follow && !movie && stack_overlay && NOT_RECORDING ? plan_target(&marks) : 0;
    if (target)
    {
        const struct card_info *c=get_shooting_card();
        if (c && c->drive_letter)
        {
            if (stack_next(&stack_counter,c->drive_letter[0],c->folder_number,c->file_number,
                           stack_index,cm==target) && (unsigned)stack_index<plan.count) stack_index++;
        }
        else stack_counter.ready=0;
    }
    else stack_counter.ready=0;
    if (!path_on || !movie || focus_path.count<2)
    { path_restart(&focus_path); path_erase(); guide_poll(); return; }
    guide_erase();
    pull=(struct pull_run){0};
    if (!cm || !can_draw() || RECORDING || get_halfshutter_pressed() ||
        hdmi_code || lv_dispsize!=1 || !bmp_vram())
    { path_restart(&focus_path); path_erase(); return; }
    path_sample(&focus_path,cm,get_ms_clock());
    unsigned i=focus_path.index;
    unsigned dest=focus_path.cm[i];
    char buf[12];
    const char *hint=focus_path.done?"Done":cm==dest?"Hold":cm<dest?"Farther":"Nearer";
    bmp_printf(FONT_SMALL,120,92,"%u/%u %-7s %-8s %u/%u ms      ",i+1,focus_path.count,
               hint,marks_label(dest,buf),focus_path.elapsed,i?focus_path.ms[i]:0);
    path_drawn=1;
}
