#include "interval_review.h"
static struct interval_review pace;
#include "series_review.h"
static struct series_review review;

static struct photo_sequence sequence;
static int seq_choice;
static volatile int seq_request;

static unsigned seq_goal(void)
{
    if (seq_choice==3)
        return interval_plan_for(interval_sec,window_min*60,25).frames;
    return 3+2*seq_choice;
}

/* One writer in the existing shoot callback. No file I/O in this path. */
static void sequence_poll(void)
{
    int request=take_menu_request(&seq_request);
    if (!request && sequence.state!=SEQ_ACTIVE) return;
    if (request<0) { pace=(struct interval_review){0}; review=(struct series_review){0}; sequence=(struct photo_sequence){0}; return; }
    if (is_movie_mode() || RECORDING)
    {
        sequence.state=SEQ_PAUSED;
        return;
    }
    const struct card_info *c=get_shooting_card();
    struct seq_sample v={0};
    if (c && c->drive_letter)
    {
        v.drive=c->drive_letter[0];
        v.folder=c->folder_number;
        v.file=c->file_number;
    }
    if (request)
    {
        pace=(struct interval_review){.fps=interval_playback_rate()};
        review=series_begin(seq_goal(),seq_choice==3 ? 0 : 8*(bracket_step+1),
                            bracket_base.tv,bracket_base.av,bracket_base.iso);
        seq_begin(&sequence,v,seq_goal(),seq_choice==3 ? interval_sec*1000 : 0);
        return;
    }
    if (v.file!=sequence.recent[0].file)
    {
        v.ms=get_ms_clock();
        v.tv=lens_info.raw_shutter;
        v.av=lens_info.raw_aperture;
        v.iso=lens_info.raw_iso;
    }
    unsigned count=sequence.count;
    seq_observe(&sequence,v);
    if (sequence.count!=count)
    {
        series_note(&review,v,lens_info.wb_mode);
        interval_note(&pace,&sequence);
    }
}

static MENU_SELECT_FUNC(seq_start)
{
    if (!is_movie_mode() && NOT_RECORDING && !get_halfshutter_pressed()) seq_request=1;
}
static MENU_SELECT_FUNC(seq_clear) { seq_request=-1; }

static MENU_UPDATE_FUNC(seq_status)
{
    static const char * const labels[]={"Ready","Tracking","Complete","Number gap",
        "Card/folder","No counter","Mode changed"};
    if (seq_request) MENU_SET_VALUE("Pending");
    else if (sequence.goal) MENU_SET_VALUE("%s %u/%u",labels[sequence.state],sequence.count,sequence.goal);
    else MENU_SET_VALUE("%s",labels[sequence.state]);
}

static MENU_UPDATE_FUNC(seq_capacity)
{
    unsigned need=sequence.state==SEQ_ACTIVE ? sequence.goal-sequence.count : seq_goal();
    int left=avail_shot;
    if (is_movie_mode() || left<=0 || left>99999) MENU_SET_VALUE("Check card");
    else if ((unsigned)left<need) MENU_SET_VALUE("Short by %u",need-left);
    else MENU_SET_VALUE("%d left, need %u",left,need);
}

static MENU_UPDATE_FUNC(seq_pace)
{
    unsigned ms=sequence.last_gap;
    if (sequence.count<2) { MENU_SET_VALUE("--"); return; }
    MENU_SET_VALUE("%u.%03u s",ms/1000,ms%1000);
    if (sequence.interval_ms) MENU_SET_RINFO("Max err %u ms",sequence.worst_error);
}

static struct menu_entry seq_rows[];
static MENU_UPDATE_FUNC(seq_recent)
{
    unsigned slot=entry==&seq_rows[4] ? 0 : entry==&seq_rows[5] ? 1 : 2;
    if (sequence.count<=slot) { MENU_SET_VALUE("--"); return; }
    struct seq_sample s=sequence.recent[slot];
    MENU_SET_VALUE("%04u %s %s",s.file,s.tv>=16 && s.tv<=160 ? lens_format_shutter(s.tv) : "--",
                   s.av && s.av<=96 ? lens_format_aperture(s.av) : "--");
    if (s.iso>=72 && s.iso<=139) MENU_SET_RINFO("ISO %d",s.iso==139 ? 32000 : raw2iso(s.iso));
    else MENU_SET_RINFO("ISO --");
}

static struct menu_entry seq_rows[] = {
    { .name="Sequence goal", .priv=&seq_choice, .max=3,
      .choices=CHOICES("3 shots","5 shots","7 shots","Timelapse plan"),
      .help="Timelapse uses the spacing and window set in Timelapse plan." },
    { .name="Start / restart", .select=seq_start, .update=seq_status,
      .help="SET before a photo series. Watch Canon file numbers only.",
      .help2="A gap, card, folder or mode change ends tracking." },
    { .name="Shot capacity", .update=seq_capacity, .icon_type=IT_ALWAYS_ON,
      .help="Compare Canon's remaining shot estimate to the goal." },
    { .name="Last interval", .update=seq_pace, .icon_type=IT_ALWAYS_ON,
      .help="Time between counter updates. Includes notification delay.",
      .help2="Timelapse also shows worst absolute spacing error." },
    { .name="Latest", .update=seq_recent, .icon_type=IT_ALWAYS_ON,
      .help="Settings observed at file number change. Check EXIF." },
    { .name="Previous", .update=seq_recent, .icon_type=IT_ALWAYS_ON,
      .help="Settings observed at file number change. Check EXIF." },
    { .name="Two back", .update=seq_recent, .icon_type=IT_ALWAYS_ON,
      .help="Settings observed at file number change. Check EXIF." },
    { .name="End and clear", .select=seq_clear, .help="Forget the current series." },
    MENU_EOL,
};
static struct menu_entry sequence_menu[] = {{
    .name="Photo sequence", .children=seq_rows, .update=seq_status, .icon_type=IT_ALWAYS_ON,
    .help="Q for manual bracket and timelapse progress. No shutter control.",
}};
