/*
 * Manual focus confirmation for lenses without electronic contacts.
 *
 * Focus confirmation is Live View only. Measures image sharpness (luma gradient energy) in a box at
 * the centre of the Live View image, tracks the sharpest point reached while
 * the focus ring is turned, and shows "IN FOCUS" (optionally beeps) when the
 * image is back at that peak. No lens communication, no Canon AF state is
 * touched, and no firmware memory is written: the module only reads the
 * Live View YUV buffer that ML's own overlays use for focus confirmation.
 * Separate optional exposure controls can request a Canon shutter speed.
 *
 * Viewfinder (phase-detect) confirmation is not possible this way; see
 * doc/research/manual-focus.md.
 */

#include "dryos.h"
#include <arm-mcr.h>
#include "module.h"
#include "menu.h"
#include "config.h"
#include "bmp.h"
#include "beep.h"
#include "lens.h"
#include "propvalues.h"
#include "zebra.h"
#include "vram.h"
#include "timer.h"
#include "focus_state.h"

extern bool get_halfshutter_pressed();
extern int display_is_on();

static CONFIG_INT("mfconf.enabled", enabled, 0);
static CONFIG_INT("mfconf.lenses", lens_filter, 0);      /* 0 all, 1 chipless */
static CONFIG_INT("mfconf.trigger", trigger, 0);         /* 0 always, 1 half-press */
static CONFIG_INT("mfconf.box", box_size, 1);            /* small/medium/large */
static CONFIG_INT("mfconf.tolerance", tolerance, 4);     /* percent of peak */
static CONFIG_INT("mfconf.beep", confirm_beep, 0);
static CONFIG_INT("mfconf.meter", show_meter, 1);

static struct mf_tracker tracker;
static int last_score = -1;
static int last_luma;
static int frozen_count;
static unsigned int last_hash;
static int drawn;               /* something of ours is on screen */
static int drawn_box_size = -1;
static int focus_grid=4, drawn_grid=4, measured_size=-1;

#define FROZEN_LIMIT 40         /* ~2 s of identical samples = no live image */

/* Box size as a fraction of the image: 1/8, 1/5, 1/3 */
static int box_div(int size) { return size == 0 ? 8 : size == 1 ? 5 : 3; }

static int is_5d4;
static const char *src_name = "none";

static struct vram_info *get_lv_image(void)
{
    struct vram_info *vr = get_yuv422_vram();
    src_name = vr && vr->vram ? (is_5d4 ? "Imac1" : "ML core") : "none";
    return vr;
}

/*
 * Returns a sharpness score >= 0, or -1 if the buffer is unusable.
 * UYVY 4:2:2 layout: luma is at odd byte offsets (x * 2 + 1).
 */
static int measure_sharpness(int *mean_luma)
{
    struct vram_info *vr = get_lv_image();
    if (!vr || !vr->vram || vr->width < 64 || vr->height < 64 || vr->pitch < vr->width * 2)
        return -1;

    unsigned int hash = 0;
    int score = mf_measure_at(vr->vram, vr->width, vr->height, vr->pitch,
                           box_div(box_size), mean_luma, &hash, focus_grid);
    if (score < 0) return -1;

    /* A buffer that never changes is not a live image (wrong address or
     * Live View paused). Real sensor noise always changes some pixels. */
    if (hash == last_hash) frozen_count++;
    else frozen_count = 0;
    last_hash = hash;
    if (frozen_count >= FROZEN_LIMIT) return -1;

    return score;
}

static int should_run(void)
{
    if (!enabled || !lv) return 0;
    if (lens_filter == 1 && lens_info.lens_exists) return 0;
    if (trigger == 1 && !get_halfshutter_pressed()) return 0;
    return 1;
}

static int can_draw(void)
{
    return lv && !gui_menu_shown() && display_is_on();
}

static void box_geometry(int size, int grid, int *x, int *y, int *w, int *h)
{
    int div = box_div(size);
    *w = os.x_ex / div;
    *h = os.y_ex / div;
    *x = os.x0 + (os.x_ex - *w) / 2 + (grid%3-1)*(os.x_ex/4);
    *y = os.y0 + (os.y_ex - *h) / 2 + (grid/3-1)*(os.y_ex/4);
}

static void erase_overlay(void)
{
    if (!drawn) return;
    int x, y, w, h;
    box_geometry(drawn_box_size, drawn_grid, &x, &y, &w, &h);
    bmp_draw_rect(COLOR_EMPTY, x, y, w, h);
    bmp_draw_rect(COLOR_EMPTY, x + 1, y + 1, w - 2, h - 2);
    /* label and bar are centred under the box and may be wider than it */
    bmp_fill(COLOR_EMPTY, x + w / 2 - 110, drawn_grid>=6 ? y-46 : y + h + 6, 220, 40);
    drawn = 0;
}

