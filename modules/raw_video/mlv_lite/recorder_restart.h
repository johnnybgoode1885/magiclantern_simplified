/* Cooperative handoff on the 5D4 ML core. The bridge can only submit a
 * request while the recorder is parked. No borrowed PTP pointer survives
 * the callback. A successful task_create is the ownership transfer. */
static volatile unsigned restart_phase, restart_parked;
static volatile unsigned restart_when, restart_old, restart_new, restart_generation;
static volatile int restart_hold_lv;
static void raw4k_task(void);

static int restart_idle(void)
{
    return task_running && raw_video_enabled_ptr && raw_lossless_ptr &&
        lv && !lv_paused && is_movie_mode() && lv_movie_select == 2 &&
        !RECORDING && !ml_shutdown_requested && !sensor_cleaning &&
        !gui_state && !gui_menu_shown() && !lens_info.job_state && !get_halfshutter_pressed() &&
        !session_active && !ml_only && !ml_rec_request &&
        !review_mode && !review_drawn && !browse_request &&
        !srm_held && srm_late < 0 && !srm_release_errors &&
        !fhd_capture_run && !fhd_capture_alive && fhd_copy_slot < 0 && !fhd_alloc_count &&
        !lj_cap_run && !lj_enc_run && !lj_cap_alive && !lj_enc_alive &&
        !lj_hb_run && !lj_hb_alive[0] && !lj_hb_alive[1] &&
        !lj_in_job && !lj_writing && !lj_engine_dead && !lj_aud_take &&
        lj_qhead == lj_qtail && !rp && !rp_on;
}

ml_cbr_action mlv_lite_5d4_restart(const char *event, void *data)
{
    struct raw_restart *r = data;
    if (!r || !task_running) return ML_CBR_CONTINUE;
    if (r->submit)
    {
        if (!restart_idle()) return ML_CBR_STOP;
        unsigned now = get_ms_clock();
        uint32_t irq = cli();
        if (!usb_pending && restart_parked && restart_phase != RR_QUEUED && restart_phase != RR_STARTING)
        {
            restart_when = now;
            restart_phase = RR_QUEUED;
            r->phase = RR_QUEUED;
        }
        sei(irq);
    }
    else
    {
        r->phase = restart_phase;
        r->previous = restart_old;
        r->current = restart_new;
        r->generation = restart_generation;
    }
    return ML_CBR_STOP;
}

/* Called only by the successor. Keep boot-lifetime semaphores, audio
 * callbacks, fault latches, settings and the last take/replay intact. */
static void restart_enter(void)
{
    restart_hold_lv = 1;
    restart_new = get_current_task_id();
    if (!restart_idle() || !restart_new || restart_new == restart_old)
    {
        restart_phase = RR_REFUSED;
        return;
    }
    fhd_ring_reset(&fhd_ring);
    lj_qhead = lj_qtail = lj_captured = lj_encoded_next = 0;
    lj_auto_mode = lj_event = 0;
    lj_alloc_area = lj_alloc_pos = 0;
    lj_lvr_since = 0;
    meter.valid = 0;
    memcpy(status, "Idle", 5);
    restart_generation++;
    restart_phase = RR_READY;
}

static void restart_worker(void)
{
    restart_enter();
    raw4k_task();
}

/* No waiting on another task while interrupts are masked. On failure
 * the original worker keeps ownership. Never fall back to reboot. */
static int restart_handoff(void)
{
    if (restart_phase != RR_QUEUED) return 0;
    if ((unsigned)(get_ms_clock() - restart_when) > 250 || !restart_idle())
    {
        restart_phase = RR_REFUSED;
        return 0;
    }
    restart_phase = RR_STARTING;
    restart_old = get_current_task_id();
    restart_new = 0;
    unsigned id = task_create("raw4k_task", 0x1c, RAW4K_STACK_BYTES, restart_worker, 0);
    if (id && !(id & 1)) return 1;
    restart_phase = RR_REFUSED;
    return 0;
}
