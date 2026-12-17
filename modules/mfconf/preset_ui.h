/* One explicit manual focus preset, persisted by normal module config.
 * Bind a checksum of the eight legs to the reported lens and zoom. */
static CONFIG_INT("mfconf.path.key", preset_key, 0);
static CONFIG_INT("mfconf.path.1", preset_1, 0);
static CONFIG_INT("mfconf.path.2", preset_2, 0);
static CONFIG_INT("mfconf.path.3", preset_3, 0);
static CONFIG_INT("mfconf.path.4", preset_4, 0);
static CONFIG_INT("mfconf.path.5", preset_5, 0);
static CONFIG_INT("mfconf.path.6", preset_6, 0);
static CONFIG_INT("mfconf.path.7", preset_7, 0);
static CONFIG_INT("mfconf.path.8", preset_8, 0);
static int *const legs[]={&preset_1,&preset_2,&preset_3,&preset_4,
                          &preset_5,&preset_6,&preset_7,&preset_8};
static int preset_checksum(const struct focus_marks *sample)
{
    unsigned v=2166136261u;
    v=(v^(unsigned)sample->serial)*16777619u;
    v=(v^(unsigned)(sample->serial>>32))*16777619u;
    v=(v^sample->id)*16777619u;
    v=(v^sample->mm)*16777619u;
    for (unsigned i=0;i<PATH_MAX;i++) v=(v^*legs[i])*16777619u;
    return (v&0x3fffffff)+1;
}
static int preset_ready(struct focus_marks *sample)
{
    return is_movie_mode() && NOT_RECORDING && !get_halfshutter_pressed() &&
           marks_current(sample) && (sample->serial || sample->id);
}
static MENU_SELECT_FUNC(preset_save)
{
    struct focus_marks marks;
    if (!preset_ready(&marks) || !focus_path.count || !path_same(&focus_path,&marks)) return;
    preset_key=0;
    for (unsigned i=0;i<PATH_MAX;i++)
        *legs[i]=i<focus_path.count ? focus_path.cm[i] | ((focus_path.ms[i]/1000)<<16) : 0;
    preset_key=preset_checksum(&marks);
}
static MENU_SELECT_FUNC(preset_load)
{
    struct focus_marks marks;
    if (!preset_ready(&marks) || preset_key!=preset_checksum(&marks)) return;
    struct focus_path next={0};
    for (unsigned i=0;i<PATH_MAX;i++)
    {
        unsigned v=*legs[i];
        if (v && (next.count!=i || !path_add(&next,&marks,v&65535,v>>16))) return;
    }
    if (next.count) { focus_path=next; path_on=1; }
}
static MENU_SELECT_FUNC(preset_forget)
{
    if (!NOT_RECORDING || get_halfshutter_pressed()) return;
    preset_key=0;
    for (unsigned i=0;i<PATH_MAX;i++) *legs[i]=0;
}
static MENU_UPDATE_FUNC(preset_info)
{
    if (!preset_key) { MENU_SET_VALUE("Empty"); return; }
    struct focus_marks marks;
    if (!preset_ready(&marks) || preset_key!=preset_checksum(&marks)) { MENU_SET_VALUE("Check lens / LV"); return; }
    unsigned n=0;
    while (n<PATH_MAX && *legs[n]) n++;
    MENU_SET_VALUE("%u marks",n);
}
static struct menu_entry preset_menu[]={{
    .name="Focus preset", .update=preset_info,
    .help="Q to save or recall a manual movie focus sequence.",
    .help2="Uses ML config. Match lens and focal length before recall.",
    .children=(struct menu_entry[]){
        {.name="Recall sequence",.select=preset_load,.help="Replace live sequence. Move focus manually."},
        {.name="Save sequence",.select=preset_save,.help="Replace saved preset with current sequence."},
        {.name="Forget preset",.select=preset_forget,.help="Clear saved preset. Keep live sequence."},
        MENU_EOL
    }
}};
