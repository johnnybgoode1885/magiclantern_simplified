/* Execute production MLV writer calls only. No encoder, sensor or card. */
#define MLV_5D4_RECORDER
#define USB_LJ_MIRROR
#include "../../raw_video/mlv_lite/mlv_lite_5d4.c"
char camera_model[32] = "Canon EOS 5D Mark IV";
uint32_t camera_model_id;
static struct output take;
static uint64_t total;

/* Replace the parked DryOS supervisor and sensor only. */
void fixture_usb_notify(void *data)
{
    /* Live View and recorder state come from fixture_restart_setup. */
    mlv_lite_5d4_usb(USB_ONLY_EVENT, data);
}

int fixture_writer(unsigned kind, uint8_t *src, unsigned size)
{
    switch (kind)
    {
        case 1:
            take = (struct output){0};
            out_width = 1920; out_height = 1080; out_bpp = 14;
            out_black = 2048; out_white = 16383;
            out_lj92 = out_audio_ch = 1;
            out_rawc_y = 3;
            fps_nom = 25000;
            session_guid = 100;
            memcpy(take.base, "B:/TEST.MLV", 12);
            if (usb_pending)
            {
                usb_running = 1;
                const struct lj_window *w = lj_window_for(0);
                out_width = w->width;
                out_height = w->height;
                lj_aud_bytes_out = lj_aud_frames = 0;
                return take.ok = write_headers(NULL,0,0,0);
            }
            return open_chunk(&take);
        case 2:
        {
            if (!take.ok || size < sizeof(mlv_vidf_hdr_t)) return 0;
            uint32_t base = (uintptr_t)src & 0x3fffffffu;
            lj_nareas = 1;
            lj_area_start[0] = base;
            lj_area_end[0] = base + size;
            lj_q[0].hdr = base;
            lj_q[0].addr = base + sizeof(mlv_vidf_hdr_t);
            lj_q[0].end = base + size;
            lj_q[0].frame = take.frames; lj_q[0].tick = 100 + take.frames*40000;
            int written = 0;
            return lj_write_run(&take, 0, 1, 100, &written, ~0u) && written == 1;
        }
        case 3:
            return take.ok && size > sizeof(mlv_audf_hdr_t) &&
                   lj_aud_emit(&take, (mlv_audf_hdr_t *)src, size - sizeof(mlv_audf_hdr_t), &total);
        case 4:
            if (usb_pending)
            {
                if (usb_emit(0,NULL,0,0)) return 0;
                usb_done(take.ok && take.frames && lj_aud_frames);
                return 1;
            }
            close_chunk(&take);
            usbplus_lj_v1(4, NULL, 0, 0);
            return take.ok && take.frames == 1;
        default: return 0;
    }
}

/* Drive the production callback and worker with an idle movie fixture.
 * The ARM scheduler stub yields when the real successor parks in msleep. */
void fixture_restart_setup(unsigned fault)
{
    static int enabled = 1, format = 1;
    raw_video_enabled_ptr = &enabled;
    raw_lossless_ptr = &format;
    task_running = fault != 1;
    restart_parked = fault != 2;
    session_active = fault == 3;
    ml_rec_request = fault == 4;
    review_mode = fault == 5;
    srm_late = fault == 6 ? 0 : -1;
    lj_in_job = fault == 7;
    lj_writing = fault == 8;
    lj_engine_dead = fault == 9;
    lj_aud_take = fault == 10;
    lj_qhead = 15;
    lj_qtail = fault == 11 ? 14 : 15;
    lj_aud_on = 1;
    lj_aud_wpos = 99;
    meter.valid = 1;
    fhd_capture_alive = fault == 12;
    lj_enc_alive = fault == 13;
}
void fixture_restart_notify(void *data)
{
    mlv_lite_5d4_restart(RAW_RESTART_EVENT, data);
}
int fixture_restart_tick(unsigned fault)
{
    if (restart_phase != RR_QUEUED) return -1;
    restart_parked = 0;
    if (fault == 14) ml_rec_request = 1;
    if (fault == 15) restart_when -= 251;
    return restart_handoff();
}
int fixture_restart_ok(void)
{
    return restart_phase == RR_READY && restart_parked && restart_hold_lv &&
        !lj_qhead && !lj_qtail && !meter.valid && lj_aud_on && lj_aud_wpos == 99 &&
        raw4k_enabled && raw_lossless == 1;
}
