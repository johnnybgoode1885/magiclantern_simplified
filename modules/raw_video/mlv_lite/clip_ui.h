#include "clip_clock.h"
static struct clip_clock clip;
static int lens_timeline;

static void clip_poll(void)
{
    if (!clip.enabled) return;
    int present=lens_info.lens_exists;
    clip_lens(&clip,get_us_clock(),present ? lens_info.focal_len : 0,
              present ? lens_info.focus_dist : 0);
}

static void clip_begin(void)
{
    memset(&clip,0,sizeof(clip));
    clip.period=fps_nom==12500 ? 80000 : 40000;
    clip.enabled=lens_timeline;
    clip_poll();
}

/* The MLV timestamp origin can precede the first successful write. */
static void clip_log(FILE *log,uint32_t origin)
{
    if (!clip.enabled || !clip.frames) return;
    my_fprintf(log,"  timeline_v1 period_us=%u frames=%u first_us=%d last_us=%d gaps=%u invalid=%u events=%u lost=%u\n",
        clip.period,clip.frames,(int32_t)(clip.first-origin),(int32_t)(clip.last-origin),
        clip.gaps,clip.invalid,clip.count,clip.lost);
    for (unsigned i=0;i<clip.count;i++)
    {
        const struct lens_point *p=&clip.points[i];
        my_fprintf(log,"  lens_us %d %u %u\n",(int32_t)(p->tick-origin),p->mm,p->cm);
    }
}

static MENU_UPDATE_FUNC(clip_rate)
{
    if (session_active || !clip.frames) { MENU_SET_VALUE("--"); return; }
    unsigned rate=clip_rate100(&clip);
    if (clip.invalid) MENU_SET_VALUE("Check timestamps");
    else if (!rate) MENU_SET_VALUE("--");
    else MENU_SET_VALUE("%u.%02u fps",rate/100,rate%100);
}

static MENU_UPDATE_FUNC(clip_spacing)
{
    if (session_active || !clip.shortest) { MENU_SET_VALUE("--"); return; }
    MENU_SET_VALUE("%u.%u to %u.%u ms",clip.shortest/1000,clip.shortest/100%10,
                   clip.longest/1000,clip.longest/100%10);
}

static MENU_UPDATE_FUNC(clip_gaps)
{
    if (session_active || clip.frames<2) { MENU_SET_VALUE("--"); return; }
    MENU_SET_VALUE("%u long, %u invalid",clip.gaps,clip.invalid);
}

static MENU_UPDATE_FUNC(clip_points)
{
    if (session_active || !clip.enabled || !clip.frames) { MENU_SET_VALUE("--"); return; }
    MENU_SET_VALUE("%u kept, %u lost",clip.count,clip.lost);
}

static struct menu_entry clip_rows[]={
    { .name="Lens timeline", .priv=&lens_timeline, .max=1,
      .help="Log zoom and focus reports after the take in RAW4K.LOG.",
      .help2="Writer samples can miss changes. No gyro or lens control." },
    { .name="Recorded rate", .update=clip_rate, .icon_type=IT_ALWAYS_ON,
      .help="Average fps from the first to last saved RAW frame." },
    { .name="Frame spacing", .update=clip_spacing, .icon_type=IT_ALWAYS_ON,
      .help="Shortest and longest valid gaps between saved frames." },
    { .name="Timing alerts", .update=clip_gaps, .icon_type=IT_ALWAYS_ON,
      .help="Gaps above 1.5 frame periods and non-forward timestamps.",
      .help2="Long intervals alone cannot prove frame loss." },
    { .name="Lens reports", .update=clip_points, .icon_type=IT_ALWAYS_ON,
      .help="Initial state plus changes. Up to 128 samples per take." },
    MENU_EOL,
};
