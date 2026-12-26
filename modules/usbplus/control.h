/* Versioned diagnostics for opcode A1E9. Keep all host offsets relative to
 * module-owned memory. No property writes, host-selected addresses or MMIO. */
#define USB_CONTROL_BASE 0x55535000u
#define USB_CONTROL_CAP  (0x1d800u | (usb_waiting() ? 0x2000u : 0u))
#define USB_SCRATCH_MAX  65536u
static uint8_t *usb_scratch;

static void usb_scratch_release(void)
{
    if (usb_scratch) fio_free(usb_scratch);
    usb_scratch = NULL;
    usb_scratch_size = 0;
}

/* Old data is retained until the entire replacement has arrived and its
 * checksum matches. A rejected upload still needs to consume its data. */
static int usb_scratch_set(struct ptp_context *ctx, int allowed)
{
    if (!ctx->get_data_size || !ctx->recv_data) return 0;
    int n = ctx->get_data_size(ctx->handle);
    if (n <= 4 || n > (int)USB_SCRATCH_MAX + 4 || !allowed)
        return rawusb_discard(ctx, n);
    uint8_t *next = fio_malloc(n);
    if (!next) return rawusb_discard(ctx, n);
    unsigned size = (unsigned)n - 4;
    int first = n > 65536 ? 65536 : n;
    if (ctx->recv_data(ctx->handle, next, first, NULL, NULL) ||
        (n > first && ctx->recv_data(ctx->handle, next + first, n - first, NULL, NULL)))
    {
        fio_free(next);
        return 0;
    }
    uint32_t crc;
    memcpy(&crc, next + size, 4);
    if (crc != rawusb_crc32(next, size))
    {
        fio_free(next);
        return 0;
    }
    usb_scratch_release();
    usb_scratch = next;
    usb_scratch_size = size;
    return 1;
}

static int usb_state(struct ptp_context *ctx, struct ptp_msg *r)
{
    /* The host checks magic, revision, exact length and CRC. Sample cached
     * properties only. Card sizes represent last received events. */
    /* usb_enter owns this buffer through the synchronous send. */
    static uint32_t words[56];
    words[0] = USB_CONTROL_BASE;
    words[1] = 1;
    words[2] = get_ms_clock();
    words[3] = (unsigned)usb_service;
    words[4] = !!usb_mounted;
    words[5] = !!usb_writes;
    words[6] = !!files_ready;
    words[7] = usb_stream_active() || usb_mirror_active();
    words[8] = !!lv;
    words[9] = !!is_movie_mode();
    words[10] = __recording;
    words[11] = __recording_custom;
    words[12] = video_mode_resolution;
    words[13] = video_mode_fps;
    words[14] = lv_movie_select;
    words[15] = shooting_mode;
    words[16] = gui_state;
    words[17] = af_mode;
    words[18] = drive_mode;
    words[19] = metering_mode;
    words[20] = battery_level_bars;
    words[21] = efic_temp;
    words[22] = shutter_count;
    words[23] = shutter_count_plus_lv_actuations;
    words[24] = lens_info.lens_id;
    words[25] = lens_info.focal_len;
    words[26] = lens_info.focus_dist;
    words[27] = lens_info.aperture;
    words[28] = lens_info.shutter;
    words[29] = lens_info.iso;
    words[30] = lens_info.iso_auto;
    words[31] = lens_info.ae;
    words[32] = lens_info.wb_mode;
    words[33] = lens_info.kelvin;
    words[34] = lens_info.picstyle;
    words[35] = lens_info.IS;
    words[36] = raw_info.width;
    words[37] = raw_info.height;
    words[38] = raw_info.pitch;
    words[39] = raw_info.bits_per_pixel;
    words[40] = raw_info.black_level;
    words[41] = raw_info.white_level;
    words[42] = usb_icu_current;
    words[43] = usb_icu_unlock_requests;
    words[44] = usb_trace_state;
    words[45] = assert_count;
    words[46] = usb_scratch_size;
    words[47] = avail_shot;
    memset(words+48, 0, 6*sizeof(*words));
    words[54] = pic_quality;
    words[55] = shooting_type;
    for (int card = 0; card < 2; card++)
    {
        uint64_t bytes = 0;
        if (get_card_free_bytes(get_card(card), &bytes))
        {
            words[48+3*card] = 1;
            words[49+3*card] = (uint32_t)bytes;
            words[50+3*card] = (uint32_t)(bytes >> 32);
        }
    }
    return rawusb_send_log(ctx, r, (uint8_t *)words, sizeof(words));
}