static void draw_overlay(enum mf_focus_status st)
{
    int x, y, w, h;
    if (drawn && (drawn_box_size != box_size || drawn_grid != focus_grid)) erase_overlay();
    box_geometry(box_size, focus_grid, &x, &y, &w, &h);

    int color = st == MF_CONFIRMED ? COLOR_GREEN1 :
                st == MF_UNAVAILABLE ? COLOR_RED : COLOR_WHITE;
    bmp_draw_rect(color, x, y, w, h);
    bmp_draw_rect(st == MF_CONFIRMED ? COLOR_GREEN1 : COLOR_BLACK, x + 1, y + 1, w - 2, h - 2);

    const char *label =
        st == MF_CONFIRMED  ? "  IN FOCUS  " :
        st == MF_SHARPER    ? "  sharper > " :
        st == MF_SOFTER     ? "< turn back " :
        st == MF_SEARCHING  ? " rack focus " :
                              " no LV image";
    int ty = focus_grid>=6 ? y-46 : y + h + 6;
    int tw = bmp_string_width(FONT_MED, label);
    int tx = x + (w - tw) / 2;
    bmp_printf(FONT(FONT_MED, color, COLOR_BLACK), tx, ty, "%s", label);

    if (show_meter)
    {
        /* Bar: current sharpness relative to the best seen. */
        int bw = COERCE(w, 120, 200), bx = x + (w - bw) / 2, by = ty + 26, bh = 6;
        int fill = 0;
        if (tracker.initialized && tracker.peak > 0 && st != MF_UNAVAILABLE)
            fill = COERCE(tracker.smoothed * bw / tracker.peak, 0, bw);
        if (fill > 0) bmp_fill(color, bx, by, fill, bh);
        if (fill < bw) bmp_fill(COLOR_GRAY(30), bx + fill, by, bw - fill, bh);
    }

    drawn = 1;
    drawn_box_size = box_size;
    drawn_grid=focus_grid;
}

/* Menu callbacks post the latest command. Never clear a newer command
 * that arrived after the shoot task read the previous one. */
static int take_menu_request(volatile int *slot)
{
    uint32_t irq = cli();
    int request = *slot;
    *slot = 0;
    sei(irq);
    return request;
}

#include "marks_ui.h"
#include "dof_ui.h"
#include "guide_ui.h"
#include "path_ui.h"
#include "preset_ui.h"
#include "framing_ui.h"
#include "crop_ui.h"
#include "bracket_ui.h"
#include "shot_ui.h"
#include "match_ui.h"
#include "sequence_ui.h"
#include "record_ui.h"
#include "continuity_ui.h"
#include "scene_ui.h"
#include "property.h"
#include "notify_box.h"
#include "exposure_ui.h"
#include "cine_ei_ui.h"
#include "ramp_ui.h"
#include "interval_ui.h"
#include "focus.h"
#include "review_ui.h"
#include "shoot_clock_ui.h"
#include "travel_ui.h"

static unsigned int mf_poll(unsigned int ctx)
{
    (void) ctx;
    if (is_5d4) { angle_poll(); ei_poll(); }
    if (is_5d4) { marks_poll(); path_poll(); travel_poll(); framing_poll(); grid_poll(); template_poll(); sequence_poll(); hdr_prompt_poll(); cue_poll(); health_poll(); scene_poll(); watch_poll(); }

    if (!should_run())
    {
        mf_reset(&tracker);
        last_score = -1;
        frozen_count = 0;
        if (drawn && can_draw()) erase_overlay();
        if (!lv) drawn = 0;     /* screen is rebuilt when leaving LV */
        return 0;
    }

    int point=is_5d4 ? get_config_var("5d4.lcd.point") : 0;
    int grid=point<1 || point>8 ? 4 : point<=4 ? point-1 : point;
    if (grid!=focus_grid || measured_size!=box_size)
    {
        mf_reset(&tracker);
        frozen_count=0;
        focus_grid=grid;
        measured_size=box_size;
    }
    int luma = 0;
    int score = measure_sharpness(&luma);
    enum mf_focus_status prev = tracker.status;
    enum mf_focus_status st = mf_track(&tracker, score, luma, tolerance);
    last_score = score;
    last_luma = luma;

    if (confirm_beep && st == MF_CONFIRMED && prev != MF_CONFIRMED)
        beep();

    if (can_draw()) draw_overlay(st);
    return 0;
}

