#include "shoot_clock.h"
static struct shoot_clock cue_clock;
static int cue_delay=3,cue_active,cue_sound=1;
static volatile int cue_request;
static int cue_guard, cue_checked, cue_pending, hdr_prompts;
static struct photo_sequence cue_files;

static struct seq_sample cue_card(void)
{
    const struct card_info *c=get_shooting_card();
    struct seq_sample s={0};
    if (c && c->drive_letter)
    {
        s.drive=c->drive_letter[0];
        s.folder=c->folder_number;
        s.file=c->file_number;
        s.ms=get_ms_clock();
    }
    return s;
}
static MENU_SELECT_FUNC(cue_start)
{
    if (!is_movie_mode() && NOT_RECORDING && !get_halfshutter_pressed()) cue_request=1;
}
static MENU_SELECT_FUNC(cue_stop) { cue_request=-1; }
static void cue_poll(void)
{
    int request=take_menu_request(&cue_request);
    if (request<0 || is_movie_mode() || RECORDING)
    { cue_active=0; return; }
    unsigned now=get_ms_clock();
    if (request)
    {
        unsigned count=interval_plan_for(interval_sec,window_min*60,25).frames;
        cue_clock=(struct shoot_clock){now+1000*cue_delay,1000*interval_sec,count,0};
        cue_active=!!count;
        cue_checked=cue_guard;
        cue_pending=0;
        if (cue_checked) seq_begin(&cue_files,cue_card(),count,1000*interval_sec);
    }
    if (!cue_active) return;
    if (cue_checked)
    {
        unsigned before=cue_files.count;
        seq_observe(&cue_files,cue_card());
        if ((cue_files.state!=SEQ_ACTIVE && cue_files.state!=SEQ_DONE) ||
            (before!=cue_files.count && !cue_pending))
        {
            cue_active=0;
            if (display_is_on()) NotifyBox(1500,"Interval stopped: check card counter");
            return;
        }
        if (before!=cue_files.count) cue_pending=0;
    }
    if (clock_cue(&cue_clock,now))
    {
        if (cue_checked && (cue_pending || !job_state_ready_to_take_pic() ||
                            get_halfshutter_pressed()))
        {
            cue_clock.skipped++;
            if (!cue_clock.left) cue_active=0;
            return;
        }
        cue_pending=cue_checked;
        if (cue_sound) beep();
        if (display_is_on()) NotifyBox(600,"Interval: shoot now (%u left)",cue_clock.left);
    }
    if (!cue_clock.left) cue_active=0;
}
static MENU_UPDATE_FUNC(cue_status)
{
    if (!cue_active) { MENU_SET_VALUE("Idle, %u skipped",cue_clock.skipped); return; }
    int ms=(int32_t)(cue_clock.due-get_ms_clock());
    MENU_SET_VALUE("%u left, %d s",cue_clock.left,ms<=0?0:(ms+999)/1000);
}
static unsigned hdr_target(void)
{
    /* The shoot task publishes the file count before updating the bracket.
     * Refuse an intermediate snapshot or an outstanding reset. */
    if (seq_request || sequence.count!=review.samples || sequence.goal!=review.goal ||
        !match_ready() || sequence.state!=SEQ_ACTIVE || sequence.interval_ms ||
        lens_info.raw_iso!=review.iso || lens_info.raw_aperture!=review.av) return 0;
    const struct card_info *c=get_shooting_card();
    struct seq_sample last=sequence.recent[0];
    if (!c || !c->drive_letter || c->drive_letter[0]!=last.drive ||
        (unsigned)c->folder_number!=last.folder || (unsigned)c->file_number!=last.file) return 0;
    return hdr_next(&review);
}
/* Announce a new target once after a consecutive counter change.
 * This path never requests a property change or releases the shutter. */
static void hdr_prompt_poll(void)
{
    static unsigned announced;
    if (!hdr_prompts || !sequence.count || seq_request || sequence.interval_ms ||
        is_movie_mode() || RECORDING)
    { announced=0; return; }
    if (announced==sequence.count || !display_is_on() || get_halfshutter_pressed()) return;
    if (sequence.state==SEQ_DONE)
    {
        if (review.step && !review.outside && !review.missed && !review.unknown &&
            !review.duplicates && review.samples==review.goal)
            NotifyBox(2000,"HDR: check photos and restore Tv");
    }
    else
    {
        unsigned tv=hdr_target();
        if (!tv) return;
        NotifyBox(1800,"HDR next: %s",lens_format_shutter(tv));
    }
    announced=sequence.count;
}
static MENU_UPDATE_FUNC(hdr_show)
{
    unsigned tv=hdr_target();
    if (!tv) { MENU_SET_VALUE("Check sequence"); return; }
    MENU_SET_VALUE("%s %s",lens_info.raw_shutter==tv?"Shoot":"Q",lens_format_shutter(tv));
}
static MENU_SELECT_FUNC(hdr_set)
{
    unsigned tv=hdr_target();
    if (!tv || tv<16 || tv>160 || get_halfshutter_pressed() || !job_state_ready_to_take_pic() ||
        lens_info.raw_shutter==tv || tv!=hdr_target()) return;
    /* One explicit Q action, one whitelisted property. No retry or release. */
    if (!prop_request_change_wait(PROP_SHUTTER,&tv,sizeof tv,200) || lens_info.raw_shutter!=tv)
        NotifyBox(2000,"Check shutter on Canon display");
}
static struct menu_entry clock_menu[]={
    {.name="Interval cues",.update=cue_status,
     .help="Q to start a timed signal. Release shutter manually.",
     .children=(struct menu_entry[]){
        {.name="Start cues",.select=cue_start,.help="Use Timelapse plan interval and window. Photo only."},
        {.name="Delay (s)",.priv=&cue_delay,.min=1,.max=60},
        {.name="Sound",.priv=&cue_sound,.max=1},
        {.name="Counter guard",.priv=&cue_guard,.max=1,
         .help="Skip cues until file number advances. Set before start.",
         .help2="Stops on gaps or drive/folder changes. Manual release."},
        {.name="Stop cues",.select=cue_stop}, MENU_EOL }},
    {.name="HDR next shutter",.update=hdr_show,.select_Q=hdr_set,.icon_type=IT_ACTION,
     .help="Store bracket base, start Photo sequence. Q changes Tv.",
     .help2="Shoot manually. Check EXIF. Restore base after last shot."},
    {.name="HDR prompts",.priv=&hdr_prompts,.max=1,
     .help="Show next Tv after a Photo sequence counter change.",
     .help2="Set Tv manually or use Q on HDR next shutter."}
};