#include "remote.h"
#include "ml-cbr.h"
extern void fake_simple_button(int code);
extern bool get_halfshutter_pressed(void);
extern int fps_5d4_timing(unsigned *clocks, unsigned *lines);

static __attribute__((noinline)) int remote_request(struct ptp_context *ctx, unsigned action, struct ptp_msg *r, int idle)
{
    if (usb_service != USB_PTP || usb_extended_busy() || !usb_cable_in() ||
        rawusb_stopping || ml_shutdown_requested) return 0;
    if (action != REMOTE_STATUS && action != TEST_STOP &&
        (!idle || sensor_cleaning || get_halfshutter_pressed())) return 0;

    struct remote_raw raw = { .action = REMOTE_STATUS };
    ml_notify_cbr(REMOTE_RAW_EVENT, &raw);
    if (action == REMOTE_STATUS)
    {
        unsigned clocks = 0, lines = 0;
        if (lv && is_movie_mode() && !fps_5d4_timing(&clocks, &lines))
            clocks = lines = 0;
        uint32_t words[] = { action, !!lv, !!gui_menu_shown(), !!is_movie_mode(),
            lv_movie_select, raw.accepted, raw.enabled, raw.format, raw.verify,
            raw.sound, raw.pending, raw.busy, clocks, lines };
        return rawusb_send_log(ctx, r, (uint8_t *)words, sizeof(words));
    }
    if ((raw.pending || raw.busy) && action != TEST_STOP) return 0;
    if (action == PHOTO_ON || action == PHOTO_OFF)
    {
        if (gui_state || gui_menu_shown() || is_movie_mode() || lv_movie_select != 1)
            return 0;
        /* BGMT_LV is also Record in movie mode. */
        if (!!lv != (action == PHOTO_ON)) fake_simple_button(0x1e);
    }
    else if (action == MENU_ON || action == MENU_OFF)
    {
        if (action == MENU_ON) gui_open_menu();
        else gui_stop_menu();
    }
    else
    {
        /* Battery bars are advisory for the timed take. Keep recorder readiness checks. */
        if (!raw.accepted) return 0;
        raw.action = action;
        raw.accepted = 0;
        ml_notify_cbr(REMOTE_RAW_EVENT, &raw);
        if (!raw.accepted) return 0;
    }
    r->param_count = 1;
    r->param[0] = USB_CONTROL_BASE + action;
    return 1;
}

#include "recovery_control.h"
#include "task_utils.h"
#include "tskmon.h"

/* Keep the PTP transaction until a different recorder task acknowledges.
 * An absent/older recorder, timeout or changed counter is never success. */
static int usb_restart_recorder(struct ptp_msg *r, int idle)
{
    if (!idle || !usb_ptp_active() || recovery_busy() || recovery.stage != REC_OFF ||
        RECORDING || !lv || lv_paused || !is_movie_mode() || lv_movie_select != 2)
        return 0;
    int shots = shutter_count, cycles = shutter_count_plus_lv_actuations;
    struct raw_restart rr = { .submit = 1 };
    ml_notify_cbr(RAW_RESTART_EVENT, &rr);
    if (rr.phase != RR_QUEUED) return 0;
    for (int i = 0; i < 50; i++)
    {
        msleep(10);
        rr = (struct raw_restart){0};
        ml_notify_cbr(RAW_RESTART_EVENT, &rr);
        if (rr.phase != RR_QUEUED && rr.phase != RR_STARTING) break;
    }
    if (rr.phase != RR_READY || !rr.previous || !rr.current || rr.previous == rr.current ||
        !usb_ptp_active() || !lv || lv_paused || RECORDING || lv_movie_select != 2 ||
        !is_movie_mode() || shots != shutter_count || cycles != shutter_count_plus_lv_actuations)
        return 0;
    r->param_count = 4;
    r->param[0] = USB_CONTROL_BASE + 55;
    r->param[1] = rr.previous;
    r->param[2] = rr.current;
    r->param[3] = rr.generation;
    return 1;
}

/* One normal restart of the idle camera, asked for by the host. Live View and
 * movie mode may be on: on 2026-12-26 Live View itself was stuck. The host tool
 * asks for that explicitly.
 * It loads nothing, so it also works while a probe that cannot be unloaded is
 * held (a compressor job that never ended). The core accepts one request for
 * each boot. The reply only says that Canon was asked. */