static MENU_UPDATE_FUNC(mf_status)
{
    if (!enabled) return;
    if (!lv)
    {
        MENU_SET_WARNING(MENU_WARN_ADVICE, "Works in Live View only. Viewfinder confirmation needs a chipped lens or AF-confirm adapter.");
        return;
    }
    const char *s =
        tracker.status == MF_CONFIRMED ? "in focus" :
        tracker.status == MF_SHARPER   ? "sharper" :
        tracker.status == MF_SOFTER    ? "softer" :
        tracker.status == MF_SEARCHING ? "searching" : "no image";
    MENU_SET_RINFO("%s", s);
    if (tracker.status == MF_UNAVAILABLE && enabled)
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "No changing Live View image found (buffer frozen or not readable).");
}

static MENU_UPDATE_FUNC(mf_debug_update)
{
    MENU_SET_VALUE("%d", last_score);
    MENU_SET_RINFO("pk %d fl %d Y %d", tracker.peak >> 4, tracker.floor >> 4, last_luma);
}

static MENU_UPDATE_FUNC(mf_source_update)
{
    if (is_5d4)
    {
        /* Imac sampling pauses while the menu is open. */
        MENU_SET_VALUE("%s", src_name);
        MENU_SET_HELP("Last source. Close menu in idle FHD25 or 4K25 movie LV.");
        return;
    }
    struct vram_info *vr = get_lv_image();
    MENU_SET_VALUE("%s", src_name);
    if (vr && vr->vram)
        MENU_SET_RINFO("%x %dx%d", (uint32_t) vr->vram, vr->width, vr->height);
}

static struct menu_entry mf_menu[] = {{
    .name = "MF Confirm",
    .priv = &enabled,
    .max = 1,
    .update = mf_status,
    .help = "Focus confirmation for manual lenses (Live View, any lens).",
    .help2 = "Turn the focus ring through focus; the box turns green at peak.",
    .children = (struct menu_entry[]) {
        { .name = "Lenses", .priv = &lens_filter, .max = 1,
          .choices = CHOICES("All", "Chipless only"),
          .help = "Chipless only: stay off when an electronic lens is attached." },
        { .name = "Active", .priv = &trigger, .max = 1,
          .choices = CHOICES("Always in LV", "Half-press"),
          .help = "When to measure and show the indicator." },
        { .name = "Box size", .priv = &box_size, .max = 2,
          .choices = CHOICES("Small", "Medium", "Large"),
          .help = "Area used to judge focus. 5D4 uses LCD aid focus point." },
        { .name = "Tolerance", .priv = &tolerance, .min = 1, .max = 20,
          .unit = UNIT_PERCENT,
          .help = "How close to the sharpest point counts as in focus.",
          .help2 = "Lower = stricter. Use 2-3% for wide apertures." },
        { .name = "Beep", .priv = &confirm_beep, .max = 1,
          .help = "Beep when focus is reached (not while recording)." },
        { .name = "Sharpness bar", .priv = &show_meter, .max = 1,
          .help = "Show current sharpness relative to the best seen." },
        { .name = "Score (debug)", .update = mf_debug_update,
          .icon_type = IT_ALWAYS_ON,
          .help = "Raw sharpness score, peak, floor and mean luma." },
        { .name = "Image source", .update = mf_source_update,
          .icon_type = IT_ALWAYS_ON,
          .help = "Which Live View buffer is read, its address and size." },
        MENU_EOL,
    },
}};

