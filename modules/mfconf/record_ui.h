#include "record_health.h"
extern int movie_5d4_snapshot(unsigned *,uint64_t *,unsigned *,unsigned *) __attribute__((weak));

static int canon_monitor,canon_limit=70,burst_monitor,health_drawn;
static int canon_active,burst_active;
static uint32_t health_tick;
static struct canon_health canon_stats;
static struct burst_health burst_stats;

static MENU_UPDATE_FUNC(canon_rates)
{
    if (!canon_stats.measured_ms) { MENU_SET_VALUE("--"); return; }
    unsigned avg=canon_rate10(canon_stats.bytes,canon_stats.measured_ms);
    MENU_SET_VALUE("%u.%u Mb/s",avg/10,avg%10);
    if (canon_stats.peak10)
        MENU_SET_RINFO("Max %u.%u",canon_stats.peak10/10,canon_stats.peak10%10);
}
static MENU_UPDATE_FUNC(canon_pressure)
{
    if (!canon_stats.valid) { MENU_SET_VALUE("--"); return; }
    MENU_SET_VALUE("%u%% peak",canon_stats.peak_usage);
    MENU_SET_RINFO("%u gaps",canon_stats.interruptions);
}
static MENU_UPDATE_FUNC(canon_totals)
{
    if (!canon_stats.valid) { MENU_SET_VALUE("--"); return; }
    MENU_SET_VALUE("%u frames, %u MiB",canon_stats.last.frames,
                   (unsigned)(canon_stats.last.bytes>>20));
    MENU_SET_RINFO("%u splits",canon_stats.splits);
}
static MENU_UPDATE_FUNC(canon_time)
{
    if (!canon_stats.valid) { MENU_SET_VALUE("--"); return; }
    unsigned ms=canon_stats.last.ms-canon_stats.start;
    MENU_SET_VALUE("%u.%u s",ms/1000,ms/100%10);
}
static struct menu_entry canon_menu[]={{
    .name="Canon REC monitor", .priv=&canon_monitor, .max=1,
    .help="Canon movie file rate, buffer and card time on the LCD.",
    .help2="Enable before REC. Q for latest sampled recording.",
    .children=(struct menu_entry[]){
        { .name="Buffer alert", .priv=&canon_limit, .min=10, .max=100,
          .unit=UNIT_PERCENT, .help="Red at or above this recorder usage. No automatic stop." },
        { .name="Average rate", .update=canon_rates, .icon_type=IT_ALWAYS_ON,
          .help="Observed file growth in Mb/s. Max uses one-second windows." },
        { .name="Buffer peak", .update=canon_pressure, .icon_type=IT_ALWAYS_ON,
          .help="Peak reported usage and interruptions in measurement." },
        { .name="Last counters", .update=canon_totals, .icon_type=IT_ALWAYS_ON,
          .help="Frame counter and current file size at last valid sample." },
        { .name="Observed time", .update=canon_time, .icon_type=IT_ALWAYS_ON,
          .help="First to last observation. Card time excludes other writes.",
          .help2="No prediction of thermal stops or Canon duration limits." },
        MENU_EOL,
    }
}};

static MENU_UPDATE_FUNC(burst_count_status)
{
    if (!burst_stats.count) { MENU_SET_VALUE("--"); return; }
    MENU_SET_VALUE("%u reported",burst_stats.count);
    if (burst_stats.interrupted) MENU_SET_RINFO("Interrupted");
    else MENU_SET_RINFO("%04u-%04u",burst_stats.first_file,burst_stats.last.file);
}
static MENU_UPDATE_FUNC(burst_speed_status)
{
    unsigned ms=burst_stats.last.ms-burst_stats.start;
    if (burst_stats.count<2 || !ms || burst_stats.jumps || burst_stats.interrupted)
    { MENU_SET_VALUE("--"); return; }
    unsigned fps10=((burst_stats.count-1)*10000+ms/2)/ms;
    MENU_SET_VALUE("%u.%u fps",fps10/10,fps10%10);
    MENU_SET_RINFO("%u ms",ms);
}
static MENU_UPDATE_FUNC(burst_buffer_status)
{
    if (!burst_stats.count || !burst_stats.high) { MENU_SET_VALUE("--"); return; }
    MENU_SET_VALUE("Prior %u  Low %u",burst_stats.high,burst_stats.low);
    MENU_SET_RINFO("%u jumps",burst_stats.jumps);
}
static MENU_UPDATE_FUNC(burst_refill_status)
{
    if (!burst_stats.recovered || burst_stats.interrupted) { MENU_SET_VALUE("--"); return; }
    MENU_SET_VALUE("%u ms",burst_stats.refill);
}
static struct menu_entry burst_menu[]={{
    .name="Burst monitor", .priv=&burst_monitor, .max=1,
    .help="Photo counter changes less than 2 s apart form a group.",
    .help2="Q for last group. Reports can lag actual shutter events.",
    .children=(struct menu_entry[]){
        { .name="File range", .update=burst_count_status, .icon_type=IT_ALWAYS_ON,
          .help="Observed file number increase. Check actual files." },
        { .name="Observed cadence", .update=burst_speed_status, .icon_type=IT_ALWAYS_ON,
          .help="Rate between reports. Hidden for skipped numbers." },
        { .name="Burst reserve", .update=burst_buffer_status, .icon_type=IT_ALWAYS_ON,
          .help="Prior high and lowest Canon burst count. Zero uncertain." },
        { .name="Reserve recovery", .update=burst_refill_status, .icon_type=IT_ALWAYS_ON,
          .help="Last counter change to return to the prior reserve." },
        MENU_EOL,
    }
}};

