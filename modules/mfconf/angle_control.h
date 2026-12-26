/* 5D4.133 adapter. Only mf_poll dispatches Tv, never a property or GUI callback. */
#include "angle_lock.h"
static int angle_index=2,light_index;
static const unsigned target_angles[]={3600,2700,1800,1728,1440,900,450};

#ifndef ANGLE_TEST
extern volatile int lv_5d4 __attribute__((weak));
extern volatile int video_mode_hdr __attribute__((weak));
extern volatile int video_mode_hdr_request __attribute__((weak));
extern int mlv_lite_5d4_busy(void) __attribute__((weak));
static int (*volatile angle_raw_busy)(void) = mlv_lite_5d4_busy;
#endif

/* Volatile menu command, not a CONFIG_INT. The shoot task owns the controller. */
static volatile int angle_enabled;
static volatile int angle_fault;
static struct angle_control angle_ctrl;

static int angle_movie_m(void)
{
    return is_movie_mode() && lv_movie_select == LVMS_ENABLE_MOVIE &&
           shooting_mode == SHOOTMODE_M;
}

static int angle_normal(void)
{
#ifndef ANGLE_TEST
    if (!&lv_5d4 || !&video_mode_hdr || !&video_mode_hdr_request) return 0;
#endif
    return angle_movie_m() && lv_5d4 && !lv_paused && !video_mode_crop &&
           video_mode_hdr == 0 && video_mode_hdr_request == -1;
}

static void angle_toggle_lock(void)
{
    if (angle_enabled) { angle_enabled = 0; return; }
    if (!angle_normal() || RECORDING || !movie_min_den(planned_fps()) ||
        !prop_request_change_allowed(PROP_SHUTTER))
        return;
    angle_fault = 0;
    angle_enabled = 1;
}

static unsigned angle_target(void)
{
    unsigned i = angle_index;
    return i < COUNT(target_angles) ? target_angles[i] : 0;
}

/* Raw Tv alone can be the lens initialization placeholder. Require the
 * converted label published by the lens property handler as well. */
static unsigned angle_read_tv(void)
{
    unsigned tv = lens_info.raw_shutter;
    if (tv < 88 || tv > 160 || !lens_info.shutter ||
        lens_info.shutter != values_shutter[tv-15]) return 0;
    return tv;
}

static int angle_ready(void)
{
    return angle_enabled && angle_normal() && NOT_RECORDING &&
           !ml_shutdown_requested && !sensor_cleaning && !gui_state &&
           !(icu_uilock & 0xffff) &&
           !gui_menu_shown() && !get_halfshutter_pressed() &&
           !lens_info.job_state && job_state_ready_to_take_pic() &&
           (!angle_raw_busy || !angle_raw_busy()) &&
           prop_request_change_allowed(PROP_SHUTTER);
}

static void angle_poll(void)
{
    if (!angle_enabled)
    {
        angle_ctrl.phase = ANGLE_IDLE;
        return;
    }
    /* A frame-rate switch can restart LV. Keep the lock through that
     * interruption, but never carry it into photo or automatic exposure. */
    if (!angle_movie_m() || ml_shutdown_requested)
    {
        angle_enabled = 0;
        angle_ctrl.phase = ANGLE_IDLE;
        return;
    }
    unsigned fps = planned_fps(), target = angle_target();
    unsigned observed = angle_read_tv();
    struct angle_plan plan = angle_lock_plan(fps, target, values_shutter);
    unsigned tv = angle_step(&angle_ctrl, get_ms_clock(), fps, target,
                             observed, plan.tv, angle_ready());
    if (angle_ctrl.phase == ANGLE_FAILED)
    {
        angle_enabled = 0;
        angle_fault = 1;
        angle_ctrl.phase = ANGLE_IDLE;
        if (NOT_RECORDING) NotifyBox(2000, "Angle lock off: check Canon Tv");
        return;
    }
    if (!tv) return;
    if (!angle_ready() || fps != planned_fps() || target != angle_target() ||
        observed != angle_read_tv())
    {
        angle_ctrl.phase = ANGLE_IDLE;
        return;
    }
    prop_request_change(PROP_SHUTTER, &angle_ctrl.request, sizeof(angle_ctrl.request));
}