static int usb_restart_camera(struct ptp_msg *r, int idle)
{
    struct remote_raw raw = { .action = REMOTE_STATUS };
    if (!idle || !usb_ptp_active() || recovery_busy() || RECORDING) return 0;
    ml_notify_cbr(REMOTE_RAW_EVENT, &raw);
    if (!raw.accepted || raw.busy || raw.pending || !ml_5d4_recovery_request()) return 0;
    r->param_count = 2;
    r->param[0] = USB_CONTROL_BASE + 56;
    r->param[1] = 1;
    return 1;
}

static int usb_control_request(struct ptp_context *ctx, uint32_t page, struct ptp_msg *r)
{
    int idle = !usb_waiting() && !usb_blocked() && !usb_mounted && !usb_stream_active() && !usb_disconnect_pending;
    if (page >= USB_CONTROL_BASE + 48 && page <= USB_CONTROL_BASE + 50)
        return recovery_control(ctx, page - USB_CONTROL_BASE - 48, r, idle);
    if (page >= USB_CONTROL_BASE + REMOTE_STATUS && page <= USB_CONTROL_BASE + TEST_STOP)
        return remote_request(ctx, page - USB_CONTROL_BASE, r, idle);
    if (page >= USB_CONTROL_BASE + 16 && page < USB_CONTROL_BASE + 16 + USB_RAMDISK)
    {
        int mode = page - (USB_CONTROL_BASE + 16);
        /* The PTP wrapper already owns usb_transaction. No remote write enable. */
        if (!idle || (mode == USB_FILES && !files_ready)) return 0;
        usb_files_forget();
        usb_writes = 0;
        usb_service = usb_last_service = mode;
        r->param[0] = page;
        r->param_count = 1;
        return 1;
    }
    switch (page - USB_CONTROL_BASE)
    {
        case 0: return usb_state(ctx, r);
        case 55: return usb_restart_recorder(r, idle);
        case 56: return usb_restart_camera(r, idle);
        case 54:
        {
            /* Return the most recent sample. Never scan the active stack
             * here. The monitor samples on a subsequent task switch. */
            uint32_t id = get_current_task_id(), used, remaining;
            tskmon_stack_get_max(id, &used, &remaining);
            if (!RECORDING) tskmon_stack_check(id);
            r->param_count = 4;
            r->param[0] = page;
            r->param[1] = id;
            r->param[2] = used;
            r->param[3] = remaining;
            return 1;
        }
        case 51: /* Read without claiming the connection. */
        case 52: /* Disable */
        case 53: /* Enable on next connection */
            if (page != USB_CONTROL_BASE + 51)
            {
                if (!idle || !usb_ptp_active() || sensor_cleaning) return 0;
                /* Off from the host means PTP. Keep a choice remembered
                 * on the camera if asking was already off. */
                if (page == USB_CONTROL_BASE + 52 && usb_chooser) usb_default = USB_PTP;
                usb_chooser = page == USB_CONTROL_BASE + 53;
            }
            r->param_count = 2;
            r->param[0] = page;
            r->param[1] = !!usb_chooser;
            return 1;
        case 1: return usb_scratch_set(ctx, idle);
        case 2: return idle && usb_scratch && rawusb_send_log(ctx, r, usb_scratch, usb_scratch_size);
        case 3:
            if (!idle) return 0;
            usb_scratch_release();
            return 1;
        case 4:
        {
            /* 5D4 1.3.3 FIO_GetDeviceName (FE494ECE) checks this RAM
             * slot for id 4. Never follow it or invoke a provider. */
            uint32_t present = !!*(volatile uint32_t *)0x941c;
            return rawusb_send_log(ctx, r, (uint8_t *)&present, sizeof(present));
        }
        case 7:
        {
            uint32_t stats[]={disk_written,disk_verified,disk_packets,disk_max_packet,disk_rx_error};
            return rawusb_send_log(ctx,r,(uint8_t *)stats,sizeof(stats));
        }
        case 6:
        {
            uint32_t stats[]={disk_state,disk_result,disk_commands};
            return rawusb_send_log(ctx,r,(uint8_t *)stats,sizeof(stats));
        }
        case 5:
        {
            uint32_t diagnostics[] = {popup.visible, popup.cursor, usb_wheel_events,
                usb_last_wheel, usb_paint_count, usb_restores, usb_save_failures,
                usb_restore_skips};
            return rawusb_send_log(ctx, r, (uint8_t *)diagnostics, sizeof(diagnostics));
        }
        default: return 0;
    }
}