static void health_erase(void)
{
    if (health_drawn && can_draw()) bmp_fill(COLOR_EMPTY,140,344,440,24);
    health_drawn=0;
}

static void health_poll(void)
{
    if (!canon_monitor && !burst_monitor && !canon_active && !burst_active && !health_drawn) return;
    int movie=is_movie_mode();
    int running=canon_monitor && movie && RECORDING_H264_STARTED;
    int photos=burst_monitor && !movie && !RECORDING;
    if (!running) canon_active=0;
    if (!photos) burst_active=0;
    int show=can_draw() && LV_NON_PAUSED && !hdmi_code && lv_dispsize==1 && bmp_vram();
    if (!show || (!running && !photos)) health_erase();
    if (!running && !photos) return;
    uint32_t now=get_ms_clock();
    if ((running ? canon_active : burst_active) && now-health_tick<(running?250u:50u)) return;
    health_tick=now;
    const struct card_info *card=get_shooting_card();
    unsigned drive=card && card->drive_letter ? card->drive_letter[0] : 0;
    if (running)
    {
        if (!canon_active) canon_stats=(struct canon_health){0};
        canon_active=1;
        struct canon_sample v={.ms=now,.drive=drive};
        if (!movie_5d4_snapshot || !movie_5d4_snapshot(&v.frames,&v.bytes,&v.usage,&v.index))
        {
            canon_gap(&canon_stats);
            health_erase();
            return;
        }
        uint64_t free_bytes=0;
        int known=card && get_card_free_bytes(card,&free_bytes);
        canon_note(&canon_stats,v,known,free_bytes);
        if (!show) return;
        int secs=canon_seconds(&canon_stats);
        char time[16]="--",rate[16]="--";
        if (secs>=0) snprintf(time,sizeof(time),"%d:%02d",secs/60,secs%60);
        if (canon_stats.have_rate) snprintf(rate,sizeof(rate),"%u.%u",
            canon_stats.rate10/10,canon_stats.rate10%10);
        bmp_fill(COLOR_BLACK,140,344,440,24);
        bmp_printf(FONT_SMALL,144,345,"REC %s Mb/s  Buf %u%%  Card %s",rate,v.usage,time);
        if (v.usage) bmp_fill(v.usage>=(unsigned)canon_limit ? COLOR_RED : COLOR_GREEN1,
                            144,365,4*v.usage,3);
    }
    else
    {
        if (!burst_active) burst_stats=(struct burst_health){0};
        burst_active=1;
        struct seq_sample v={.ms=now,.drive=drive};
        if (card) { v.folder=card->folder_number; v.file=card->file_number; }
        int reserve=burst_count;
        burst_note(&burst_stats,v,reserve>0 ? (unsigned)reserve : 0);
        if (!show || !seq_valid(v) || get_halfshutter_pressed()) { health_erase(); return; }
        bmp_fill(COLOR_BLACK,140,344,440,24);
        char available[12]="--",slots[12]="--";
        int left=avail_shot;
        if (left>0) snprintf(available,sizeof(available),"%d",left);
        if (burst_stats.ready) snprintf(slots,sizeof(slots),"%u",burst_stats.ready);
        bmp_printf(FONT_SMALL,144,345,"Burst %u  Reserve %s  Left %s",
                   burst_stats.count,slots,available);
    }
    health_drawn=1;
}
