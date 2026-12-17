#include "recovery.h"
extern volatile uint32_t ml_5d4_debug_beat, ml_5d4_crash_count;
extern int ml_5d4_recovery_request(void);
static struct recovery_watch recovery;

static int recovery_enable(int enable)
{
    uint32_t now = get_ms_clock();
    if (enable && (!assert_hook_installed || !ml_5d4_debug_beat ||
        ml_shutdown_requested || sensor_cleaning || RECORDING)) return 0;
    if (enable)
    {
        struct remote_raw raw = { .action = REMOTE_STATUS };
        ml_notify_cbr(REMOTE_RAW_EVENT, &raw);
        if (!raw.accepted || raw.busy || raw.pending) return 0;
    }
    uint32_t irq = cli();
    if (enable)
        recovery_arm(&recovery, now, ml_5d4_crash_count, assert_count, ml_5d4_debug_beat);
    else if (recovery.stage != REC_SPENT)
        recovery = (struct recovery_watch){0};
    int ok = recovery.stage != REC_SPENT;
    sei(irq);
    return ok;
}

static MENU_SELECT_FUNC(recovery_select)
{
    if (!recovery_enable(recovery.stage == REC_OFF))
        NotifyBox(2000, "Recovery unavailable");
}

static MENU_UPDATE_FUNC(recovery_update)
{
    static const char *const labels[] = {"Off", "Armed", "Waiting", "Countdown", "Spent"};
    MENU_SET_VALUE("%s", labels[recovery.stage]);
}

static int recovery_busy(void)
{
    return usb_service != USB_PTP || usb_extended_busy() || usb_blocked() ||
           usb_trace_downloading || usb_trace_state == USB_TRACE_IN_RAM ||
           usb_trace_state == USB_TRACE_ARMED || usb_trace_state == USB_TRACE_WAITING ||
           usb_writes || ml_shutdown_requested || sensor_cleaning || lens_info.job_state ||
           gui_menu_shown() || gui_state || get_halfshutter_pressed() || battery_level_bars < 2;
}

/* Called by clock_task after assertion logging, never by the exception handler.
 * A skipped poll, missing recorder, or ownership conflict cancels the countdown. */
static void recovery_poll(void)
{
    if (recovery.stage == REC_OFF || recovery.stage == REC_SPENT) return;
    if (recovery.stage == REC_COUNTDOWN && gui_menu_shown())
    {
        recovery_enable(0);
        return;
    }
    struct remote_raw raw = { .action = REMOTE_STATUS };
    if (!usb_transaction && !recovery_busy()) ml_notify_cbr(REMOTE_RAW_EVENT, &raw);
    int busy = !raw.accepted || raw.busy || raw.pending || recovery_busy();
    uint32_t now = get_ms_clock();
    uint32_t irq = cli();
    unsigned before = recovery.stage;
    int restart = recovery_step(&recovery, now, ml_5d4_crash_count, assert_count,
                                ml_5d4_debug_beat, busy || usb_transaction);
    int warn = before != REC_COUNTDOWN && recovery.stage == REC_COUNTDOWN;
    sei(irq);
    if (warn) NotifyBox(3000, "Fault: reboot in 10s. Open ML to cancel.");
    if (restart && usb_enter())
    {
        raw = (struct remote_raw){ .action = REMOTE_STATUS };
        ml_notify_cbr(REMOTE_RAW_EVENT, &raw);
        if (raw.accepted && !raw.busy && !raw.pending && !recovery_busy() &&
            (recovery.cause != REC_HEARTBEAT || recovery.beat == ml_5d4_debug_beat))
            ml_5d4_recovery_request();
        usb_files_leave();
    }
}

static int recovery_control(struct ptp_context *ctx, unsigned cmd, struct ptp_msg *r, int idle)
{
    if (cmd && ((!idle && cmd == 1) || usb_service != USB_PTP ||
                !recovery_enable(cmd == 1))) return 0;
    uint32_t words[] = {recovery.stage, recovery.cause, ml_5d4_debug_beat,
                        ml_5d4_crash_count, assert_count};
    return rawusb_send_log(ctx, r, (uint8_t *)words, sizeof(words));
}
