#include "pcm_monitor.h"

static struct pcm_monitor sound_meter;
static int sound_display;

static const char *sound_state(uint32_t now)
{
    if (lj_aud_err & ~1u) return "Audio error";
    if (lj_aud_drop) return "Audio drop";
    if (sound_meter.skipped) return "Partial";
    if (!sound_meter.samples) return "Waiting";
    if (now-sound_meter.last_ms>=1500) return "Stale";
    if (sound_meter.rails) return "Full scale";
    if (sound_meter.quiet>=96000) return "Quiet";
    return "Mono";
}

/* Run on the writer, outside the audio callback. Keep clear of the
 * remaining-time field at x=40 and the recording timer below y=40. */
static void sound_draw(uint32_t now)
{
    if (!sound_meter.enabled || !bmp_vram()) return;
    int fresh=sound_meter.samples && now-sound_meter.last_ms<1500;
    unsigned peak=sound_meter.latest;
    if (peak<sound_meter.block) peak=sound_meter.block;
    int db=pcm_db(peak);
    bmp_fill(COLOR_BLACK,260,12,435,22);
    if (fresh)
    {
        int width=(60+db)*3;
        int color=db>=-3 ? COLOR_RED : db>=-12 ? COLOR_YELLOW : COLOR_GREEN1;
        if (width) bmp_fill(color,264,18,width,9);
        bmp_fill(COLOR_WHITE,264+(60+pcm_db(pcm_hold(&sound_meter)))*3,16,2,13);
        bmp_printf(FONT_SMALL,454,12,"%d dBFS  %s",db,sound_state(now));
    }
    else bmp_printf(FONT_SMALL,454,12,"-- dBFS  %s",sound_state(now));
    ml_refresh_display_needed=1;
}

static MENU_UPDATE_FUNC(sound_peak)
{
    if (session_active || !sound_meter.enabled || !sound_meter.samples)
    { MENU_SET_VALUE("--"); return; }
    MENU_SET_VALUE("%d dBFS",pcm_db(sound_meter.peak));
    MENU_SET_RINFO("%u rail",sound_meter.rails);
}

static MENU_UPDATE_FUNC(sound_quiet)
{
    if (session_active || !sound_meter.enabled || !sound_meter.samples)
    { MENU_SET_VALUE("--"); return; }
    unsigned ms=sound_meter.longest/48;
    MENU_SET_VALUE("%u.%03u s",ms/1000,ms%1000);
}

static MENU_UPDATE_FUNC(sound_coverage)
{
    if (session_active || !sound_meter.enabled) { MENU_SET_VALUE("--"); return; }
    if (lj_aud_err & ~1u) MENU_SET_VALUE("Audio error %x",lj_aud_err);
    else if (lj_aud_drop) MENU_SET_VALUE("%u input drops",lj_aud_drop);
    else if (sound_meter.skipped) MENU_SET_VALUE("%u missed samples",sound_meter.skipped);
    else if (!sound_meter.samples) MENU_SET_VALUE("No samples");
    else MENU_SET_VALUE("%u samples",sound_meter.samples);
    if (lj_aud_err & 1) MENU_SET_RINFO("Padded");
}

static struct menu_entry sound_rows[] = {
    { .name="Peak meter", .priv=&sound_display, .max=1,
      .help="LJ92 with Sound. Mono dBFS bar and 3 s peak hold.",
      .help2="Red above -3 dBFS. Full scale counts exact PCM rails." },
    { .name="Take peak", .update=sound_peak, .icon_type=IT_ALWAYS_ON,
      .help="Last monitored LJ92 take. Display floor is -60 dBFS." },
    { .name="Longest quiet", .update=sound_quiet, .icon_type=IT_ALWAYS_ON,
      .help="Longest continuous run at or below 32 PCM counts." },
    { .name="Coverage", .update=sound_coverage, .icon_type=IT_ALWAYS_ON,
      .help="Partial means samples skipped under load. Padding excluded." },
    MENU_EOL,
};