static unsigned int mf_init(void)
{
    is_5d4 = is_camera("5D4", "1.3.3");
    mf_reset(&tracker);
    menu_add("Focus", mf_menu, COUNT(mf_menu));
    if (is_5d4)
    {
        menu_add("Focus", marks_menu, COUNT(marks_menu));
        menu_add("Focus", guide_menu, COUNT(guide_menu));
        menu_add("Focus", travel_menu, COUNT(travel_menu));
        menu_add("Focus", preset_menu, COUNT(preset_menu));
        menu_add("Focus", path_menu, COUNT(path_menu));
        menu_add("Focus", dof_menu, COUNT(dof_menu));
        menu_add("Overlay", framing_menu, COUNT(framing_menu));
        menu_add("Overlay", template_menu, COUNT(template_menu));
        menu_add("Shoot", bracket_menu, COUNT(bracket_menu));
        menu_add("Shoot", shot_menu, COUNT(shot_menu));
        menu_add("Shoot", match_menu, COUNT(match_menu));
        menu_add("Shoot", continuity_menu, COUNT(continuity_menu));
        menu_add("Movie", angle_menu, COUNT(angle_menu));
        menu_add("Movie", ei_menu, COUNT(ei_menu));
        menu_add("Shoot", ramp_menu, COUNT(ramp_menu));
        menu_add("Shoot", exposure_menu, COUNT(exposure_menu));
        menu_add("Shoot", clock_menu, COUNT(clock_menu));
        menu_add("Shoot", sequence_menu, COUNT(sequence_menu));
        menu_add("Movie", scene_menu, COUNT(scene_menu));
        menu_add("Movie", canon_menu, COUNT(canon_menu));
        menu_add("Shoot", burst_menu, COUNT(burst_menu));
        menu_add("Shoot", cue_menu, COUNT(cue_menu));
        menu_add("Shoot", pace_menu, COUNT(pace_menu));
        menu_add("Shoot", review_menu, COUNT(review_menu));
        menu_add("Focus", watch_menu, COUNT(watch_menu));
        menu_add("Overlay", grid_menu, COUNT(grid_menu));
    }
    return 0;
}

static unsigned int mf_deinit(void)
{
    if (is_5d4)
    {
        framing = 0;
        photo_pattern = 0;
        movie_template=photo_template=0;
        template_poll();
        grid_poll();
        framing_poll();
        marks_erase();
        guide_erase();
        path_erase();
        scene_erase();
        health_erase();
        menu_remove("Overlay", framing_menu, COUNT(framing_menu));
        menu_remove("Overlay", template_menu, COUNT(template_menu));
        menu_remove("Shoot", bracket_menu, COUNT(bracket_menu));
        menu_remove("Shoot", shot_menu, COUNT(shot_menu));
        menu_remove("Shoot", match_menu, COUNT(match_menu));
        menu_remove("Shoot", continuity_menu, COUNT(continuity_menu));
        menu_remove("Movie", angle_menu, COUNT(angle_menu));
        menu_remove("Movie", ei_menu, COUNT(ei_menu));
        ei_release();
        menu_remove("Shoot", ramp_menu, COUNT(ramp_menu));
        menu_remove("Shoot", exposure_menu, COUNT(exposure_menu));
        menu_remove("Shoot", clock_menu, COUNT(clock_menu));
        menu_remove("Shoot", sequence_menu, COUNT(sequence_menu));
        menu_remove("Movie", scene_menu, COUNT(scene_menu));
        menu_remove("Movie", canon_menu, COUNT(canon_menu));
        menu_remove("Shoot", burst_menu, COUNT(burst_menu));
        menu_remove("Shoot", cue_menu, COUNT(cue_menu));
        menu_remove("Shoot", pace_menu, COUNT(pace_menu));
        menu_remove("Shoot", review_menu, COUNT(review_menu));
        menu_remove("Focus", watch_menu, COUNT(watch_menu));
        menu_remove("Overlay", grid_menu, COUNT(grid_menu));
        menu_remove("Focus", dof_menu, COUNT(dof_menu));
        menu_remove("Focus", marks_menu, COUNT(marks_menu));
        menu_remove("Focus", guide_menu, COUNT(guide_menu));
        menu_remove("Focus", travel_menu, COUNT(travel_menu));
        menu_remove("Focus", preset_menu, COUNT(preset_menu));
        menu_remove("Focus", path_menu, COUNT(path_menu));
    }
    menu_remove("Focus", mf_menu, COUNT(mf_menu));
    return 0;
}

MODULE_INFO_START()
    MODULE_INIT(mf_init)
    MODULE_DEINIT(mf_deinit)
MODULE_INFO_END()

MODULE_CBRS_START()
    MODULE_CBR(CBR_SHOOT_TASK, mf_poll, 0)
MODULE_CBRS_END()

MODULE_CONFIGS_START()
    MODULE_CONFIG(enabled)
    MODULE_CONFIG(lens_filter)
    MODULE_CONFIG(trigger)
    MODULE_CONFIG(box_size)
    MODULE_CONFIG(tolerance)
    MODULE_CONFIG(confirm_beep)
    MODULE_CONFIG(show_meter)
    MODULE_CONFIG(preset_key)
    MODULE_CONFIG(preset_1)
    MODULE_CONFIG(preset_2)
    MODULE_CONFIG(preset_3)
    MODULE_CONFIG(preset_4)
    MODULE_CONFIG(preset_5)
    MODULE_CONFIG(preset_6)
    MODULE_CONFIG(preset_7)
    MODULE_CONFIG(preset_8)
MODULE_CONFIGS_END()
