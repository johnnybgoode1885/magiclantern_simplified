/* 5D4 1080p25 lossless RAW (14-bit LJ92) — target ≥24.976 fps (Canon 25.00).
 * Included by mlv_lite_5d4.c.
 *
 * LTKIDS 2248×1265 packed RAW14 to a single LJ92 slice, 25 fps.
 * Hold lv_save_raw(1). Capture = PepperPack2 kick into ML ring. Steal-after-prime
 * false-triggered — disabled until continuous ch8 is proven another way.
 * RAM / engine registers only; nothing persistent. */

#include "fhd_lj_verify.h"
#include "fhd_profile.h"
static int rp_batch_menu;
#include "lj_budget.h"
#include "lj_select.h"
static int lj_table_advice, lj_suggested_format;
static unsigned lj_stock_bits, lj_alt_bits;
static int adaptive_io, budget_from, budget_to;
static unsigned budget_crop;
static struct card_info *budget_card;
#include "fhd_neighbors.h"
static struct row_check lj_rows;
#include "fhd_lj_huffman.h"

#define LJ_W(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define LJ_P0 ((volatile uint32_t *)0x56a30)
#define LJ_GEOM_REC  0x04f00f5eu           /* 2248×1265 packed (LTKIDS) — Canon 1080p source */
#define LJ_EDMAC 0xd0026400u
#define LJ_RING_BASE 6
#define LJ_RING_MAX 15
#define LJ_RSLOT ((uint32_t)LJ_INPUT_STRIDE)
#define LJ_OUTMAX 0x00500000u              /* > one uncompressed 2248×1265 frame */
#define LJ_ALIGN 0x1000u
#define LJ_RUN_MAX 6                       /* ~16 MB card writes */
#define LJ_QMAX 512                        /* allow deep queues with a multi-chunk shoot suite */
#define LJ_STALL_US 50000                  /* v39: jobs finish in <= 24 ms; 90 ms cost 2-3 frames per stall. use one attempt per frame */
#define LJ_ATTEMPTS 3
#define LJ_EMPTY 0xffffffffu
#define LJ_SPILL_Q 8                       /* only used if write_live */

static int *raw_lossless_ptr, *lj_prewrite_ptr;
#define raw_lossless (*raw_lossless_ptr)
static int *lj_area_ptr;
static const struct lj_window *lj_active_window;

static uint32_t lj_param_mem, lj_thumb;
static uint32_t lj_ring[LJ_RING_MAX], lj_scratch;
static int lj_nring;
static int lj_start_requested(void);
static int lj_shoot_link(const void *link)
{
    uint32_t p = (uintptr_t)link - __builtin_offsetof(struct memChunk, prev);
    return p < 0x04000000 && srm_valid_ram(p, sizeof(struct memChunk));
}

static int lj_shoot_signature(const char *s, const char *expected)
{
    uintptr_t p = (uintptr_t)s;
    return p >= 0xfe000000u && p <= 0xfffffff7u && !memcmp(s, expected, 9);
}

#include "lj_shoot.h"
#include "lj_shoot_async.h"
#define LJ_AREAS (SRM_MAX_GRANTS + LJ_SHOOT_CHUNKS)
static uint32_t lj_area_start[LJ_AREAS], lj_area_end[LJ_AREAS];
static int lj_nareas;
static struct memSuite *lj_suite;
static uint32_t lj_shoot_restored, lj_shoot_before, lj_shoot_after, lj_shoot_want, lj_shoot_bytes, lj_shoot_us;

/* General manager, distinct from the first-job list at ctx+0x78.
 * The firmware's aggregate is an admission hint, never a lease. */
static uint32_t lj_shoot_available(void)
{
    uint32_t ctx = srm_context();
    if (!ctx || SRM_WORD(ctx + 0x264)) return 0;
    uint32_t mgr = SRM_WORD(ctx + 0x80);
    if (mgr >= 0x04000000 || !srm_valid_ram(mgr, 20)) return 0;
    uint32_t bytes = SRM_WORD(mgr + 16);
    return bytes <= 0x40000000u ? bytes : 0;
}

static void lj_shoot_release(void)
{
    if (!lj_suite) return;
    shoot_free_suite(lj_suite);
    lj_shoot_restored = lj_shoot_available();
    lj_suite = NULL;
}

static uint32_t lj_shoot_floor;
static uint32_t lj_shoot_grant_us, lj_shoot_submit_us, lj_srm_us;
static const char *lj_shoot_result;

static void lj_shoot_begin(int mode)
{
    lj_shoot_restored = lj_shoot_before = lj_shoot_after = lj_shoot_want = 0;
    lj_shoot_bytes = lj_shoot_us = lj_shoot_grant_us = lj_shoot_submit_us = 0;
    lj_shoot_result = "skip";
    if (!mode || !ml_only || lj_nareas != SRM_MAX_GRANTS || srm_late >= 0 ||
        !lj_start_requested()) return;
    lj_shoot_before = lj_shoot_available();
    /* RAW+JPEG photo quality shrinks this pool by about 330 MB. */
    if (lj_shoot_before < (320u << 20))
        NotifyBox(4000, "RAW buffer short: Canon photo quality RAW");
    uint32_t want = lj_shoot_request(lj_shoot_before, mode);
    if (!want) { lj_shoot_result = "reserve"; return; }
    uint32_t begin = get_us_clock();
    if (!lj_shoot_submit(want, begin)) { lj_shoot_result = "busy"; return; }
    lj_shoot_submit_us = (uint32_t)get_us_clock() - begin;
    lj_shoot_floor = lj_shoot_reserve(mode, want);
    lj_shoot_want = want;
}

static void lj_shoot_finish(void)
{
    if (!lj_shoot_want) return;
    uint32_t begin = get_us_clock();
    if (!lj_shoot_collect(&lj_suite, &lj_shoot_grant_us))
        lj_shoot_result = "late";
    else if (!lj_suite)
        lj_shoot_result = "denied";
    else
    {
        lj_shoot_after = lj_shoot_available();
        int n = 0;
        if (!lj_start_requested())
            lj_shoot_result = "cancel";
        else if (lj_shoot_after < lj_shoot_floor)
            lj_shoot_result = "reserve";
        else
        {
            n = lj_shoot_layout(lj_suite, lj_shoot_want, srm_slot, srm_held,
                                lj_area_start + lj_nareas, lj_area_end + lj_nareas);
            lj_shoot_result = n ? "used" : "layout";
        }
        if (!n)
        {
            /* A rejected lease must not stall the four-grant fallback. */
            lj_loan.state = LJ_RETURNING;
            FreeMemoryResource(lj_suite, lj_shoot_returned, 0);
            lj_suite = NULL;
        }
        for (int i = 0; i < n; i++, lj_nareas++)
            lj_shoot_bytes += lj_area_end[lj_nareas] - lj_area_start[lj_nareas];
    }
    lj_shoot_us = lj_shoot_submit_us + ((uint32_t)get_us_clock() - begin);
}

static uint32_t lj_q_max;          /* v36: most encoded frames waiting for the card */
static int lj_lvr_count;

#include "fhd_lj_store.h"
#include "lj_precapture.h"
static struct pre_watch lj_watch;
static volatile unsigned lj_auto_mode, lj_event;
static unsigned lj_origin_frame;
_Static_assert(!(LJ_QMAX & (LJ_QMAX-1)), "power of two queue");
static struct lj_record lj_q[LJ_QMAX];
static uint32_t lj_published[LJ_QMAX];
static volatile uint32_t lj_qhead, lj_qtail;
static volatile uint32_t lj_captured, lj_encoded_next;
static uint32_t lj_tick[LJ_RING_MAX];
static uint8_t lj_ok[LJ_RING_MAX];
static int lj_verify_menu, lj_verify;
/* Verify only. Sample existing property caches, never request a change.
 * One producer at a time: session start, capture task, then session end.
 * Keep the endpoints even if exposure changes on every frame. */
struct lj_exposure {
    int frame;
    uint32_t tick;
    int iso, auto_iso, tv, av;
};
static struct lj_exposure lj_exp[64];
static unsigned lj_exp_count, lj_exp_dropped;
static void lj_exposure_note(int frame, uint32_t tick)
{
    struct lj_exposure cur = {frame, tick, lens_info.raw_iso, lens_info.raw_iso_auto,
                              lens_info.raw_shutter, lens_info.raw_aperture};
    if (frame > 0 && lj_exp_count)
    {
        const struct lj_exposure *prev = &lj_exp[lj_exp_count-1];
        if (prev->iso == cur.iso && prev->auto_iso == cur.auto_iso &&
            prev->tv == cur.tv && prev->av == cur.av) return;
    }
    if (lj_exp_count >= COUNT(lj_exp) - 1 && frame >= 0)
    {
        lj_exp_dropped++;
        return;
    }
    if (lj_exp_count < COUNT(lj_exp)) lj_exp[lj_exp_count++] = cur;
}

static struct lj_samples lj_source[LJ_RING_MAX];
static struct lj_history lj_history[2];
static uint32_t lj_changed_count, lj_write_count;
static struct lj_batch_trace {
    uint32_t first, last, started, elapsed, bytes;
    int wrote;
} lj_batches[LJ_TRACE_N];
static volatile unsigned lj_canon_conflict;
static volatile int lj_cap_run, lj_cap_alive, lj_enc_run, lj_enc_alive;
static volatile uint32_t lj_alloc_area, lj_alloc_pos;
static volatile uint32_t lj_stats[8];
static uint32_t lj_enc_us_max, lj_enc_us_total;
/* Successful-job phase times: Set→unpack0x20, Start→SOI/EOI, Stop(). */
static uint32_t lj_unpack_us_total, lj_unpack_us_max;
static uint32_t lj_cbr_us_total, lj_cbr_us_max;
static uint32_t lj_stop_us_total, lj_stop_us_max;
static uint32_t lj_last_unpack_us, lj_last_cbr_us, lj_last_stop_us;
static uint32_t lj_stats_size_fallback, lj_last_guess;
static volatile uint32_t lj_slots[8] = { LJ_EMPTY, LJ_EMPTY, LJ_EMPTY, LJ_EMPTY, LJ_EMPTY, LJ_EMPTY, 0, 0 };
static struct semaphore *lj_sem;
static volatile uint32_t lj_done_count;
static volatile int lj_in_job, lj_writing;
static struct semaphore *lj_kick_mx;      /* held by a kick or an encode job */
static uint32_t lj_stall_writing, lj_stall_idle, lj_write_waits, lj_spurious;
static struct semaphore *lj_cap_sem, *lj_writer_sem;
static struct semaphore *lj_space_sem;   /* v40: writer frees queue space */
static uint32_t lj_bits = 14;
static volatile int lj_huff_error;
enum { LJ_HUFF_DHT = 3 };
static uint32_t lj_alloc_wait_us, lj_alloc_wait_max_us;
static uint32_t lj_queue_waits, lj_room_waits, lj_tail_moves, lj_tail_max;

static int lj_sem_ok(struct semaphore *s)
{
    return lj_sem_handle_ok((uintptr_t)s);
}

/* Canon allocates the completion record separately and reuses one
 * callback slot. An unacknowledged Start cannot be retried safely. */
static int lj_job_released(int started, int completed, uint32_t callbacks, uint32_t registered)
{
    return !registered && (started ? completed && callbacks == 1 : callbacks == 0);
}

static int lj_completion_record(uint32_t address)
{
    /* Canon allocates three aligned words. Accept both RAM banks and
     * their uncached aliases, excluding wrap and non-RAM addresses. */
    uint32_t physical = address & 0x3fffffffu;
    return !(address & 0x80000003u) && physical >= 0x1000 &&
           physical <= 0x40000000u - 3 * sizeof(uint32_t);
}

static void lj_done_cb(uint32_t r0, uint32_t r1)
{
    lj_slots[4] = r0;
    lj_slots[5] = r1;
    if (rp_on) rp_callback=rp_now();
    lj_done_count++;
    if (lj_sem)
        give_semaphore(lj_sem);
}

/* v34: v32 takes 2-3 have 2304-px rows in a 2248-px (LTKIDS) ch8 layout: 56 px shear per row.
 * lv_set_raw_wp(n) (FE1C2600 -> FE20CD52) stores the CAPT selector straight into P0[1]; ch8's size only follows at
 * an LV restart (MENU). The old end-of-take lv_set_raw_wp(2) therefore left selector 8 (2304 source) with a 2248
 * ch8 size. The size shadow was right. v33 compared a direct D0026410 read, which never matched: log it only. */
#define LJ_SEL_REC 0x2e
static uint32_t lj_geom_live, lj_geom_sh, lj_sel_start, lj_sel_bad, lj_sel_bad_val;
static uint32_t lj_shadow_base(void)
{
    return lj_shared_table(LJ_W(0x9fe8), LJ_W(0x41ac14b8));
}

static int lj_geom_ready(void)
{
    if (!lj_shadow_base()) return 0;
    lj_geom_live = LJ_W(LJ_EDMAC + 0x10);
    lj_geom_sh = shamem_read(0xd0026410);
    lj_sel_start = LJ_P0[1];
    /* LTKIDS only: the output size must be the same in every take. */
    return shamem_read(0xd003724c) == 0x20 && lj_geom_sh == LJ_GEOM_REC &&
           LJ_CAPTURE_BYTES <= LJ_RSLOT;
}

static uint32_t lj_enabled_ms, lj_prime_us, lj_audio_lead_us, lj_ring_us;
static unsigned lj_reused, lj_selected, lj_attempts;
static volatile int lj_save_raw_on;                 /* 1 after arm/test turned it on */

/* FE129AD4 updates the flag at [FE129E9C] + 4 itself. */
static void lj_enable_save_raw(void)
{
    call("lv_save_raw", 1);
    lj_enabled_ms = get_ms_clock();
    lj_save_raw_on = LJ_W(0xb7f8) == 1;
}

static void lj_disable_save_raw(void)
{
    call("lv_save_raw", 0);
    lj_save_raw_on = LJ_W(0xb7f8) == 1;
}

/* LTKIDS selection becomes active on the next Live View restart. */
static void lj_arm(void)
{
    call("lv_unpack_raw", 0);
    call("lv_set_raw_wp", 13);      /* LTKIDS → sticky 2248×1265 after MENU (ltkbench) */
    lj_save_raw_on = 0;
}

static void lj_disarm(void)
{
    lj_disable_save_raw();
    call("lv_set_raw_wp", 2);
}

static volatile uint32_t lj_kick_t, lj_job_ts, lj_job_e1;
/* v15: LV frame event E (ch41 preview address swap in the shared shadow) sampled by BOTH the capture task
 * (higher priority, spins near its frame end) and the encoder wait loop, so the stamp is not stale. */
static volatile uint32_t lj_e_last, lj_e_val;
static uint32_t lj_e1ok[24], lj_e1f[24];
static void lj_e_poll(void)
{
    uint32_t sb = lj_shadow_base();
    if (!sb) return;
    uint32_t ev = LJ_W(sb + 0x58c08);
    if (ev != lj_e_val)
    {
        uint32_t now = get_us_clock();
        if (lj_e_val) lj_e_last = now;
        lj_e_val = ev;
        if (lj_job_ts && !lj_job_e1 && now - lj_job_ts < 100000) lj_job_e1 = now;
    }
}
static uint32_t lj_start_ph, lj_fk, lj_fn, lj_ok_k, lj_ok_n, lj_fph[12], lj_okph[12];
/* v13: last kick offset vs job Start, 2 ms bins from -10 ms (bin 17 = out of range); skipped frame slots. */
/* v18: first error callbacks: code, ms after Start, card write in progress */
static uint32_t lj_errlog[8][3], lj_nerr;
static uint32_t lj_kok[18], lj_kf[18], lj_skips, lj_prev_ts, lj_skip_after_fail, lj_last_failed;
/* v29: encoder code-2 failures cluster where our capture kick (ch8 re-arm + PepperPack restart) lands within
 * ~-6..+6 ms of the job Start (all v26-v28 takes: ok jobs have the kick at Start+10..14). The kick follows the
 * previous capture's end, so its phase vs E is set by Canon and varies take to take. Guard: delay a kick that
 * would land < LJ_KG_AFTER after Start, if the measured inter-frame gap leaves room; the encoder does not
 * Start within LJ_KG_BEFORE after a kick. Gap = kick -> first ch8 write, extrapolated from two cursor polls. */
#define LJ_KG_AFTER  8000
#define LJ_KG_BEFORE 8000
#define LJ_KG_MARGIN 3000
#include "lj_standby.h"
static uint32_t lj_deferred, lj_white_retries;
static uint32_t lj_kd_n, lj_kd_max, lj_kd_skip, lj_kd_tight, lj_kwait, lj_gap_min, lj_gap_hist[22], lj_gap_n, lj_ke_hist[21];
static volatile uint32_t lj_kd_cur;
/* v31: torn-phase detection. a previous take kicked at E+0..6 with a measured gap of 0 on 516/518 kicks: ch8
 * was re-armed during sensor readout, so each capture = tail of frame k + inter-frame pause + head of k+1, and
 * completion again lands mid-readout (self-sustaining). A cursor pause inside a capture marks it torn: drop the
 * frame and delay the next kick until the real frame's readout ends (T_done + bytes_before_pause / rate). */
static uint32_t lj_torn, lj_resync_at, lj_resync_n;
static void lj_kick_guard(void)
{
    if (lj_resync_at)
    {
        uint32_t t = lj_resync_at;
        lj_resync_at = 0;
        lj_resync_n++;
        while ((int32_t)(t - get_us_clock()) > 12000)
            msleep(10);
        while ((int32_t)(t - get_us_clock()) > 0)
            lj_e_poll();
        lj_kd_cur = 0;
        return;                     /* kick now: start of the inter-frame pause */
    }
    uint32_t js = lj_job_ts;
    lj_kd_cur = 0;
    if (!js)
        return;
    uint32_t el = get_us_clock() - js;
    if (el >= LJ_KG_AFTER)
        return;
    uint32_t need = LJ_KG_AFTER - el;
    if (lj_gap_n < 4 || need + LJ_KG_MARGIN > lj_gap_min)
    {
        lj_kd_skip++;
        return;
    }
    uint32_t t0 = get_us_clock();
    while ((uint32_t)get_us_clock() - t0 < need)
        lj_e_poll();
    lj_kd_n++;
    lj_kd_cur = need;
    lj_kd_max = MAX(lj_kd_max, need);
}

/* Channel 8 is shared with Live View. A foreign cursor is never an
 * invitation to abort Canon's new transfer. Confirm both idle control
 * and a stationary cursor for more than one row before reusing memory. */
static uint32_t lj_idle_max_us;
static int lj_stop_capture(uint32_t base, uint32_t *offset, int submitted)
{
    uint32_t cursor = LJ_W(LJ_EDMAC + 8) & 0x3fffffffu;
    if (cursor - base >= LJ_RSLOT)
    {
        /* During takeover no ML transfer has started. Leave Canon alone
         * and allow another take without poisoning the encoder. */
        if (!submitted)
        {
            ml_rec_request = 0;
            return 0;
        }
        goto fault;
    }
    LJ_W(LJ_EDMAC) = 0;
    uint32_t start = get_us_clock(), stable = start;
    for (;;)
    {
        uint32_t control = LJ_W(LJ_EDMAC);
        uint32_t next = LJ_W(LJ_EDMAC + 8) & 0x3fffffffu;
        uint32_t now = get_us_clock();
        uint32_t elapsed = now - start;
        if (next - base >= LJ_RSLOT) goto fault;
        if (control || next != cursor) stable = now;
        else if (now - stable >= 64)
        {
            lj_idle_max_us = MAX(lj_idle_max_us, elapsed);
            if (offset) *offset = next - base;
            return 1;
        }
        cursor = next;
        /* A slow stop may cross blanking. Yield after the short poll,
         * but retain ownership until stable or a full 25p period expires. */
        if (elapsed >= FHD_PERIOD_US)
        {
            lj_idle_max_us = MAX(lj_idle_max_us, elapsed);
            break;
        }
        if (elapsed >= 2000) msleep(1);
    }
fault:
    lj_engine_dead = 1;
    ml_rec_request = 0;
    return 0;
}

static int lj_kick_to(uint32_t sb, uint32_t base, uint32_t *off_out)
{
    if (lj_engine_dead || !sb || sb != lj_shadow_base() || !lj_capture_address(base) ||
        LJ_P0[1] != LJ_SEL_REC || LJ_W(sb + 0x26410) != LJ_GEOM_REC)
    {
        /* Let the writer drain outstanding frames. Avoid a tight retry
         * loop in the higher-priority capture task after a mode switch. */
        if (lj_cap_run) ml_rec_request = 0;
        return 0;
    }
    lj_kick_t = get_us_clock();
    {
        uint32_t el = lj_e_last, ph = lj_kick_t - el;
        lj_ke_hist[(el && ph < 42000) ? ph / 2000 : 20]++;
    }
    uint32_t g_t1 = 0, g_o1 = 0, g_done = 0, r_dt = 0, r_do = 0, p_off = 0, prev_poll = 0;
    if (LJ_W(LJ_EDMAC))
    {
        /* Only take over the expected Canon target during priming. */
        uint32_t canon = LJ_W(sb + 0x26408) & 0x3fffffffu;
        if (lj_cap_run || !lj_capture_address(canon))
        {
            ml_rec_request = 0;
            return 0;
        }
        if (!lj_stop_capture(canon, NULL, 0)) return 0;
    }
    LJ_W(LJ_EDMAC + 8) = base;
    LJ_W(LJ_EDMAC) = 1;
    LJ_W(0xd0037240) = 1;
    LJ_W(sb + 0x37240) = 1;
    uint32_t t0 = get_us_clock(), last = base, lm = t0, off = 0;
    /* Require a full frame — accepting (frame-pitch) fed flaky PreWin encodes. */
    for (;;)
    {
        lj_e_poll();
        uint32_t live = LJ_W(LJ_EDMAC + 8) & 0x3fffffff, now = get_us_clock();
        if (live - base >= LJ_RSLOT)
        {
            /* The cursor left the slot after submission. Never stop a
             * foreign transfer or release a potentially live target. */
            lj_engine_dead = 1;
            ml_rec_request = 0;
            return 0;
        }
        if (live == last && prev_poll && now - lm >= 3000 && !p_off &&
            live > base && live - base < LJ_CAPTURE_BYTES)
            p_off = live - base;            /* cursor stood still mid-capture: inter-frame pause */
        prev_poll = now;
        if (live != last) { last = live; lm = now; }
        if (!g_done && live > base && live - base < LJ_RSLOT)
        {
            uint32_t o = live - base;
            if (!g_t1) { g_t1 = now; g_o1 = o; }
            else if (now - g_t1 >= 2000 && o > g_o1)
            {
                /* extrapolate the time of the first write: t1 - o1 * dt / do */
                uint64_t back = (uint64_t)g_o1 * (now - g_t1) / (o - g_o1);
                r_dt = now - g_t1; r_do = o - g_o1;
                int32_t gap = (int32_t)(g_t1 - (uint32_t)back - lj_kick_t);
                g_done = 1;
                if (gap < 0) gap = 0;
                lj_gap_hist[MIN((uint32_t)gap / 1000, 21)]++;
                if (lj_kd_cur)
                {
                    if (gap < 1000) lj_kd_tight++;
                }
                /* v30: gaps < 2 ms come from kicks issued after the frame began (recovery/scratch kicks);
                 * v29 let one of them pin gap_min to 0, which disabled every delay. */
                else if (gap >= 2000)
                {
                    lj_gap_n++;
                    if ((uint32_t)gap < lj_gap_min)
                        lj_gap_min = gap;
                }
            }
        }
        /* A cursor below base, or past this slot, is not a finished frame. */
        if (live >= base && live - base < LJ_RSLOT)
        {
            off = live - base;
            if (off >= LJ_CAPTURE_BYTES)
            {
                if (rp_on && lj_cap_run && g_t1)
                {
                    rp_add(RP_dma_first,g_t1-t0);
                    rp_add(RP_dma_active,now-g_t1);
                }
                /* Do not truncate a wider active transfer into an apparent
                 * exact match. Allow a full row time for the cursor to move. */
                uint32_t settle = get_us_clock();
                while (off == LJ_CAPTURE_BYTES && LJ_W(LJ_EDMAC) &&
                       (uint32_t)get_us_clock() - settle < 64)
                {
                    lj_e_poll();
                    off = (LJ_W(LJ_EDMAC + 8) & 0x3fffffffu) - base;
                }
                if (!lj_stop_capture(base, &off, 1)) return 0;
                if (off_out) *off_out = off;
                /* Direct size reads are unreliable on this body. Check
                 * actual travel and the mode again after DMA stops. */
                if (off != LJ_CAPTURE_BYTES || sb != lj_shadow_base() ||
                    LJ_W(sb + 0x26410) != LJ_GEOM_REC || LJ_P0[1] != LJ_SEL_REC)
                {
                    lj_sel_bad++;
                    lj_sel_bad_val = LJ_P0[1];
                    if (lj_cap_run) ml_rec_request = 0;
                    return 0;
                }
                if (p_off)
                {
                    /* readout of the real frame ends after the p_off bytes we already have of it */
                    uint32_t w = r_do ? (uint32_t)((uint64_t)p_off * r_dt / r_do) : 20000;
                    lj_torn++;
                    lj_resync_at = now + MIN(w, 40000) + 500;
                    return 0;
                }
                return 1;
            }
        }
        if (now - lm > 100000 || now - t0 > 300000)
            break;
        if (off + 0x80000 < LJ_CAPTURE_BYTES)
            msleep(1);
    }
    lj_stop_capture(base, off_out, 1);
    return 0;
}

/* Wait until Pepper YUV (EDMAC41) is moving — ISO/Q menus leave it idle. */
static int lj_wait_live_preview(int timeout_ms)
{
    uint32_t a0 = LJ_W(0xd0058c08) & 0x3fffffff;
    uint32_t t0 = get_ms_clock();
    while ((int)(get_ms_clock() - t0) < timeout_ms)
    {
        uint32_t a = LJ_W(0xd0058c08) & 0x3fffffff;
        if (!lj_start_requested()) return 0;
        if (a && a != a0)
            return 1;
        msleep(10);
    }
    return 0;
}

/* Always sample the current Canon target, including after a phase retry.
 * The preview swap alone cannot establish where RAW readout ends. */
static int lj_prime_target(uint32_t sb)
{
    if (!lj_start_requested() || !sb || sb != lj_shadow_base() ||
        LJ_P0[1] != LJ_SEL_REC || LJ_W(sb + 0x26410) != LJ_GEOM_REC ||
        LJ_W(0xb7f8) != 1) return 0;
    uint32_t dest = LJ_W(sb + 0x26408);
    return !(dest & 0x80000000u) && lj_kick_to(sb,dest & 0x3fffffffu,0);
}

static int lj_prime_canon(void)
{
    uint32_t now = get_ms_clock(), sb0 = lj_shadow_base();
    lj_reused = lj_attempts = lj_warm_tries = lj_scratch_count = lj_first_ring = 0;
    lj_ready_edges = lj_preview.edges;
    lj_preview_age = lj_preview.table ? now-lj_preview.changed_ms : 0;
    int ready = lj_standby && lj_preview_ready(&lj_preview,sb0,now) &&
                LJ_W(0xd0058c08) && lj_save_raw_on && LJ_W(0xb7f8)==1;
    lj_preview_reset();
    if (!ready && !lj_wait_live_preview(800)) return 0;
    lj_selected = LJ_P0[1] == LJ_SEL_REC;
    if (lj_selected && ready && lj_start_requested())
    {
        /* A pause inside a transfer gives a measured next boundary.
         * Retry there once. Other failures take the conservative path. */
        for (int i=0; i<2 && lj_start_requested(); i++)
        {
            if (i) lj_kick_guard();
            lj_warm_tries++;
            if (lj_prime_target(sb0))
            {
                lj_reused = 1;
                return 1;
            }
            if (!lj_resync_at) break;
        }
        lj_selected = 0;
    }
    if (!lj_start_requested()) return 0;
    if (!lj_selected)
    {
        call("lv_set_raw_wp", 13);
        msleep(50);
        if (!lj_start_requested()) return 0;
    }
    lj_enable_save_raw();
    for (int i=0; i<8; i++)
    {
        if (!lj_start_requested()) return 0;
        msleep(50);
    }
    uint32_t sb = lj_shadow_base();
    for (int try = 0; try < 6; try++)
    {
        if (!lj_start_requested()) return 0;
        lj_attempts++;
        if (try == 3)
        {
            /* v34: no fallback to selector 0x8, it feeds 2304-px rows into the 2248 layout */
            call("lv_set_raw_wp", 13);
            msleep(50);
            if (!lj_start_requested()) return 0;
            lj_enable_save_raw();
            msleep(200);
        }
        if (!sb || sb != lj_shadow_base() || !lj_save_raw_on) return 0;
        if (lj_resync_at) lj_kick_guard();
        if (lj_prime_target(sb))
            return 1;
    }
    return 0;
}

/* After SRM ring exists: optional warm kick into slot 0. */
static int lj_prime_ring(void)
{
    uint32_t sb = lj_shadow_base(), off = 0;
    for (int try = 0; try < 3; try++)
    {
        if (!lj_start_requested()) return 0;
        if (lj_resync_at) lj_kick_guard();
        if (!lj_start_requested()) return 0;
        if (lj_kick_to(sb, lj_ring[0] & 0x3fffffff, &off))
        {
            lj_ring_end = get_us_clock();
            lj_ring_start = lj_kick_t;
            lj_ring_table = sb;
            return 1;
        }
        if (!lj_resync_at) msleep(20);
    }
    return 0;
}

/* ltkbench3 (HW): a job running across Canon LV's per-frame D0082408 write that SETS bit 28 dies (output DMA
 * and JpCore never finish); jobs started 0..4 ms after the bit-28 clear or 32..36 ms after it (i.e. just after
 * the set) all complete in 21.7 ms. So Start right after the 0->1 edge of bit 28: ~38 ms until the next one.
 * Sleep until shortly before the predicted edge, then watch it; fall back to watching a whole frame. */
static uint32_t lj_last_rise, lj_drain_floor;
static int lj_drain_window;
static uint32_t lj_phase_miss, lj_ready_late, lj_warmup_us, lj_hi_seen, lj_late_start, lj_sleeps;
/* Wait until setup is done (unpack shadow 0x20) AND we are just after the bit-28 rising edge. Sleeps while
 * the next edge is far away (setup completes meanwhile), spins only over the last ~6 ms. Returns 1 to Start.
 * *ready_us = time from t0 to the first observed ready. */
static int lj_wait_ready_phase(volatile uint32_t *unpack_shadow, uint32_t t0, uint32_t *ready_us)
{
    /* v6: start whenever D0082408 bit 28 is HIGH. ltkbench3: starts 32..44 ms after the clear (bit high from
     * the set at ~30 ms until the clear at 40 ms, plus 0..4 ms after it) all completed; the edge itself need not
     * be seen. v4/v5 waited for a 0->1 edge and lost a whole frame whenever the capture task (higher priority,
     * spinning near its frame end) hid the edge. */
    lj_drain_window = 0;
    uint32_t shb = lj_shadow_base();
    if (!shb) return 0;
    volatile uint32_t *c8 = (volatile uint32_t *)(shb + 0x82408);
    /* v9 (ltkbench8, 20/20): LV frame event E = ch41 (preview reader) address swap, seen in the shared shadow.
     * A job started E+2..E+10 ms finishes before the event ~5-7 ms ahead of the next E that kills running jobs. */
    *ready_us = 0;
    uint32_t ts = get_us_clock(), deferred_event = 0;
    /* After the last capture, nobody polls the preview while we wait for
     * a callback. The first changed address may be many ms old. Bound a
     * new edge between consecutive polls made by this attempt. */
    uint32_t previous_poll = 0, previous_event = 0, earliest = 0;
    int sampled = 0, bracketed = 0;
    for (;;)
    {
        int drain = !lj_cap_alive;
        uint32_t before = drain ? (uint32_t)get_us_clock() : 0;
        int ready = *unpack_shadow == 0x20;
        lj_e_poll();
        uint32_t el = lj_e_last;            /* snapshot before now: capture task may update it */
        /* One timestamp covers timeout, readiness and phase. Sample after E. */
        uint32_t now = get_us_clock();
        if (now - ts >= 300000) break;
        if (drain)
        {
            if (sampled && el != previous_event)
            {
                earliest = previous_poll;
                bracketed = 1;
            }
            previous_poll = before;
            previous_event = el;
            sampled = 1;
        }
        else if (!lj_cap_alive) continue; /* capture exited during this poll */
        if (!ready) continue;
        int hi = (*c8 & 0x10000000) != 0;
        if (!*ready_us) *ready_us = now - t0;
        uint32_t ph = now - el;
        int known = el && ph < 38000;   /* older: an E was missed, fall back to bit 28 */
        int kick_recent = now - lj_kick_t < LJ_KG_BEFORE;
        int window = known ? ph >= 2000 && ph <= 10000 : hi;
        /* Require the entire observed interval to fit the launch window.
         * A long preemption can invalidate even a newly observed swap. */
        if (drain && (!known || !bracketed || now - earliest > 10000)) window = 0;
        if (kick_recent && window)
        {
            lj_kwait++;
            continue;
        }
        /* 2232x936: when the observed preview swap and re-arm nearly
         * coincide, even Start at kick +8 ms timed out twice on job 51.
         * Skip the remainder of that launch window. Keep the usual
         * missed-event fallback and total timeout. Unsigned across wrap. */
        if (window && known &&
            (uint32_t)(lj_kick_t - el + 1000u) <= 2000u)
        {
            if (deferred_event != el) { lj_deferred++; deferred_event = el; }
            continue;
        }
        if (window)
        {
            if (!hi) lj_late_start++;
            lj_drain_window = drain;
            lj_drain_floor = earliest;
            lj_last_rise = now;
            lj_start_ph = known ? ph : 0xffffffff;
            return 1;
        }
        /* v10: ready but past the window: give the CPU to the card writer (lower priority) instead of
         * spinning; one 10 ms tick only while the next window (E+40+2 ms) is >= 22 ms away. */
        if (known && ph > 7000 && 42000 - ph >= 22000)
        {
            lj_sleeps++;
            msleep(10);
        }
    }
    lj_start_ph = LJ_EMPTY; /* timeout must not inherit the preceding launch */
    lj_phase_miss++;
    return lj_cap_alive && *unpack_shadow == 0x20;
}

/* A dispatch between acceptance and Start can consume the remaining
 * window. Also reject a live decision if the capture worker just exited. */
static inline int lj_launch_current(uint32_t now)
{
    return lj_cap_alive || (lj_drain_window && now-lj_drain_floor <= 10000);
}

static uint32_t lj_encode(uint32_t input, uint32_t out, uint32_t *us, struct lj_trace *job)
{
    if (lj_engine_dead)
        return 0;
    uint32_t prep=rp_now();
    uint32_t B = lj_param_mem, sb = lj_shadow_base();
    if (!sb) return 0;
    uint32_t in_phys = input & 0x3fffffff;
    uint32_t out_phys = out & 0x3fffffff;
    uint32_t out_uc = out_phys | 0x40000000; /* DMA output: read via uncached alias */
    volatile uint32_t *param = (void *)B, *rsc = (void *)(B + 0x100), *args = (void *)(B + 0x200);
    volatile uint32_t *list = (void *)(B + 0xc00);
    volatile uint32_t *degeen = (void *)(B + 0x400), *twain = (void *)(B + 0x800);
    memset((void *)B, 0, 0x1000);
    param[0] = LJ_CAPTURE_W;            /* Hsize: row step stays the captured pitch */
    param[1] = param[2] = out_width;
    param[3] = 0;
    param[5] = out_height;
    param[8] = 0;
    param[9] = 0;
    param[10] = out_width;
    param[11] = out_height;
    in_phys += lj_input_offset(lj_active_window);
    param[12] = 1;
    param[13] = B + 0x300; param[14] = (uint32_t)list;
    param[15] = in_phys; param[16] = lj_thumb & 0x3fffffff;
    list[0] = out_phys; list[1] = LJ_OUTMAX;
    rsc[3] = 0;                                 /* PreWinOn */
    rsc[5] = 0xfedf6948; rsc[6] = 4; rsc[7] = 42; rsc[8] = 21; rsc[9] = 12;
    /* DEGEEN unity = 0x200. Reduced levels still travel in a P=14 scan. */
    for (int i = 4; i < 8; i++) degeen[i] = 0x200u >> (14 - lj_bits);
    for (int i = 20; i < 24; i++) degeen[i] = (1u << lj_bits) - 1;
    for (int i = 0; i < 4; i++) twain[i] = 0x400;
    twain[8] = twain[9] = twain[10] = twain[11] = twain[13] = 0x80; twain[14] = 0x3fff;
    args[0] = (uint32_t)param; args[1] = (uint32_t)rsc; args[2] = (uint32_t)degeen;
    args[3] = (uint32_t)twain; args[5] = 0;
    void (*set)(volatile uint32_t *, void (*)(uint32_t, uint32_t)) = (void *)0xfe55e61f;
    void (*start)(void) = (void *)0xfe55e641;
    void (*stop)(void) = (void *)0xfe55e65b;
    volatile uint32_t *unpack_shadow = (volatile uint32_t *)(sb + 0x371fc);
    *unpack_shadow = 0;
    lj_slots[4] = lj_slots[5] = LJ_EMPTY;
    while (take_semaphore_now(lj_sem) == 0)
        ;
    /* Param block is cached SRM. Omar reads it after this job starts. */
    rp_elapsed(RP_parameters,prep);
    uint32_t clean=rp_now();
    dcache_clean(B, 0x1000);
    rp_elapsed(RP_cache_clean,clean);
    /* Drop a stale SOI so a failed job cannot be accepted as the previous JPEG. */
    *(volatile uint16_t *)out_uc = 0;
    uint32_t size = 0, t0 = get_us_clock(), count0 = lj_done_count;
    uint32_t unpack_us = 0, cbr_us = 0, stop_us = 0;
    int started = 0, completed = 0;
    int wrote_during = lj_writing;
    lj_in_job = 1;
    if (job) job->set = t0;
    set(args, lj_done_cb);
    rp_elapsed(RP_set,t0);
    /* Set is a message to Canon's own task: do not spin (Set->ready 21 ms while spinning;
     * ltkbench sleeping waits). Capture runs concurrently: no kick mutex (ltkbench C: 20/20 kicks
     * during encodes; failures were frame-phase, not overlap). */
    uint32_t misses = lj_phase_miss;
    int go = lj_wait_ready_phase(unpack_shadow, t0, &unpack_us);
    if (rp_on && go && lj_phase_miss==misses && unpack_us)
        rp_add(RP_phase_wait,lj_last_rise-t0-unpack_us);
    if (job)
    {
        job->ready = unpack_us;
        job->accepted = misses == lj_phase_miss && go ? lj_last_rise - t0 : LJ_EMPTY;
        job->gate = !go ? 0 : misses != lj_phase_miss ? 3 : lj_start_ph == LJ_EMPTY ? 2 : 1;
    }
    /* Canon Set populates param[13] and both Huffman banks on Omar.
     * Do not access the peripheral from the recorder CPU, even for readback.
     * Check both DHTs in the finished JPEG before publishing it instead. */
    int ready = go && *unpack_shadow == 0x20;
    struct rp_failure *failure = rp_on ? &rp->current_failure : NULL;
    if (failure)
    {
        failure->drain = !lj_cap_alive;
        failure->reason = !go ? RP_NO_PHASE : RP_NOT_READY;
    }
    if (ready && !lj_huff_error)
    {
        lj_job_e1 = 0;
        if (job)
        {
            uint32_t event = lj_e_last, kick = lj_kick_t;
            uint32_t now = get_us_clock();
            job->launch = now - t0;
            job->phase = lj_phase_at(event, now);
            job->kick_age = now - kick;
        }
        if (failure)
        {
            failure->phase = lj_start_ph;
            failure->kick_age = (uint32_t)get_us_clock() - lj_kick_t;
            failure->reason = RP_NO_COMPLETION;
        }
        uint32_t launch=(rp_on || !lj_cap_alive) ? (uint32_t)get_us_clock() : 0;
        if (!lj_launch_current(launch))
        {
            if (failure) { failure->reason=RP_EXPIRED; failure->drain=1; }
            if (job) job->launch=LJ_EMPTY;
            goto finish_set;
        }
        if (lj_engine_dead || lj_done_count != count0) goto finish_set;
        started = 1;
        start();
        uint32_t ts = get_us_clock();
        lj_job_ts = ts;
        for (;;)
        {
            int32_t left = (int32_t)(LJ_STALL_US - (get_us_clock() - ts));
            if (left <= 0)
                break;
            if (take_semaphore(lj_sem, MAX(left / 1000, 1)) != 0 || lj_done_count == count0)
                continue;
            if (rp_on)
            {
                rp->current_failure.wakes++;
                uint32_t cb=rp_callback;
                rp_add(RP_start_to_callback,cb-launch);
                rp_elapsed(RP_callback_wake,cb);
            }
            uint32_t rec = lj_slots[5], guess = 0, err = 0;
            /* A valid completion record acknowledges the job even if
             * its JPEG is damaged. Stop and check the relay/count before
             * retrying. Invalid pointers are never completion evidence. */
            if (lj_done_count - count0 != 1 || !lj_completion_record(rec))
            {
                lj_spurious++;
                break;
            }
            uint32_t rec_uc = rec | 0x40000000u;
            guess = LJ_W(rec_uc);
            err = LJ_W(rec_uc + 4);
            completed = 1;
            if (err)
            {
                if (failure) { failure->reason=RP_ENGINE_ERROR; failure->error=err; }
                if (job) job->error = err;
                if (lj_nerr < 8)
                {
                    lj_errlog[lj_nerr][0] = err;
                    lj_errlog[lj_nerr][1] = (get_us_clock() - ts) / 1000;
                    lj_errlog[lj_nerr][2] = lj_writing;
                }
                lj_nerr++;
                lj_spurious++;
                break;
            }
            const volatile uint8_t *p = (const volatile uint8_t *)out_uc;
            int soi = p[0] == 0xff && p[1] == 0xd8;
            int eoi = guess >= 0x1000 && guess <= LJ_OUTMAX &&
                      p[guess - 2] == 0xff && p[guess - 1] == 0xd9;
            if (!soi || !eoi)
            {
                if (failure) failure->reason=soi ? RP_NO_EOI : RP_NO_SOI;
                lj_spurious++;
                break;
            }
            if (!lj_matches_raster(p, guess, out_width, out_height))
            {
                if (failure) failure->reason=RP_RASTER;
                lj_spurious++;
                break;
            }
            if (!lj_dht_matches(p, guess, LJ_STOCK_DHT))
            {
                if (failure) failure->reason=RP_DHT;
                lj_huff_error = LJ_HUFF_DHT;
                break;
            }
            if (lj_white_mismatch(p,guess,lj_bits,(const volatile uint16_t *)(in_phys|0x40000000u)))
            {
                if (failure) failure->reason=RP_WHITE;
                lj_white_retries++;
                break; /* normal Stop and bounded retry of this pinned slot */
            }
            size = guess;
            break;
        }
        cbr_us = get_us_clock() - ts;
        {
            int kicked = (uint32_t)(lj_kick_t - ts) < cbr_us;
            uint32_t b = lj_start_ph == 0xffffffff ? 11 : MIN(lj_start_ph / 1000, 10);
            if (size) { if (kicked) lj_ok_k++; else lj_ok_n++; lj_okph[b]++; }
            else      { if (kicked) lj_fk++;   else lj_fn++;   lj_fph[b]++; }
            uint32_t e1 = lj_job_e1;
            lj_job_ts = 0;
            /* next E after Start, 2 ms bins 0..46, bin 23 = none/later */
            uint32_t eb = e1 ? MIN((e1 - ts) / 2000, 23) : 23;
            if (size) lj_e1ok[eb]++; else lj_e1f[eb]++;
            int32_t ko = (int32_t)(lj_kick_t - ts) + 10000;
            uint32_t kb = (ko >= 0 && ko < 34000) ? (uint32_t)ko / 2000 : 17;
            if (size) lj_kok[kb]++; else lj_kf[kb]++;
            if (lj_prev_ts && ts - lj_prev_ts > 60000)
            {
                uint32_t n = (ts - lj_prev_ts + 20000) / 40000 - 1;
                lj_skips += n;
                if (lj_last_failed) lj_skip_after_fail += n;
            }
            lj_prev_ts = ts;
            lj_last_failed = !size;
        }
        wrote_during |= lj_writing;
        if (!size)
        {
            if (wrote_during) lj_stall_writing++; else lj_stall_idle++;
        }
    }
finish_set:
    if (failure) failure->wait=cbr_us;
    *us = get_us_clock() - t0;
    {
        uint32_t t_stop = get_us_clock();
        stop();
        stop_us = get_us_clock() - t_stop;
    }
    /* Stop clears the relay at A054. Do not infer DMA completion from
     * that alone. Pin the input, parameters and output until restart
     * if Start had no matching completion, or extra callbacks arrived. */
    if (!lj_job_released(started, completed, lj_done_count - count0, LJ_W(0xa054)))
        lj_engine_dead = 1;
    if (lj_engine_dead || lj_huff_error)
    {
        size = 0;
        ml_rec_request = 0;
    }
    lj_last_unpack_us = unpack_us;
    lj_last_cbr_us = cbr_us;
    lj_last_stop_us = stop_us;
    if (job)
    {
        job->wait = cbr_us;
        job->stop = stop_us;
        job->huff = lj_huff_error;
    }
    lj_in_job = 0;
    return size;
}

static struct meter_delivery lj_meter;
static struct meter_raster lj_view;

static int lj_range_free(uint32_t a, uint32_t n)
{
    for (uint32_t i = lj_qtail; i != lj_qhead; i++)
    {
        uint32_t s = lj_q[i % LJ_QMAX].hdr, e = lj_q[i % LJ_QMAX].end;
        if (a < e && s < a + n)
            return 0;
    }
    return 1;
}

static uint32_t lj_alloc(uint32_t *out)
{
    uint32_t tail = lj_qtail, depth = lj_qhead - tail;
    if (depth >= LJ_QMAX) return 0;
    /* Same-CPU task handoff. A concurrent drain can only free more space. */
    __asm__ volatile ("" ::: "memory");
    uint32_t oldest = depth ? lj_q[tail % LJ_QMAX].hdr : 0;
    struct lj_place p = {lj_alloc_area, lj_alloc_pos, 0};
    if ((depth && !oldest) || !lj_room(&p, lj_area_start, lj_area_end, lj_nareas,
            oldest, sizeof(mlv_vidf_hdr_t), LJ_ALIGN, LJ_OUTMAX)) return 0;
    /* Verify mode retains the independent scan before any encoder launch. */
    if (lj_verify && !lj_range_free(p.pos, p.dma-p.pos+LJ_OUTMAX)) return 0;
    if (p.area!=lj_alloc_area || p.pos<lj_alloc_pos)
    {
        uint32_t tail_bytes = lj_area_end[lj_alloc_area]-lj_alloc_pos;
        lj_tail_moves++;
        if (tail_bytes>lj_tail_max) lj_tail_max=tail_bytes;
        if (rp_on) rp->skips+=tail_bytes;
    }
    lj_alloc_area = p.area;
    lj_alloc_pos = p.pos;
    *out = p.dma;
    return p.pos;
}

static void lj_encoder_task(void *unused)
{
    (void)unused;
    if (rp_on)
    {
        rp_elapsed(RP_encoder_spawn,rp->worker_start);
        if (rp_cpu) rp_cpu(2,NULL);
    }
    while (!lj_engine_dead && !lj_huff_error && (lj_enc_run || lj_encoded_next < lj_captured))
    {
        uint32_t f = lj_encoded_next;
        if (f >= lj_captured)
        {
            int woke=take_semaphore(lj_cap_sem, 20)==0;
            if (rp_on && woke && lj_encoded_next<lj_captured) rp_elapsed(RP_encoder_wake,rp_cap_signal);
            continue;
        }
        /* Order same-CPU task handoff around the volatile publication index. */
        __asm__ volatile ("" ::: "memory");
        int r = f % lj_nring;
        if (lj_ok[r])
        {
            uint32_t pos = 0, out = 0;
            uint32_t aw0 = 0;
            int waited = 0;
            uint32_t begin = rp_on ? get_us_clock() : 0;
            for (;;)
            {
                /* A drain during a failed reservation invalidates the result,
                 * even if it emptied the queue. Retry before sleeping. */
                uint32_t tail = lj_qtail;
                pos = lj_alloc(&out);
                if (pos) break;
                if (tail != lj_qtail) continue;
                if (tail == lj_qhead) break;
                if (!waited)
                {
                    /* Count the first blocked reservation per frame. A full
                     * descriptor ring can coincide with exhausted memory. */
                    if (lj_qhead-tail >= LJ_QMAX) lj_queue_waits++;
                    else lj_room_waits++;
                    aw0 = get_us_clock();
                    waited = 1;
                }
                /* Only a tail advance can change this reservation. A stale
                 * binary signal or timeout need not repeat the lease scan.
                 * Keep publishing pressure for PRE even after a timeout. */
                while (tail == lj_qtail)
                {
                    lj_stats[6]++;
                    if (lj_space_sem) take_semaphore(lj_space_sem, 20);
                    else msleep(5);
                }
            }
            if (waited)
            {
                uint32_t d = get_us_clock() - aw0;
                rp_add(RP_space_wait,d);
                lj_alloc_wait_us += d;
                if (d > lj_alloc_wait_max_us) lj_alloc_wait_max_us = d;
            }
            if (pos && lj_qhead - lj_qtail < LJ_QMAX)
            {
                uint32_t size = 0, us = 0, att = 0;
                uint32_t alloc = rp_on ? (uint32_t)get_us_clock()-begin : 0;
                while (att < LJ_ATTEMPTS && !size && !lj_engine_dead && !lj_huff_error)
                {
                    att++;
                    struct lj_trace trace;
                    if (lj_verify)
                        trace = (struct lj_trace){ .frame = f, .attempt = att,
                            .depth = lj_qhead - lj_qtail, .source = lj_source[r],
                            .phase = LJ_EMPTY, .launch = LJ_EMPTY, .kick_age = LJ_EMPTY };
                    uint32_t epoch = rp_on ? rp->write_epoch : 0;
                    int overlap=rp_on && lj_writing;
                    uint32_t enc_start=rp_now();
                    if (rp_on)
                        rp->current_failure=(struct rp_failure){
                            .frame=f, .attempt=att, .at=enc_start-rp_origin,
                            .phase=UINT32_MAX, .kick_age=UINT32_MAX, .drain=!lj_cap_alive };
                    size = lj_encode(lj_ring[r] & 0x3fffffff, out, &us, lj_verify ? &trace : NULL);
                    if (rp_on)
                    {
                        rp->attempts++;
                        if (!size)
                        {
                            unsigned index=rp->failed_attempts++;
                            if (index<RP_FAIL_LIMIT)
                            {
                                rp->current_failure.duration=rp_now()-enc_start;
                                rp->failures[index]=rp->current_failure;
                            }
                        }
                        rp_elapsed(overlap || epoch!=rp->write_epoch ? RP_overlap_encode : RP_no_write_encode,enc_start);
                    }
                    if (lj_verify)
                    {
                        trace.bytes = size;
                        /* M10 94e2eff module/m10_cine.c discards late-invalidated
                         * output. The 5D4 slot remains pinned until encoded_next.
                         * Never retry a changed source or touch a dead engine. */
                        if (!lj_engine_dead)
                        {
                            struct lj_samples after = lj_sample(
                                (const volatile uint16_t *)(lj_ring[r] | 0x40000000u), lj_active_window);
                            trace.changed = lj_changed(&trace.source, &after);
                        }
                        lj_remember(&lj_history[!size || trace.changed], &trace);
                        if (trace.changed)
                        {
                            lj_changed_count++;
                            size = 0;
                            break;
                        }
                    }
                    if (!size)
                        lj_stats[2]++;
                }
                if (lj_engine_dead)
                    break;    /* keep the input slot and unpublished output pinned */
                lj_stats[7] = MAX(lj_stats[7], att);
                if (size)
                {
                    RP_PUSH(e, f, begin-rp_origin, alloc, (uint32_t)get_us_clock()-begin,
                            us, lj_last_unpack_us, lj_last_cbr_us, lj_last_stop_us,
                            size, lj_qhead-lj_qtail, att);
                    lj_enc_us_total += us;
                    lj_enc_us_max = MAX(lj_enc_us_max, us);
                    lj_unpack_us_total += lj_last_unpack_us;
                    lj_unpack_us_max = MAX(lj_unpack_us_max, lj_last_unpack_us);
                    lj_cbr_us_total += lj_last_cbr_us;
                    lj_cbr_us_max = MAX(lj_cbr_us_max, lj_last_cbr_us);
                    lj_stop_us_total += lj_last_stop_us;
                    lj_stop_us_max = MAX(lj_stop_us_max, lj_last_stop_us);
                    uint32_t i = lj_qhead % LJ_QMAX;
                    lj_q[i].hdr = pos; lj_q[i].addr = out; lj_q[i].size = size;
                    lj_q[i].end = (out + size + 3) & ~3u;
                    lj_q[i].frame = f; lj_q[i].tick = lj_tick[r];
                    /* At most 3 pad bytes. Compare in the same address space:
                     * SRM bases are 0x4xxxxxxx, so a physical start against an
                     * uncached end walks about 1 GB. */
                    {
                        uint32_t n = lj_q[i].end - (out + size);
                        for (uint32_t b = 0; b < n; b++)
                            *(volatile uint8_t *)(((out + size + b) & 0x3fffffff) | 0x40000000) = 0;
                    }
                    if (strip && lj_cap_run)
                        review_sample(strip,f,(const volatile uint16_t *)(uintptr_t)
                                      (lj_ring[r]|0x40000000u),&lj_view);
                    if (lj_auto_mode && !lj_event && lj_cap_run &&
                        pre_event(&lj_watch,(const volatile uint16_t *)(uintptr_t)
                            (lj_ring[r]|0x40000000u),&lj_view,lj_tick[r],lj_auto_mode))
                        lj_event=1;
                    if (rp_on)
                    {
                        uint32_t bytes=lj_q[i].end-pos;
                        rp->padding+=bytes-size;
                        rp->live+=bytes;
                        uint32_t live=rp->live-rp->released;
                        if (live>rp->high) rp->high=live;
                    }
                    lj_alloc_pos = lj_q[i].end;
                    lj_published[i] = get_us_clock();
                    __asm__ volatile ("" ::: "memory");
                    lj_qhead = lj_qhead + 1;
                    /* Wake only on empty -> nonempty, after publishing the complete record. */
                    if (lj_writer_sem && lj_qhead - lj_qtail == 1)
                        give_semaphore(lj_writer_sem);
                    lj_q_max = MAX(lj_q_max, lj_qhead - lj_qtail);
                    lj_stats[1]++;
                    /* A deferred launch can leave the encoder one frame
                     * behind until stop. Sample the newest completed slot
                     * while encoded_next pins all outstanding inputs. */
                    uint32_t captured=lj_captured;
                    __asm__ volatile ("" ::: "memory");
                    if (lj_meter.mode && lj_cap_run && captured-f<=3 &&
                        (ml_rec_request==RAW_ARMED ||
                         (captured-f<=2 && lj_qhead-lj_qtail<=LJ_RUN_MAX)))
                    {
                        unsigned latest=(captured-1)%lj_nring;
                        uint32_t meter_begin_us=rp_now();
                        if (lj_ok[latest])
                            meter_offer(&lj_meter,(const volatile uint32_t *)(uintptr_t)
                                (lj_ring[latest] | 0x40000000u), &lj_view, lj_tick[latest], meter_time);
                        rp_elapsed(RP_meter,meter_begin_us);
                    }
                }
                else
                    lj_stats[3]++;
            }
            else
                lj_stats[3]++;
        }
        lj_encoded_next = f + 1;
    }
    lj_enc_alive = 0;
}

/* Capture and encode overlap on distinct slots. */
static void lj_capture_task(void *unused)
{
    (void)unused;
    if (rp_on)
    {
        rp_elapsed(RP_capture_spawn,rp->worker_start);
        if (rp_cpu) rp_cpu(1,NULL);
    }
    uint32_t sb = lj_shadow_base();
    uint32_t f = 0;
    /* A verified slot 0 can pass directly to the normal publication path.
     * Otherwise align on scratch. A clean, complete transfer establishes
     * phase. Keep the original two attempts for the cold path. */
    int use_ring = lj_ring_fresh(get_us_clock(),sb) && lj_start_requested() &&
                   LJ_P0[1]==LJ_SEL_REC && LJ_W(sb+0x26410)==LJ_GEOM_REC;
    for (int i = 0; !use_ring && i < 2 && lj_cap_run && ml_rec_request && !RECORDING_H264; i++)
    {
        uint32_t off = 0;
        uint32_t scratch=rp_now();
        lj_kick_guard();
        if (!lj_start_requested()) break;
        lj_scratch_count++;
        int clean = lj_kick_to(sb, lj_scratch & 0x3fffffff, &off);
        rp_elapsed(RP_scratch,scratch);
        if (clean && lj_reused && lj_standby) break;
    }
    uint32_t capture_start = get_ms_clock();
    while (lj_cap_run && ml_rec_request)
    {
        /* Stop re-arming capture on an external Canon movie start even
         * when the lower-priority writer is blocked in FIO. */
        if (RECORDING_H264)
        {
            lj_canon_conflict = 1;
            ml_rec_request = 0;
            break;
        }
        if (ml_rec_request == REMOTE_TAKE_REQUEST && (uint32_t)(get_ms_clock() - capture_start) >= REMOTE_TAKE_MS)
        {
            ml_rec_request = 0;
            break;
        }
        if ((policy.ms || policy.threshold) && ml_rec_request==1 &&
            take_stop(&policy,policy.ms ? get_ms_clock() : 0,
                      lj_stats[3]+lj_stats[4]+lj_stats[5]))
        {
            ml_rec_request=0;
            break;
        }
        if (f >= lj_encoded_next + lj_nring)
        {
            /* Ring full: keep the frame cadence by capturing into a scratch slot (frame dropped). Waiting
             * and re-arming later lands at a random phase and costs up to two frame times (v4: 13 fps). */
            lj_stats[4]++;
            lj_rows.valid = 0;
            uint32_t off = 0;
            lj_kick_guard();
            lj_kick_to(sb, lj_scratch & 0x3fffffff, &off);
            continue;
        }
        /* No kick/encode mutex: ltkbench C ran 20/20 kicks during encodes (2026-12-05). */
        int r = f % lj_nring;
        uint32_t base = lj_ring[r] & 0x3fffffff;
        uint32_t guard=rp_now();
        lj_kick_guard();
        uint32_t ts = get_us_clock(), off = 0;
        uint32_t epoch=rp_on ? rp->write_epoch : 0;
        int writing=rp_on && lj_writing;
        int ok;
        if (use_ring && lj_ring_fresh(ts,sb) && lj_start_requested() &&
            sb == lj_shadow_base() && LJ_P0[1]==LJ_SEL_REC && LJ_W(sb+0x26410)==LJ_GEOM_REC)
        {
            lj_first_ring = 1;
            ts = lj_ring_start;
            ok = 1;
        }
        else
        {
            if (!f && !lj_start_requested()) break;
            ok = lj_kick_to(sb, base, &off);
        }
        use_ring = 0;
        uint32_t done = rp_on ? get_us_clock() : 0;
        if (rp_on)
        {
            rp_add(RP_guard,ts-guard);
            rp_add(writing || epoch!=rp->write_epoch ? RP_capture_with_writer : RP_capture_alone,done-ts);
        }
        if (lj_verify)
        {
            lj_exposure_note(f, !f && lj_first_ring ? lj_ring_end : (uint32_t)get_us_clock());
            if (ok)
            {
                const volatile uint16_t *slot = (const volatile uint16_t *)(base | 0x40000000u);
                lj_source[r] = lj_sample(slot, lj_active_window);
                struct row_grid grid;
                row_sample(&grid, slot, lj_active_window);
                row_push(&lj_rows, &grid, f);
            }
            else lj_rows.valid = 0;
        }
        RP_PUSH(c, f, ts-rp_origin, done-ts, (uint32_t)get_us_clock()-done, ok);
        lj_ok[r] = ok;
        lj_tick[r] = ts;
        if (!ok)
            lj_stats[5]++;
        lj_stats[0]++;
        f++;
        __asm__ volatile ("" ::: "memory");
        if (rp_on && lj_captured==lj_encoded_next) rp_cap_signal=rp_now();
        lj_captured = f;
        if (rp_mode==RP_CAPTURE_ONLY) lj_encoded_next=f;
        /* The encoder drains its FIFO before sleeping. Signal the first
         * outstanding slot after publication, not every queued frame. */
        else if (f-lj_encoded_next==1) give_semaphore(lj_cap_sem);
    }
    /* lj_kick_to stops the capture DMA after each frame. */
    lj_cap_alive = 0;
}

static uint32_t lj_wr_last_end, lj_wr_calls;
static uint64_t lj_wr_idle_q_us;

/* Partition the interval between video FIO calls at publication of the
 * oldest frame in the new batch. It may already have been queued when
 * the last call returned. Unsigned differences tolerate clock wrap. */
static void lj_write_interval(uint32_t published, uint32_t start, uint32_t end)
{
    if (lj_wr_calls)
    {
        uint32_t gap = start - lj_wr_last_end;
        uint32_t age = start - published;
        uint32_t backlog = age < gap ? age : gap;
        lj_wr_idle_q_us += backlog;
        rp_add(RP_writer_backlog_gap, backlog);
        rp_add(RP_writer_empty_gap, gap - backlog);
    }
    lj_wr_last_end = end;
    lj_wr_calls++;
}

static int lj_write_run(struct output *out, uint32_t t, int n, uint32_t first_tick, int *written_frames, unsigned byte_limit)
{
    if (!out->ok)
        return 0;
    uint32_t first = lj_q[t % LJ_QMAX].hdr, area_end = 0, bytes;
    for (int g = 0; g < lj_nareas; g++)
        if (first >= lj_area_start[g] && first < lj_area_end[g])
            area_end = lj_area_end[g];
    int k = lj_span(lj_q, LJ_QMAX-1, t, n, area_end, byte_limit, &bytes);
    if (!k)
    {
        out->ok = 0;
        return 0;
    }
    if (!usb_running && out->written + bytes > FILE_LIMIT)
    {
        uint32_t rollover=rp_now();
        close_chunk(out);
        if (!out->ok) return 0;
        out->chunk++;
        if (!open_chunk(out))
        {
            out->ok = 0;
            return 0;
        }
        rp_elapsed(RP_rollover,rollover);
    }
    uint32_t headers=rp_now();
    for (int j = 0; j < k; j++)
    {
        uint32_t i = (t + j) % LJ_QMAX;
        mlv_vidf_hdr_t *vidf = (mlv_vidf_hdr_t *)(lj_q[i].hdr | 0x40000000);
        memset(vidf, 0, sizeof(*vidf));
        set_type(vidf, "VIDF");
        vidf->blockSize = lj_q[i].end - lj_q[i].hdr;
        vidf->frameSpace = lj_q[i].addr - lj_q[i].hdr - sizeof(*vidf);
        vidf->timestamp = clip_time_us(lj_q[i].tick, first_tick);
        vidf->frameNumber = lj_q[i].frame - lj_origin_frame;
        vidf->cropPosX = vidf->panPosX = out_x;
        vidf->cropPosY = vidf->panPosY = out_y;
#ifdef USB_LJ_MIRROR
        uint32_t mirror=rp_now();
        if (usb_running)
        {
            if (!usb_emit(2, vidf, vidf->blockSize, vidf->frameSpace))
            {
                out->ok = 0;
                return 0;
            }
        }
        else mirror_send(2, vidf, vidf->blockSize, vidf->frameSpace);
        rp_elapsed(RP_mirror,mirror);
#endif
    }
    rp_elapsed(RP_headers,headers);
    if (usb_running)
    {
        write_bytes += bytes;
        out->written += bytes;
        out->frames += k;
        *written_frames = k;
        return k;
    }
    if (rp_on) rp->write_epoch++;
    uint64_t started = get_us_clock();
    if (rp_on)
    {
        lj_wait.start=(uint32_t)started;
        lj_wait.active=rp->nw+1;
    }
    lj_writing = 1;
    /* One write from the uncached alias: VIDF (CPU) + LJ92 (DMA) are both visible. */
    int wrote = FIO_WriteFile(out->file, (void *)(lj_q[t % LJ_QMAX].hdr | 0x40000000), bytes);
    lj_writing = 0;
    if (rp_on) lj_wait.active=0;
    uint32_t elapsed = (uint32_t)(get_us_clock() - started);
    lj_write_interval(lj_published[t % LJ_QMAX], (uint32_t)started, (uint32_t)started + elapsed);
    RP_PUSH(w, lj_q[t % LJ_QMAX].frame, (uint32_t)started-rp_origin, elapsed,
            bytes, lj_qhead-t, k, wrote==(int)bytes);
    if (lj_verify)
        lj_batches[lj_write_count++ % LJ_TRACE_N] = (struct lj_batch_trace){
            lj_q[t % LJ_QMAX].frame, lj_q[(t+k-1) % LJ_QMAX].frame,
            (uint32_t)started, elapsed, bytes, wrote };
    if (wrote != (int)bytes)
    {
        /* Count only frames that finished inside the bytes that landed. The
         * rest of this batch is a torn VIDF. A NULL block covers it so the
         * MLV walker skips it, and the clip stops. */
        uint32_t landed = wrote > 0 && (uint32_t)wrote < bytes ? (uint32_t)wrote : 0, whole_bytes = 0;
        int whole = 0;
        for (int j = 0; j < k; j++)
        {
            uint32_t i = (t + j) % LJ_QMAX;
            uint32_t sz = lj_q[i].end - lj_q[i].hdr;
            if (whole_bytes + sz > landed)
                break;
            whole_bytes += sz;
            whole++;
        }
        out->written += whole_bytes;
        out->frames += whole;
        *written_frames = whole;
        cover_torn_block(out->file, &out->written, landed - whole_bytes);
        mlv_stop_flags = 8;
        out->ok = 0;
        return 0;
    }
    write_bytes += bytes;
    write_us_total += elapsed;
    write_us_max = MAX(write_us_max, elapsed);
    out->written += bytes;
    out->frames += k;
    *written_frames = k;
    return k;
}

/* Sample Canon's validated timing state once at the first queued frame.
 * Keep logging off the capture path, including when the status menu pauses LV. */
extern int fps_5d4_timing(unsigned *clocks, unsigned *lines);
static unsigned lj_line_clocks, lj_frame_lines;
static int lj_timing_valid;
static uint32_t lj_sess_ms;
/* v19: camera audio through Canon's music ADC path (./SoundDevice/AudioMusic.c). audprb (HW 2026-12-05):
 * FE27493C(1) music mode, FE274232 start at 48000 Hz / 16 bit / mono, callback (r0, obj) every 0.5 s with
 * 48000 bytes at obj+D4 {adr1, size1, adr2, size2}, FE27412A stop. Channel 2 is untested.
 * v21: the callback appends to a contiguous byte ring; the card writer emits one AUDF block per >= 4 s of
 * audio (v19/v20 wrote one 48 KB block per 0.5 s; each small card write cost ~28 ms and the take lost frames).
 * Sync: the first sample's time is estimated as min over callbacks of (callback time - bytes so far / byte
 * rate); samples before the first video frame are dropped, a late start is led in with silence. */
#define LJ_AUD_RATE 48000
#define LJ_AUD_CH (out_audio_ch == 2 ? 2u : 1u)
#define LJ_AUD_BPS (LJ_AUD_RATE * LJ_AUD_CH * 2)
#define LJ_AUD_BUF 0x000C0000u
#define LJ_AUD_RESERVE (LJ_AUD_BUF * LJ_AUD_CH) /* 768 KiB per channel: 64 B header room + byte ring (~8 s) */
#define LJ_AUD_CAP (LJ_AUD_RESERVE - 64u)
#define LJ_AUD_BATCH (LJ_AUD_BPS * 4)       /* write audio in >= 4 s blocks */
static uint32_t lj_aud_base, lj_aud_param[9];
static volatile uint32_t lj_aud_wpos, lj_aud_rpos, lj_aud_drop, lj_aud_stop_seen, lj_aud_on, lj_aud_cbs;
static volatile uint64_t lj_aud_bytes_in;
static volatile uint32_t lj_aud_gap;       /* lost bytes that still have to be replaced by silence */
static volatile uint64_t lj_aud_t0;
static volatile int lj_aud_t0_valid;
static uint32_t lj_aud_settle_ms;
static uint32_t lj_warmup_blocks, lj_warmup_max_ms;
static uint32_t lj_setup_ms, lj_first_queue_ms;
static int lj_prewrite;
static int out_audio_ch_dead;
/* Older cores may lack the non-asserting task allocator. Refuse a take
 * there instead of calling the Canon wrapper that asserts on exhaustion. */
#ifdef MLV_5D4_DUAL
/* The packaged recorder requires this export for both capture engines. */
extern int task_create_optional(const char *, uint32_t, uint32_t, void (*)(void *), void *);
#else
static int lj_no_task(const char *name, uint32_t priority, uint32_t stack,
                      void (*entry)(void *), void *arg)
{
    (void)name; (void)priority; (void)stack; (void)entry; (void)arg;
    return 0;
}
extern WEAK_FUNC(lj_no_task) int task_create_optional(const char *, uint32_t, uint32_t,
                                                  void (*)(void *), void *);

#endif

static int lj_start_workers(int encode)
{
    lj_cap_run = 1;
    lj_enc_run = encode;
    /* A scheduled task owns its session before its first instruction. */
    lj_enc_alive = encode;
    if (encode && !task_create_optional("raw_lj_enc", 0x19, 0x1000, lj_encoder_task, NULL))
    {
        lj_enc_alive = 0;
        return 0;
    }
    lj_cap_alive = 1;
    if (!task_create_optional("raw_lj_cap", 0x17, 0x1000, lj_capture_task, NULL))
    {
        lj_cap_alive = 0;
        return 0;
    }
    return 1;
}

/* v25: card write timeline: first LJ_WL_N writes plus up to LJ_WL_N slow ones (>= 250 ms). Entry:
 * ms since session start, kB into the file before the write, kB written, duration ms. */
#define LJ_WL_N 40
static uint32_t lj_wl[2][LJ_WL_N][4], lj_wl_n[2];
/* v38: two tasks that wake every 10 ms, one just above the writer (0x1b) and one just below it (0x1d). If the lower
 * one keeps its pace during a slow write, the CPU was free and the write waited for the card or for a Canon lock;
 * if it stops, some task held the CPU. Per slow write: longest gap in ms of each. They end with the take. */
static volatile int lj_hb_run, lj_hb_alive[2];
static int lj_hb_enabled;
static volatile uint32_t lj_hb_last[2], lj_hb_max[2];
static uint32_t lj_wl_hb[LJ_WL_N][2];
static void lj_hb_task(void *arg)
{
    int i = (int)(uintptr_t)arg;
    lj_hb_last[i] = get_ms_clock();
    while (lj_hb_run)
    {
        msleep(10);
        uint32_t now = get_ms_clock(), gap = now - lj_hb_last[i];
        if (gap > lj_hb_max[i]) lj_hb_max[i] = gap;
        lj_hb_last[i] = now;
        if (i==1 && lj_hb_run)
        {
            if (lj_writing) lj_wait_sample(&lj_wait);
            else if (lj_pad_wait.active) lj_wait_sample(&lj_pad_wait);
        }
    }
    lj_hb_alive[i] = 0;
}
static void lj_hb_start(int profile_video)
{
    /* These two periodic wakeups measure scheduling during card writes.
     * Keep them out of ordinary takes and the no-card RAM benchmarks. */
    lj_hb_enabled = profile_video && !lj_hb_alive[0] && !lj_hb_alive[1];
    if (!lj_hb_enabled) return;
    memset(&lj_wait,0,sizeof(lj_wait));
    memset(&lj_pad_wait,0,sizeof(lj_pad_wait));
    lj_pad_wait.writer=lj_wait.writer=get_current_task_id();
    lj_hb_run = lj_hb_alive[0] = lj_hb_alive[1] = 1;
    lj_hb_last[0] = lj_hb_last[1] = get_ms_clock();
    task_create("raw_hb_hi", 0x1b, 0x800, lj_hb_task, (void *)0);
    task_create("raw_hb_lo", 0x1d, 0x800, lj_hb_task, (void *)1);
}
static void lj_hb_stop(void)
{
    if (!lj_hb_enabled) return;
    lj_hb_run = 0;
    for (int w = 0; w < 100 && (lj_hb_alive[0] || lj_hb_alive[1]); w++)
        msleep(10);
    lj_wait_ready=!lj_hb_alive[1];
}
static inline void lj_hb_mark(void) { lj_hb_max[0] = lj_hb_max[1] = 0; }
static void lj_wlog(uint32_t t0_us, uint64_t off, uint32_t bytes, int aud)
{
    uint32_t now = (uint32_t)get_us_clock(), dur = now - t0_us;
    int k = (dur >= 250000 && lj_wl_n[1] < LJ_WL_N) ? 1 : (lj_wl_n[0] < LJ_WL_N) ? 0 : -1;  /* v37: every slow write */
    if (k < 0) return;
    if (k == 1)
        for (int i = 0; i < 2; i++)
            lj_wl_hb[lj_wl_n[1]][i] = !lj_hb_run ? UINT32_MAX : MAX(lj_hb_max[i], get_ms_clock() - lj_hb_last[i]);
    uint32_t *e = lj_wl[k][lj_wl_n[k]++];
    e[0] = get_ms_clock() - lj_sess_ms; e[1] = (uint32_t)(off >> 10); e[2] = aud ? (uint32_t)-(int)(bytes >> 10) : bytes >> 10; e[3] = dur / 1000;
}
static uint32_t lj_aud_skip_left, lj_aud_frames, lj_aud_started_write, lj_aud_err, lj_aud_bytes_out;
static int32_t lj_aud_offset_us;
static uint8_t lj_aud_zero[sizeof(mlv_audf_hdr_t) + LJ_AUD_RATE * 2u] __attribute__((aligned(32)));

#include "pcm_ui.h"

static inline uint8_t *lj_aud_ptr(uint32_t count)
{
    return (uint8_t *)((lj_aud_base + 64u + count % LJ_AUD_CAP) | 0x40000000);
}
/* src 0: silence */
static uint32_t lj_aud_put(uint32_t pos, uint32_t src, uint32_t n)
{
    while (n)
    {
        uint32_t room = LJ_AUD_CAP - pos % LJ_AUD_CAP, k = MIN(n, room);
        if (src)
        {
            memcpy(lj_aud_ptr(pos), (void *)(uintptr_t)(src | 0x40000000), k);
            src += k;
        }
        else memset(lj_aud_ptr(pos), 0, k);
        pos += k;
        n -= k;
    }
    return pos;
}
static volatile uint32_t lj_aud_take, lj_aud_idle_cbs, lj_aud_boot_starts;
static void lj_aud_receive(uint32_t obj)
{
    uint64_t now = get_us_clock();
    uint32_t ad1 = LJ_W(obj + 0xd4), sz1 = LJ_W(obj + 0xd8), ad2 = LJ_W(obj + 0xdc), sz2 = LJ_W(obj + 0xe0);
    if ((sz1 && (!ad1 || sz1 > 0x100000 || ad1+sz1 < ad1)) ||
        (sz2 && (!ad2 || sz2 > 0x100000 || ad2+sz2 < ad2)) ||
        ((sz1+sz2) & (2*LJ_AUD_CH-1)))
    { lj_aud_drop++; return; }
    uint32_t n = sz1 + sz2;
    lj_aud_cbs++;
    lj_aud_bytes_in += n;
    uint64_t span = lj_aud_bytes_in * 1000000ull / LJ_AUD_BPS;
    if (now > span)
    {
        uint64_t s = now - span;
        if (!lj_aud_t0_valid || s < lj_aud_t0) { lj_aud_t0 = s; lj_aud_t0_valid = 1; }
    }
    if (!n || !lj_aud_base)
        return;
    /* keep 64 B free behind the read position: the writer puts the AUDF header there */
    uint32_t room = LJ_AUD_CAP - 64 - (lj_aud_wpos - lj_aud_rpos);
    uint32_t pos = lj_aud_wpos;
    if (lj_aud_gap)
    {
        /* Sound was lost while the ring was full. Put silence in its place, so that
         * the rest stays in sync. A long gap takes several callbacks. Whole pairs only. */
        uint32_t k = MIN(MIN(lj_aud_gap, room), LJ_AUD_BPS) & ~(2*LJ_AUD_CH-1);
        if (pos+k < pos) k = 0;
        pos = lj_aud_put(pos, 0, k);
        lj_aud_gap -= k;
        room -= k;
        __asm__ volatile ("" ::: "memory");
        lj_aud_wpos = pos;
    }
    if (lj_aud_gap || n > room || pos+n < pos) { lj_aud_gap += n; lj_aud_drop++; return; }
    /* The DMA wrap can fall between L and R. Publish only whole pairs. */
    if (sz1) pos=lj_aud_put(pos,ad1,sz1);
    if (sz2) pos=lj_aud_put(pos,ad2,sz2);
    __asm__ volatile ("" ::: "memory");
    lj_aud_wpos=pos;
}
/* Close admission before draining the ring. Never hold the interrupt
 * mask across the PCM copy or stop the boot-lifetime Canon stream. */
static volatile unsigned lj_aud_inflight;
static void lj_aud_rec_cb(uint32_t r0, uint32_t obj)
{
    uint32_t irq = cli();
    if (!lj_aud_take)
    {
        lj_aud_idle_cbs++;
        sei(irq);
        return;
    }
    lj_aud_inflight++;
    sei(irq);
    lj_aud_receive(obj);
    irq = cli();
    lj_aud_inflight--;
    sei(irq);
}

static void lj_aud_stop(void)
{
    uint32_t irq = cli();
    lj_aud_take = 0;
    sei(irq);
    while (lj_aud_inflight) msleep(1);
}

static void lj_aud_stop_cb(uint32_t r0, uint32_t r1) { lj_aud_stop_seen++; }

#include "lj_stereo.h"

/* v27: Canon's stream stop (FE27412A) leaves the music ADC unable to deliver data again until a restart
 * (audprb2 fresh boot: 1st start 2 callbacks, starts 2-5 none; restoring mode word A5A8 and the rec object
 * words does not help, audfix). So the stream is started once per boot and kept running; takes only switch
 * the callback between recording into the ring and ignoring the data. */
static int lj_aud_start(void)
{
    lj_aud_take = 0;
    sound_channels=out_audio_ch;
    sound_right=sound_meter=(struct pcm_monitor){.enabled=out_audio_ch && sound_display};
    lj_aud_wpos = lj_aud_rpos = lj_aud_drop = lj_aud_stop_seen = lj_aud_cbs = 0;
    lj_aud_bytes_in = 0; lj_aud_t0 = 0; lj_aud_t0_valid = 0; lj_aud_gap = 0;
    lj_aud_skip_left = lj_aud_frames = lj_aud_started_write = lj_aud_err = lj_aud_bytes_out = 0;
    lj_aud_offset_us = 0; lj_aud_settle_ms = 0; out_audio_ch_dead = 0;
    if (!out_audio_ch) { lj_aud_err |= 0x20; return 0; }
    if (!lj_aud_base) { lj_aud_err |= 0x10; return 0; }
    if (out_audio_ch==2) return stereo_begin();
    if (lj_aud_on)
    {
        lj_aud_take = 1;    /* stream already running from an earlier take: reuse it */
        return 1;
    }
    int (*music_mode)(int) = (void *)0xfe27493d;
    int (*stream_start)(uint32_t *) = (void *)0xfe274233;
    if (music_mode(1) || LJ_W(0xa5a4 + 0x1c) != 1) { lj_aud_err |= 4; return 0; }
    memset(lj_aud_param, 0, sizeof(lj_aud_param));
    lj_aud_param[3] = LJ_AUD_RATE; lj_aud_param[4] = 16; lj_aud_param[5] = 1;
    lj_aud_param[6] = (uintptr_t)lj_aud_rec_cb;
    lj_aud_param[7] = (uintptr_t)lj_aud_stop_cb;
    lj_aud_take = 1;
    if (stream_start(lj_aud_param)) { lj_aud_stop(); lj_aud_err |= 8; return 0; }
    lj_aud_on = 1;
    lj_aud_boot_starts++;
    return 1;
}

static int lj_aud_emit(struct output *out, mlv_audf_hdr_t *h, uint32_t data, uint64_t *total_written)
{
    uint32_t bytes = sizeof(*h) + data;
    if (!usb_running && out->written + bytes > FILE_LIMIT)
    {
        uint64_t before = out->written;
        close_chunk(out);
        if (!out->ok) return 0;
        out->chunk++;
        if (!open_chunk(out)) { out->ok = 0; return 0; }
        *total_written += before;
    }
    memset(h, 0, sizeof(*h));
    set_type(h, "AUDF");
    h->blockSize = bytes;
    h->timestamp = (uint64_t)lj_aud_bytes_out * 1000000ull / LJ_AUD_BPS;
    h->frameNumber = lj_aud_frames;
    uint32_t tw = (uint32_t)get_us_clock();
    lj_hb_mark();
#ifdef USB_LJ_MIRROR
    if (!usb_running) mirror_send(3, h, bytes, 0);
#endif
    uint32_t audio_write=rp_now();
    int wr = usb_running ? (usb_emit(3,h,bytes,0) ? (int)bytes : -1) : FIO_WriteFile(out->file, h, bytes);
    rp_elapsed(RP_audio_write,audio_write);
    lj_wlog(tw, out->written, bytes, 1);   /* negative kB = audio */
    if (wr != (int)bytes)
    {
        if (wr > 0 && (uint32_t)wr < bytes) cover_torn_block(out->file, &out->written, (uint32_t)wr);
        lj_aud_err |= 2;
        mlv_stop_flags = 8;
        out->ok = 0;
        return 0;
    }
    out->written += bytes;
    write_bytes += bytes;
    audio_block_bytes += bytes;
    lj_aud_bytes_out += data;
    out->audio_frames++;
    lj_aud_frames++;
    return 1;
}

/* Write queued audio. The first block waits for 4 callbacks (2 s) so the start-time estimate has settled.
 * Later blocks wait for LJ_AUD_BATCH bytes, unless final. Returns 0 on a card write error. */
static int lj_aud_write(struct output *out, uint32_t first_tick, uint32_t limit,
                        int final, uint64_t *total_written)
{
    if (!out->ok || !lj_aud_base || !out_audio_ch || out_audio_ch_dead)
        return 1;
    if (!lj_aud_started_write)
    {
        if (!lj_aud_t0_valid)
            return 1;
        if (!final && lj_aud_cbs < 4)
            return 1;
        int32_t d = (int32_t)(first_tick - (uint32_t)lj_aud_t0);
        lj_aud_offset_us = d;
        uint32_t skip = d > 0 ? (uint32_t)((uint64_t)d * LJ_AUD_BPS / 1000000u) & ~3u : 0;
        /* If PRE retired required samples, do not emit a misleading silence
         * block or fail the video writer. Leave WAVI layout unchanged. */
        if (lj_aud_rpos > skip)
        {
            lj_aud_stop();
            out_audio_ch_dead = 1;
            lj_aud_err |= 0x80;
            return 1;
        }
        lj_aud_skip_left = skip - lj_aud_rpos;
        if (d < 0)
        {
            /* audio starts after frame 0: lead in with silence (up to 0.5 s) */
            lj_aud_err |= 1;
            uint32_t pad = (uint32_t)((uint64_t)(0u - (uint32_t)d) * LJ_AUD_BPS / 1000000u) & ~3u;
            if (pad > LJ_AUD_BPS / 2) pad = LJ_AUD_BPS / 2;
            if (pad > limit) pad = limit;
            memset(lj_aud_zero, 0, sizeof(lj_aud_zero));
            if (pad && !lj_aud_emit(out, (mlv_audf_hdr_t *)lj_aud_zero, pad, total_written))
                return 0;
        }
        lj_aud_started_write = 1;
    }
    unsigned budget = LJ_AUD_BPS/2;
    for (;;)
    {
        uint32_t avail = lj_aud_wpos - lj_aud_rpos;
        if (lj_aud_skip_left)
        {
            uint32_t k = MIN(lj_aud_skip_left, avail) & ~3u;
            lj_aud_rpos += k;
            lj_aud_skip_left -= k;
            if (lj_aud_skip_left)
                return 1;
            avail -= k;
        }
        /* Never commit PCM beyond the video horizon, even in a full
         * batch that arrives while FIO is blocked. Leave the rest queued. */
        if (lj_aud_bytes_out >= limit) return 1;
        avail = MIN(avail, limit - lj_aud_bytes_out);
        /* Only inspect published PCM after synchronization trimming and
         * before release. Leave the writer's batching decision unchanged. */
        if (sound_meter.enabled && avail>sound_meter.ahead && budget &&
            (final || lj_qhead-lj_qtail<=LJ_RUN_MAX))
        {
            if (sound_meter.drops!=lj_aud_drop)
            {
                sound_meter.drops=lj_aud_drop;
                sound_meter.quiet=sound_right.quiet=0;
            }
            budget-=pcm_poll_input(&sound_meter,out_audio_ch==2 ? &sound_right : NULL,
                             (const volatile int16_t *)lj_aud_ptr(0),
                             LJ_AUD_CAP,lj_aud_rpos,avail,budget,get_ms_clock());
        }
        if (!avail || (!final && avail < LJ_AUD_BATCH))
            return 1;
        uint32_t seg = MIN(avail, LJ_AUD_CAP - lj_aud_rpos % LJ_AUD_CAP) & ~3u;
        if (!seg)
            return 1;
        mlv_audf_hdr_t *h = (mlv_audf_hdr_t *)(lj_aud_ptr(lj_aud_rpos) - sizeof(mlv_audf_hdr_t));
        if (!lj_aud_emit(out, h, seg, total_written))
            return 0;
        if (sound_meter.enabled) pcm_release_input(&sound_meter,out_audio_ch==2 ? &sound_right : NULL,seg);
        lj_aud_rpos += seg;
    }
}

/* The writer owns the queue tail. A published JPEG remains stable until
 * the writer releases it. Include queued frames so slow SD writes do not
 * artificially reduce the PCM ring capacity. After drain use the last
 * complete VIDF, including gaps, plus one nominal frame interval. */
static uint32_t lj_aud_limit(uint32_t first_tick)
{
    uint32_t head = lj_qhead;
    __asm__ volatile ("" ::: "memory");
    uint32_t last = head != lj_qtail ? lj_q[(head-1) % LJ_QMAX].tick : clip.last;
    if (head == lj_qtail && !clip.frames) return 0;
    uint64_t us = clip_time_us(last, first_tick) + clip.period;
    /* Keep AUDF payloads word-aligned. Round to the nearest sample pair. */
    return (uint32_t)((us * LJ_AUD_BPS + 2000000ull) / 4000000ull) * 4u;
}

/* Canon publishes half-second blocks. Once capture and encoding end,
 * close admission as soon as the block covering the last frame arrives.
 * Never hold up video writes waiting for a callback. */
static int lj_aud_covered(uint32_t first_tick, uint32_t limit)
{
    if (!lj_aud_take || lj_aud_gap || !limit) return 1;
    if (!lj_aud_t0_valid) return 0;
    uint32_t queued = lj_aud_wpos - lj_aud_rpos;
    if (lj_aud_started_write)
        return lj_aud_bytes_out >= limit ||
               queued >= limit - lj_aud_bytes_out + lj_aud_skip_left;
    int32_t d = (int32_t)(first_tick - (uint32_t)lj_aud_t0);
    uint32_t skip = d > 0 ? (uint32_t)((uint64_t)d * LJ_AUD_BPS / 1000000u) & ~3u : 0;
    return lj_aud_rpos > skip || queued >= skip - lj_aud_rpos + limit;
}

static void lj_aud_finish(uint32_t first_tick, uint32_t limit)
{
    for (unsigned i=0; i<60 && !lj_aud_covered(first_tick,limit); i++)
        msleep(10);
    lj_aud_stop();
}

static void lj_save_log(const char *name, struct card_info *card, uint32_t saved, int failures, uint32_t first_tick)
{
    FILE *log = FIO_CreateFileOrAppend("ML/LOGS/RAW4K.LOG");
    if (!log)
        return;
    int nenc = (int)lj_stats[1];
    my_fprintf(log,
        "%s FHD-LJ92 %dx%d (cap %dx%d) %d-bit card=%s ring=%d areas=%d captured=%d encoded=%d retries=%d "
        "failed=%d overruns=%d cap_stalls=%d no_space=%d max_attempts=%d saved=%d write_fail=%d "
        "enc_avg_us=%d enc_max_us=%d unpack_avg_us=%d unpack_max_us=%d cbr_avg_us=%d cbr_max_us=%d "
        "stop_avg_us=%d stop_max_us=%d write_kBps=%d write_max_us=%d size_fallbacks=%d last_guess=%x ",
        name, (int)out_width, (int)out_height, (int)LJ_CAPTURE_W, (int)LJ_CAPTURE_H, (int)lj_bits,
        card->type, lj_nring, lj_nareas, (int)lj_stats[0], nenc, (int)lj_stats[2],
        (int)lj_stats[3], (int)lj_stats[4], (int)lj_stats[5], (int)lj_stats[6], (int)lj_stats[7],
        (int)saved, failures, nenc ? (int)(lj_enc_us_total / nenc) : 0,
        (int)lj_enc_us_max,
        nenc ? (int)(lj_unpack_us_total / nenc) : 0, (int)lj_unpack_us_max,
        nenc ? (int)(lj_cbr_us_total / nenc) : 0, (int)lj_cbr_us_max,
        nenc ? (int)(lj_stop_us_total / nenc) : 0, (int)lj_stop_us_max,
        (int)write_kbps(), (int)write_us_max, (int)lj_stats_size_fallback, (int)lj_last_guess);
    my_fprintf(log, "stall_writing=%d stall_idle=%d write_waits=%d spurious=%d phase_miss=%d ready_late=%d capture_sel=%x warmup_us=%d late_start=%d sleeps=%d\n",
        (int)lj_stall_writing, (int)lj_stall_idle, (int)lj_write_waits, (int)lj_spurious, (int)lj_phase_miss,
        (int)lj_ready_late, (int)LJ_P0[1], (int)lj_warmup_us, (int)lj_late_start, (int)lj_sleeps);
    my_fprintf(log, "  jobs ok kick/nokick=%d/%d fail kick/nokick=%d/%d; start ms 0..10,unk ok:%d %d %d %d %d %d %d %d %d %d %d %d fail:%d %d %d %d %d %d %d %d %d %d %d %d\n",
        (int)lj_ok_k, (int)lj_ok_n, (int)lj_fk, (int)lj_fn,
        (int)lj_okph[0], (int)lj_okph[1], (int)lj_okph[2], (int)lj_okph[3], (int)lj_okph[4], (int)lj_okph[5],
        (int)lj_okph[6], (int)lj_okph[7], (int)lj_okph[8], (int)lj_okph[9], (int)lj_okph[10], (int)lj_okph[11],
        (int)lj_fph[0], (int)lj_fph[1], (int)lj_fph[2], (int)lj_fph[3], (int)lj_fph[4], (int)lj_fph[5],
        (int)lj_fph[6], (int)lj_fph[7], (int)lj_fph[8], (int)lj_fph[9], (int)lj_fph[10], (int)lj_fph[11]);
    my_fprintf(log, "  slot_skips=%d (after fail %d); kick ms vs Start -10..24 by 2,out ok:", (int)lj_skips, (int)lj_skip_after_fail);
    for (int i = 0; i < 18; i++) my_fprintf(log, " %d", (int)lj_kok[i]);
    my_fprintf(log, " fail:");
    for (int i = 0; i < 18; i++) my_fprintf(log, " %d", (int)lj_kf[i]);
    {
        uint32_t ms = get_ms_clock() - lj_sess_ms;
        uint32_t mb10 = (uint32_t)(write_bytes / 104858);
        my_fprintf(log, "\n  session_ms=%d written_MB=%d.%d avg_frame_kB=%d data_MBps=%d.%d write_duty_pct=%d idle_with_queue_ms=%d write_calls=%d gap_version=2",
            (int)ms, (int)(mb10 / 10), (int)(mb10 % 10), saved ? (int)(write_bytes / 1024 / saved) : 0,
            ms ? (int)(write_bytes / 1048576 * 10000 / ms / 10) : 0, ms ? (int)(write_bytes / 1048576 * 10000 / ms % 10) : 0,
            ms ? (int)(write_us_total / 10 / ms) : 0, (int)(lj_wr_idle_q_us / 1000), (int)lj_wr_calls);
    }
    if (lj_hb_enabled && lj_wait_ready && lj_prewrite)
    {
        my_fprintf(log,"\n  pad_wait count=%u errors=%u full=%u",
                   lj_pad_wait.count,lj_pad_wait.errors,lj_pad_wait.full);
        for (unsigned j=0;j<lj_pad_wait.count;j++)
        {
            const struct lj_wait_row *r=&lj_pad_wait.rows[j];
            my_fprintf(log,"\n  pad_sample block=%u age_us=%u state=%u wait=%u object=%x",
                       r->index,r->age,r->state,r->code,r->object);
        }
    }
    my_fprintf(log, "\n  segment_moves=%u max_tail_bytes=%u",lj_tail_moves,lj_tail_max);
    my_fprintf(log, "\n  queue_limit=%u queue_full_waits=%u placement_waits=%u",
               (unsigned)LJ_QMAX, lj_queue_waits, lj_room_waits);
    my_fprintf(log, "\n  shoot_before=%u shoot_request=%u shoot_after=%u shoot_usable=%u shoot_us=%u shoot_restored=%u",
               lj_shoot_before, lj_shoot_want, lj_shoot_after, lj_shoot_bytes, lj_shoot_us, lj_shoot_restored);
    my_fprintf(log, "\n  shoot_result=%s shoot_submit_us=%u shoot_grant_us=%u srm_us=%u",
               lj_shoot_result, lj_shoot_submit_us, lj_shoot_grant_us, lj_srm_us);
    my_fprintf(log, "\n  standby=%d edges=%u edge_age_ms=%u warm_tries=%u ring_first=%u scratch_count=%u",
               lj_standby,lj_ready_edges,lj_preview_age,lj_warm_tries,lj_first_ring,lj_scratch_count);
    my_fprintf(log, "\n  prime_us=%u reused=%u selector_ready=%u cold_attempts=%u ring_us=%u pcm_lead_us=%u stride=%u",
               lj_prime_us,lj_reused,lj_selected,lj_attempts,lj_ring_us,lj_audio_lead_us,LJ_RSLOT);
    my_fprintf(log, "\n  canon_conflict=%u ch8_idle_max_us=%u", lj_canon_conflict, lj_idle_max_us);
    my_fprintf(log, "\n  prewrite=%d setup_ms=%d first_queue_ms=%d writer_sem=%d",
               lj_prewrite, (int)lj_setup_ms, (int)lj_first_queue_ms, !!lj_writer_sem);
    my_fprintf(log, "\n  channels=%d stereo_phase=%d stereo_fault=%u",
        sound_channels, (int)stereo_phase, stereo_fault);
    my_fprintf(log, "\n  audio on=%d cbs=%d bytes_in=%d bytes_out=%d AUDF=%d drops=%d offset_us=%d err=%x stop_seen=%d settle_ms=%d boot_starts=%d idle_cbs=%d\n  warmup blocks=%d max_ms=%d",
        (int)lj_aud_started_write, (int)lj_aud_cbs, (int)lj_aud_bytes_in, (int)lj_aud_bytes_out, (int)lj_aud_frames,
        (int)lj_aud_drop, (int)lj_aud_offset_us, (int)lj_aud_err, (int)lj_aud_stop_seen, (int)lj_aud_settle_ms, (int)lj_aud_boot_starts, (int)lj_aud_idle_cbs, (int)lj_warmup_blocks, (int)lj_warmup_max_ms);
    for (int k = 0; k < 2; k++)
    {
        my_fprintf(log, "\n  writes_%s(ms,offkB,kB,durms):", k ? "slow" : "first");
        for (uint32_t i = 0; i < lj_wl_n[k]; i++)
            my_fprintf(log, " %d,%d,%d,%d", (int)lj_wl[k][i][0], (int)lj_wl[k][i][1], (int)lj_wl[k][i][2], (int)lj_wl[k][i][3]);
    }
    my_fprintf(log, "\n  err_callbacks=%d first(code,ms,writing):", (int)lj_nerr);
    for (int i = 0; i < 8 && i < (int)lj_nerr; i++)
        my_fprintf(log, " %x,%d,%d", (int)lj_errlog[i][0], (int)lj_errlog[i][1], (int)lj_errlog[i][2]);
    my_fprintf(log, "\n  meter_mode=%d scans=%d valid=%d stride=%d max_scan_us=%d",
               lj_meter.mode,lj_meter.scans,lj_meter.good,lj_meter.stride,lj_meter.max_us);
    my_fprintf(log, "\n  launch_deferred=%d white_retries=%d", (int)lj_deferred,(int)lj_white_retries);
    my_fprintf(log, "\n  v29 kick_delay n=%d max_us=%d skip=%d tight=%d start_wait=%d gap_min_us=%d gap_ms 0..20,21+:",
        (int)lj_kd_n, (int)lj_kd_max, (int)lj_kd_skip, (int)lj_kd_tight, (int)lj_kwait, (int)lj_gap_min);
    for (int i = 0; i < 22; i++) my_fprintf(log, " %d", (int)lj_gap_hist[i]);
    /* v40: bytes per saved frame x 25 (decimal MB); session_ms includes setup and warm-up */
    uint32_t need10 = saved ? (uint32_t)(write_bytes / saved * 25 / 100000) : 0;
    my_fprintf(log, "\n  Huffman=Canon error=%d", lj_huff_error);
    if (lj_stock_bits)
        my_fprintf(log, "\n  table_sample stock_bits=%u alternate_bits=%u suggested_format=%d",
                   lj_stock_bits, lj_alt_bits, lj_suggested_format);
    my_fprintf(log, "\n  v40 bits=%d need_MBps=%d.%d alloc_wait_ms=%d max=%d stall_us=50000 uptime_ms=%d slow writes hb_hi,hb_lo max gap ms:", (int)lj_bits, (int)(need10 / 10), (int)(need10 % 10),
        (int)(lj_alloc_wait_us / 1000), (int)(lj_alloc_wait_max_us / 1000), (int)lj_sess_ms);
    if (!lj_hb_enabled) my_fprintf(log, " disabled");
    else for (uint32_t i = 0; i < lj_wl_n[1]; i++) my_fprintf(log, " %d,%d", (int)lj_wl_hb[i][0], (int)lj_wl_hb[i][1]);
    my_fprintf(log, "\n  v31 torn=%d resync=%d; v37 pend=%d srm_free=%d held=%d max_q=%d lvr=%d; v34 geom shadow=%x live=%x sel start=%x end=%x bad=%d bad_val=%x", (int)lj_torn, (int)lj_resync_n,
        srm_pending_seen, (int)srm_free_before, srm_held, (int)lj_q_max, lj_lvr_count,
        (int)lj_geom_sh, (int)lj_geom_live, (int)lj_sel_start, (int)LJ_P0[1], (int)lj_sel_bad, (int)lj_sel_bad_val);
    my_fprintf(log, "\n  kick after E ms 0..40 by 2,unk:");
    for (int i = 0; i < 21; i++) my_fprintf(log, " %d", (int)lj_ke_hist[i]);
    my_fprintf(log, "\n  next E after Start ms 0..46 by 2,none ok:");
    for (int i = 0; i < 24; i++) my_fprintf(log, " %d", (int)lj_e1ok[i]);
    my_fprintf(log, " fail:");
    for (int i = 0; i < 24; i++) my_fprintf(log, " %d", (int)lj_e1f[i]);
    my_fprintf(log, "\n");
    if (lj_timing_valid)
        my_fprintf(log, "Canon clocks/line=%d lines/frame=%d\n", (int)lj_line_clocks, (int)lj_frame_lines);
    else
        my_fprintf(log, "Canon timing unavailable\n");
    if (lj_verify)
    {
        my_fprintf(log, "LJEXPOSURE count=%d dropped=%d frame,tick_us,raw_iso,auto_iso,tv,av\n",
                   lj_exp_count, lj_exp_dropped);
        for (unsigned i=0; i<lj_exp_count; i++)
        {
            const struct lj_exposure *v = &lj_exp[i];
            my_fprintf(log, "LJEXP %d %x %d %d %d %d\n", v->frame, v->tick,
                       v->iso, v->auto_iso, v->tv, v->av);
        }
        my_fprintf(log, "LJROWS pairs=%d repeats=%d partial=%d last=%d mask=%x triplets=%d peak_sum=%d middle=%d row=%d\n",
            lj_rows.pairs, lj_rows.repeats, lj_rows.partial, lj_rows.last_frame, lj_rows.last_mask,
            lj_rows.triplets, lj_rows.peak_sum, lj_rows.peak_frame, lj_rows.peak_row);
        my_fprintf(log, "LJVERIFY good=%d rejected=%d changed=%d\n",
            lj_history[0].count, lj_history[1].count, lj_changed_count);
        for (uint32_t i = lj_write_count > LJ_TRACE_N ? lj_write_count - LJ_TRACE_N : 0;
             i < lj_write_count; i++)
        {
            const struct lj_batch_trace *b = &lj_batches[i % LJ_TRACE_N];
            my_fprintf(log, "LJBATCH %d %d %x %d %d %d\n", b->first, b->last,
                b->started, b->elapsed, b->bytes, b->wrote);
        }
        for (int k = 0; k < 2; k++)
        {
            const struct lj_history *h = &lj_history[k];
            for (uint32_t i = h->count > LJ_TRACE_N ? h->count - LJ_TRACE_N : 0; i < h->count; i++)
            {
                const struct lj_trace *j = &h->entries[i % LJ_TRACE_N];
                my_fprintf(log, "LJJOB %d %d %d %x %d %d %d %d %d %d %d %d %x %d %d %d",
                    j->frame, j->attempt, j->depth, j->set, j->ready, j->accepted, j->gate,
                    j->launch, j->phase, j->kick_age, j->wait, j->stop,
                    j->error, j->huff, j->bytes, j->changed);
                const uint16_t *v = j->source.word;
                my_fprintf(log, " %d %d %d %d %d %d %d %d %d\n",
                    v[0]>>2, v[1]>>2, v[2]>>2, v[3]>>2, v[4]>>2, v[5]>>2,
                    v[6]>>2, v[7]>>2, v[8]>>2);
            }
        }
    }
    settings_flush(log);
    clip_log(log,first_tick);
    FIO_CloseFile(log);
}

static int lj_start_requested(void)
{
    return (!usb_running || usb_emit(0,NULL,0,0)) && raw4k_enabled && ml_rec_request && lv && movie_is_fhd25() &&
           !RECORDING_H264 && !(srm_held && srm_pending());
}

/* Optional prewrite. Once a stall has occurred, do not wait for another
 * fast block or issue more padding writes. A single synchronous call can
 * still exceed the budget. Direct start (the default) skips this entirely. */
static int lj_prepare_card(struct output *out, struct card_info *card, uint64_t free_bytes)
{
    const uint32_t size = 16u << 20;
    if (!lj_prewrite || !lj_start_requested() ||
        lj_area_end[0] - lj_area_start[0] < size) return 1;
    REC_LINE(0,0,"RAW: warming up %s...",card->type);
    uint64_t begin = get_us_clock();
    mlv_hdr_t *nb = (mlv_hdr_t *)(uintptr_t)lj_area_start[0];
    /* Padding must not contain previous SRM contents. */
    memset(nb, 0, size);
    memcpy(nb->blockType, "NULL", 4);
    nb->blockSize = size;
    dma_clean_range(lj_area_start[0], size);
    for (int b = 0; b < 4 && lj_start_requested(); b++)
    {
        if (free_bytes <= RESERVE_BYTES + out->written + 2ull * size) break;
        uint64_t tw = get_us_clock();
        lj_hb_mark();
        if (lj_hb_enabled)
        {
            lj_pad_wait.start=(uint32_t)tw;
            lj_pad_wait.active=b+1;
        }
        int wr = FIO_WriteFile(out->file, nb, size);
        if (lj_hb_enabled) lj_pad_wait.active=0;
        lj_wlog((uint32_t)tw, out->written, size, 0);
        if (wr != (int)size) return 0;
        out->written += size;
        uint64_t end = get_us_clock();
        uint32_t ms = (uint32_t)(end - tw) / 1000;
        lj_warmup_blocks = b + 1;
        lj_warmup_max_ms = MAX(lj_warmup_max_ms, ms);
        if (ms >= 300 || end - begin >= 1000000) break;
    }
    lj_warmup_us = (uint32_t)(get_us_clock() - begin);
    return 1;
}

static void record_lj_session(void)
{
    if (lj_engine_dead)
    {
        NotifyBox(5000, "RAW lossless: restart camera");
        return;
    }

    const int ram=rp_mode!=RP_DISK;
    const int disk=!ram && !usb_running;
    const int sound=usb_running ? 1 : raw_sound;
    if (sound<0 || sound>2 || (sound && stereo_phase!=ST_IDLE) || (sound==2 && lj_aud_on))
    {
        NotifyBox(5000,"RAW sound: restart camera first");
        return;
    }
    if (sound==2 && (RECORDING_H264 || !stereo_ready()))
    {
        NotifyBox(5000,"RAW stereo: sound device busy");
        return;
    }
    const unsigned batch_limit=rp_batch_limit(rp_on && !ram ? rp_batch_menu : 0,2u*LJ_RUN_MAX);
    if (ram && (sound || raw_lossless!=1 || history_choice || !rp_on)) return;
    if (!rp_begin())
    {
        NotifyBox(4000, "RAW: no profile memory");
        return;
    }
    int armed=ml_rec_request==RAW_ARMED;
    const int precapture=armed;
    const int auto_history=history_choice==4;
    const unsigned limit=pre_limit(history_choice,sound);
    unsigned waits=0, cancelled=0;
    lj_origin_frame=lj_event=0;
    lj_watch=(struct pre_watch){0};
    lj_auto_mode=armed ? history_trigger : 0;
    lj_prewrite = disk && !armed && lj_prewrite_ptr && *lj_prewrite_ptr == 1;
    lj_first_queue_ms = 0;
    lj_canon_conflict = 0;
    lj_timing_valid = 0;
    lj_verify = !usb_running && lj_verify_menu;
    lj_exp_count = lj_exp_dropped = 0;
    if (lj_verify) lj_exposure_note(-1, get_us_clock());
    memset(&lj_rows, 0, sizeof(lj_rows));
    lj_write_count = lj_changed_count = lj_history[0].count = lj_history[1].count = 0;
    mlv_stop_flags = 0;
    write_bytes = write_us_total = audio_block_bytes = 0;
    write_us_max = 0;
    lj_sess_ms = get_ms_clock(); lj_wl_n[0] = lj_wl_n[1] = 0; lj_warmup_blocks = lj_warmup_max_ms = 0; lj_nerr = 0; lj_wr_idle_q_us = lj_wr_last_end = lj_wr_calls = 0; lj_alloc_wait_us = lj_alloc_wait_max_us = 0;
    memset((void *)lj_stats, 0, sizeof(lj_stats));
    lj_stats_size_fallback = lj_last_guess = 0;
    lj_stall_writing = lj_stall_idle = lj_write_waits = lj_spurious = 0;
    lj_phase_miss = lj_ready_late = lj_warmup_us = lj_late_start = lj_hi_seen = lj_e_last = lj_e_val = lj_sleeps = 0;
    memset(lj_e1ok, 0, sizeof(lj_e1ok)); memset(lj_e1f, 0, sizeof(lj_e1f)); lj_job_ts = lj_job_e1 = 0;
    lj_ok_k = lj_ok_n = lj_fk = lj_fn = 0;
    memset(lj_kok, 0, sizeof(lj_kok)); memset(lj_kf, 0, sizeof(lj_kf));
    lj_skips = lj_prev_ts = lj_skip_after_fail = lj_last_failed = 0;
    lj_white_retries = lj_deferred = lj_kd_n = lj_kd_max = lj_kd_skip = lj_kd_tight = lj_kwait = lj_kd_cur = lj_gap_n = lj_torn = lj_resync_at = lj_resync_n = lj_sel_bad = lj_sel_bad_val = 0; lj_gap_min = 0xffffffff;
    memset(lj_gap_hist, 0, sizeof(lj_gap_hist)); memset(lj_ke_hist, 0, sizeof(lj_ke_hist));
    memset(lj_fph, 0, sizeof(lj_fph)); memset(lj_okph, 0, sizeof(lj_okph));
    lj_last_rise = 0;
    lj_in_job = lj_writing = 0;
    lj_enc_us_max = lj_enc_us_total = 0;
    lj_unpack_us_total = lj_unpack_us_max = 0;
    lj_cbr_us_total = lj_cbr_us_max = 0;
    lj_stop_us_total = lj_stop_us_max = lj_idle_max_us = 0;
    lj_last_unpack_us = lj_last_cbr_us = lj_last_stop_us = 0;
    lj_qhead = lj_qtail = lj_q_max = 0;
    lj_tail_moves = lj_tail_max = 0;
    lj_queue_waits = lj_room_waits = 0;
    lj_captured = lj_encoded_next = 0;
    srm_held = srm_pending_seen = srm_abandoned = srm_release_errors = 0;

    if (!lj_geom_ready())
    {
        lj_arm();
        snprintf(status, sizeof(status), "Lossless: MENU twice, then Record");
        NotifyBox(5000, "RAW lossless: MENU twice, then Record");
        return;
    }
    /* CreateBinarySemaphore returns 5 on alloc failure (FEF2A2A8). Validate
     * in a local; store only a good handle, else leave the slot as 0. */
    if (!lj_sem_ok(lj_sem))
    {
        struct semaphore *s = create_named_semaphore("raw_lj", 0);
        lj_sem = lj_sem_ok(s) ? s : 0;
    }
    if (!lj_sem_ok(lj_kick_mx))
    {
        struct semaphore *s = create_named_semaphore("raw_ljk", SEM_CREATE_UNLOCKED);
        lj_kick_mx = lj_sem_ok(s) ? s : 0;
    }
    if (!lj_sem_ok(lj_cap_sem))
    {
        struct semaphore *s = create_named_semaphore("raw_ljcap", 0);
        lj_cap_sem = lj_sem_ok(s) ? s : 0;
    }
    if (!lj_sem_ok(lj_writer_sem))
    {
        struct semaphore *s = create_named_semaphore("raw_ljwr", 0);
        lj_writer_sem = lj_sem_ok(s) ? s : 0;
    }
    if (!lj_sem_ok(lj_space_sem))
    {
        struct semaphore *s = create_named_semaphore("raw_ljsp", 0);
        lj_space_sem = lj_sem_ok(s) ? s : 0;
    }
    if (!lj_sem_ok(lj_sem) || !lj_sem_ok(lj_cap_sem) || !lj_sem_ok(lj_kick_mx) ||
        LJ_W(0xa050 + 4) != 0)
    {
        snprintf(status, sizeof(status), "Lossless: encoder busy, restart camera");
        REC_LINE(0,4000,"RAW: %s",status);
        return;
    }

    /* Latch the preset once. Menu redraws and LV readiness checks must
     * never change the encoder while a clip is in progress. */
    lj_active_window = lj_window_for(usb_running ? 0 : *lj_area_ptr);
    out_width = lj_active_window->width;
    out_height = lj_active_window->height;
    out_x = lj_active_window->x;
    out_y = lj_active_window->y;
    const int format = usb_running ? LJ_CANON14 : lj_record_format(raw_lossless);
    const int advise = lj_table_advice && disk && (format == LJ_CANON14 || format == LJ_CANON12);
    lj_stock_bits = lj_alt_bits = 0;
    lj_bits = lj_depth(format);
    lj_huff_error = 0;
    out_bpp = 14;
    out_black = 2048 >> (14 - lj_bits);
    out_white = (1u << lj_bits) - 1;
    out_cfa = FHD_CFA_GBRG;
    out_rawc_y = 3;
    out_lj92 = 1;
    fps_nom = 25000;                /* Canon 1080p25; need sustained ≥24.976 */
    session_guid = ((uint64_t)get_us_clock() << 32) ^ get_ms_clock();

    /* NotifyBox expiry requests a GUI redraw during capture. Keep disk
     * take status on the recorder OSD, including PRE and card warm-up. */
    if (!ram) REC_LINE(0,0,"RAW: preparing...");
    /* MENU clears save_raw — re-enable only after geom is stuck, before SRM. */
    uint32_t prime_start=rp_now();
    uint32_t prime_clock=get_us_clock();
    if (!lj_prime_canon())
    {
        if (!lj_start_requested())
        {
            if (lj_engine_dead) REC_LINE(0,5000,"RAW DMA fault. Restart camera.");
            lj_disable_save_raw();
            out_lj92 = out_audio_ch = 0;
            return;
        }
        int preview = lj_wait_live_preview(50);
        snprintf(status, sizeof(status), preview
                 ? "Lossless: kick failed — Record again"
                 : "Lossless: need live preview (exit ISO/Q)");
        REC_LINE(0,5000,"RAW: %s",status);
        lj_disable_save_raw();
        out_lj92 = 0; out_audio_ch = 0;
        return;
    }

    /* A second REC during the prime should not allocate SRM or open a
     * new file after the request has already been cancelled. */
    if (!lj_start_requested())
    {
        lj_disable_save_raw();
        out_lj92 = out_audio_ch = 0;
        return;
    }
    struct card_info *card = disk ? raw_card() : NULL;
    struct output out = {0};
    lj_prime_us = (uint32_t)get_us_clock()-prime_clock;
    rp_elapsed(RP_canon_prime,prime_start);
    uint32_t name_start=rp_now();
    if (disk)
    {
        make_file_name(card, out.base, sizeof(out.base));
        clip_info_begin();
        rp_elapsed(RP_filename,name_start);
    }
    out_audio_ch = sound; /* Freeze channel count for the ring and every split WAVI. */
    rp_mark(RP_OPEN);
    int file_ok = ram || (usb_running ? (out.ok = write_headers(NULL,0,0,0)) : open_chunk(&out));
    rp_mark(RP_HEADER);
    uint32_t query=rp_now();
    uint64_t free_bytes = disk ? card_free_bytes(card) : 0;
    if (!ram) rp_elapsed(RP_space_query,query);
    uint64_t total_written = 0;

    uint32_t srm_start=get_us_clock();
    if (file_ok && lj_start_requested()) srm_grab(SRM_MAX_GRANTS);
    lj_srm_us = (uint32_t)get_us_clock() - srm_start;
    rp_elapsed(RP_srm,srm_start);
    rp_mark(RP_SRM);
    if (!file_ok || !srm_usable(0))
    {
        snprintf(status, sizeof(status), "Lossless: %s", file_ok ? "no SRM memory" : "file error");
        REC_LINE(0,4000,"RAW: %s",status);
        if (disk) close_chunk(&out);
#ifdef USB_LJ_MIRROR
        if (disk) mirror_send(5, NULL, 0, 0);
#endif
        lj_disable_save_raw();
        srm_release_all();
        out_lj92 = 0; out_audio_ch = 0;
        return;
    }
    uint32_t b0 = (srm_slot[0][0] + 0xfff) & ~0xfffu, b0end = (srm_slot[0][0] + SRM_GRANT_BYTES) & ~0xfffu;
    dma_clean_range(b0, b0end - b0);
    lj_param_mem = b0;
    /* QEMU ch12 for 2288x1286: 80 rows of 858 B = 0x10C20. 0x10000 overlaps the ring. */
    uint32_t thumb_bytes = 0x11000;
    lj_thumb = b0 + 0x1000;
    uint32_t ring0 = (lj_thumb + thumb_bytes + 0xfffu) & ~0xfffu;
    lj_nring = LJ_RING_BASE;
    if (ring0 + (lj_nring + 1) * LJ_RSLOT >= b0end)
    {
        snprintf(status, sizeof(status), "Lossless: no room for thumb+ring");
        REC_LINE(0,4000,"RAW: %s",status);
        if (disk) close_chunk(&out);
#ifdef USB_LJ_MIRROR
        if (disk) mirror_send(5, NULL, 0, 0);
#endif
        lj_disable_save_raw();
        srm_release_all();
        out_lj92 = 0; out_audio_ch = 0;
        return;
    }
    for (int i = 0; i < lj_nring; i++)
        lj_ring[i] = ring0 + i * LJ_RSLOT;
    lj_nareas = 0;
    lj_scratch = ring0 + lj_nring * LJ_RSLOT;
    lj_area_start[lj_nareas] = ring0 + (lj_nring + 1) * LJ_RSLOT;
    lj_area_end[lj_nareas++] = b0end;
    /* v36: every further block queues compressed frames. Two blocks held ~1.2 s; a ~2.1 s card stall lost 28 frames. */
    for (int g = 1; g < SRM_MAX_GRANTS; g++)
    {
        if (!srm_usable(g))
            break;
        int distinct = 1;
        for (int j = 0; j < g; j++)
            if (!lj_separate(srm_slot[g][0], srm_slot[j][0], SRM_GRANT_BYTES))
                distinct = 0;
        if (!distinct) break;
        lj_area_start[lj_nareas] = (srm_slot[g][0] + 0xfff) & ~0xfffu;
        lj_area_end[lj_nareas] = (srm_slot[g][0] + SRM_GRANT_BYTES) & ~0xfffu;
        dma_clean_range(lj_area_start[lj_nareas], lj_area_end[lj_nareas] - lj_area_start[lj_nareas]);
        lj_nareas++;
    }
    /* Keep room for a 16 MiB warm-up in grant zero. Take stereo
     * from the next SRM grant when available, before ring expansion. */
    lj_aud_base = 0;
    unsigned audio_area=out_audio_ch==2 && lj_nareas>1 ? 1 : 0;
    unsigned reserve=out_audio_ch==2 && !lj_prewrite ? 0x00800000u : 0x01000000u;
    if (out_audio_ch && lj_area_end[audio_area]-lj_area_start[audio_area] > reserve+LJ_AUD_RESERVE)
    {
        lj_area_end[audio_area] -= LJ_AUD_RESERVE;
        lj_aud_base = lj_area_end[audio_area];
    }
    /* The first-job grants already own all prime inputs, thumb and audio.
     * Run the optional general allocation in parallel with the ring kick. */
    lj_shoot_begin(ram ? 0 : raw_5d4_shoot_mode);
    lj_alloc_area = 0;
    lj_alloc_pos = lj_area_start[0];
    /* v20: start audio before the warm-up write: Canon's ADC delivered its first sample 62 ms after the first
     * video frame when started just before capture (v19). Samples before frame 0 are dropped by the writer. */
    uint32_t audio_start=rp_now();
    /* The ADC may stay on across takes. Only wait for callbacks when
     * this take actually subscribed to them. */
    int audio_active = !ram && lj_aud_start();
    rp_elapsed(RP_audio_init,audio_start);
    uint32_t lead_start=get_us_clock();
    uint32_t ring_start=rp_now();
    int primed = lj_prime_ring();
    lj_ring_us=(uint32_t)get_us_clock()-lead_start;
    if (advise && primed)
    {
        /* Advice only. A sample must never enable custom register access. */
        const volatile uint16_t *source =
            (const volatile uint16_t *)(uintptr_t)(lj_ring[0] | 0x40000000u);
        lj_suggested_format = lj_select_table(source, lj_active_window, format,
                                              &lj_stock_bits, &lj_alt_bits);
    }
    rp_elapsed(RP_ring_prime,ring_start);
    lj_shoot_finish();
    /* Only a validated output loan can pay for more capture slots. Keep
     * capture in SRM, leaving the primed first grant and PCM untouched. */
    if (lj_shoot_bytes >= (192u << 20) && lj_nareas > SRM_MAX_GRANTS)
        lj_nring = lj_expand_ring(lj_ring, LJ_RING_BASE, LJ_RING_MAX, LJ_RSLOT,
                                  lj_area_start, lj_area_end, SRM_MAX_GRANTS, LJ_OUTMAX);
    /* v40: tell the rest of ML a take is running (menu autosave, overlays). Only after srm_grab, which
     * needs RECORDING_STATE == 0; raw4k_task clears it after the session. */
    rp_mark(RP_PRIME);
    set_recording_custom(CUSTOM_RECORDING_RAW);
    lj_audio_lead_us=audio_active ? (uint32_t)get_us_clock()-lead_start : 0;
    if (audio_active)
    {
        uint32_t t = get_ms_clock();
        /* Direct capture can start after the first timestamped PCM has
         * landed. Keep the existing two-callback lead for card warm-up.
         * AUDF alignment still waits for four callbacks in lj_aud_write. */
        while (lj_aud_cbs < 2 && get_ms_clock() - t < 1500 && lj_start_requested())
        {
            if (!lj_prewrite && lj_aud_wpos && lj_aud_t0_valid && !lj_aud_inflight)
                break;
            msleep(20);
        }
        lj_aud_settle_ms = get_ms_clock() - t;
        if (lj_aud_cbs == 0 && lj_start_requested())
        {
            /* v27: the running stream stopped delivering (e.g. Live View interrupted). A new start would
             * not deliver either (v25/v26, audprb2), so this take records video only. */
            lj_aud_err |= 0x40;
            lj_aud_stop();
            out_audio_ch_dead = 1;
        }
    }
    rp_mark(RP_AUDIO);
    lj_hb_start(rp_on && !ram);
    /* Direct start leaves the whole output pool available for real frames. */
    int stereo_failed = out_audio_ch==2 && (!audio_active || !stereo_has_pcm());
    int prepared = usb_running ? (audio_active && !out_audio_ch_dead && lj_aud_cbs && lj_aud_t0_valid) :
                   !stereo_failed && lj_prepare_card(&out, card, free_bytes);
    if (out_audio_ch==2 && !stereo_has_pcm()) stereo_failed=1;
    int requested=lj_start_requested();
    if (stereo_failed || !prepared || !requested)
    {
        if (!ram) lj_aud_stop();
        if (out_audio_ch==2) stereo_finish();
        lj_hb_stop();
        if (disk) close_chunk(&out);
#ifdef USB_LJ_MIRROR
        if (disk) mirror_send(5, NULL, 0, 0);
#endif
        lj_disable_save_raw();
        /* No encoder has started. Only SRM slot 0 can be a live
         * target here. The separate output loan has never been used. */
        lj_shoot_release();
        if (!lj_engine_dead) srm_release_all();
        out_lj92 = out_audio_ch = 0;
        snprintf(status, sizeof(status), "%s", lj_engine_dead ? "DMA fault. Restart camera." :
                 stereo_phase==ST_LOCKED ? "Stereo fault. Restart camera." :
                 stereo_failed && requested ? "Stereo input failed" :
                 prepared || stereo_failed ? "Start cancelled" : "Card warm-up failed");
        REC_LINE(0,4000,"RAW: %s",status);
        return;
    }

    meter.valid = 0;
    lj_view = (struct meter_raster){LJ_CAPTURE_PITCH,LJ_CAPTURE_H,out_x,out_y,
                                   out_width,out_height,14,lj_bits};
    meter_begin(&lj_meter,raw_meter_menu,meter_time());
    if (meter_sparse_mode(raw_meter_menu-1)) lj_meter.stride=2;
    if (disk && cache_lj && !rp_on)
    {
        strip=fio_malloc(sizeof(*strip));
        if (strip) memset(strip,0,sizeof(*strip));
    }
    struct lj_budget scene={0};
    const int pressure = adaptive_io == 2 && disk;
    const int adaptive = pressure || (adaptive_io && !rp_on && disk && ml_rec_request!=REMOTE_TAKE_REQUEST);
    budget_to=0;
    struct queue_trend trend={.tick=get_ms_clock()};
    uint32_t capacity_bytes=0;
    for (int i=0;i<lj_nareas;i++)
    {
        unsigned area=lj_area_end[i]-lj_area_start[i];
        if (area>LJ_OUTMAX) capacity_bytes+=area-LJ_OUTMAX;
    }
    policy = take_begin(ml_only && ml_rec_request==1,timer_choice,loss_choice,get_ms_clock());
    lj_setup_ms = get_ms_clock() - lj_sess_ms;
    rp_mark(RP_TASKS);
    if (rp_on)
    {
        for (int g=0;g<lj_nareas;g++) rp->pool+=lj_area_end[g]-lj_area_start[g];
        ml_notify_cbr("rawbench_cpu_v1",&rp_cpu);
        rp->cpu_start=rp_now();
        if (rp_cpu) rp_cpu(0,NULL);
        rp->worker_start=rp_now();
        rp_sample_now(0,0,0,0,0,0,efic_temp);
    }
    /* Explicitly exclude PCM alignment, profiling, PRE, advice and
     * prewrite. None can consume a frame from before their own setup. */
    lj_offer_ring = primed && lj_reused && lj_standby && !sound && !ram &&
                    !rp_on && !precapture && !advise && !lj_prewrite;
    int workers_ok = lj_start_workers(rp_mode != RP_CAPTURE_ONLY);
    if (!workers_ok) ml_rec_request = 0;
    uint32_t osd_start_ms = get_ms_clock(), osd_last_ms = 0;
    struct remaining_window remaining = { .start_ms = osd_start_ms };
    clip_begin();
    settings_begin();
    const int estimate_left = disk && show_remaining;
    if (ram) NotifyBox(12000,"RAM test: %s, NO CLIP. REC stops",rp_mode==RP_CAPTURE_ONLY?"capture":"encode");
    /* The writer draws the armed/recording status below. */

    rp_mark(RP_NOTICE);

    uint32_t saved = 0, first_tick = 0;
    int failures = !workers_ok, have_first = 0;
    for (;;)
    {
        if (usb_running && (!usb_emit(0,NULL,0,0) || lj_aud_drop || lj_aud_err ||
                            lj_stats[3] || lj_stats[4] || lj_stats[5])) ml_rec_request = 0;
        if (ml_rec_request && RECORDING_H264) lj_canon_conflict = 1;
        int recording = raw4k_enabled && ml_rec_request && lv && movie_is_fhd25() && !RECORDING_H264;
        if (ram && (uint32_t)(get_ms_clock()-osd_start_ms)>=10000)
        {
            ml_rec_request=0;
            recording=0;
        }
        if (recording && !ram)
        {
            uint32_t poll=rp_now();
            clip_poll();
            rp_elapsed(RP_clip_poll,poll);
        }
        if (!recording && lj_cap_run)
        {
            lj_cap_run = 0;
            if (!ram && (armed || !out.ok)) lj_aud_stop();
        }
        /* Keep draining published output while capture finishes. A final
         * input can still arrive after the stop request. */
        if (!lj_cap_run && !lj_cap_alive) lj_enc_run = 0;
        if (srm_held && srm_pending() && lj_cap_run)
        {
            srm_pending_seen++;
            ml_rec_request = 0;
        }
        /* Keep the encoder's normal allocator and FIFO ownership. Only
         * retire complete JPEGs, never the slot being encoded. */
        if (ram)
        {
            /* Same slot ownership as the writer. Retire published JPEGs only. */
            uint32_t head=lj_qhead;
            __asm__ volatile ("" ::: "memory");
            while (lj_qtail!=head)
            {
                uint32_t slot=lj_qtail%LJ_QMAX;
                rp->released+=lj_q[slot].end-lj_q[slot].hdr;
                __asm__ volatile ("" ::: "memory");
                lj_qtail++;
                if (lj_space_sem) give_semaphore(lj_space_sem);
            }
            if (!lj_cap_run && !lj_cap_alive && !lj_enc_alive && lj_qhead==lj_qtail) break;
            msleep(5);
            continue;
        }
        if (armed)
        {
            uint32_t now=get_ms_clock();
            if (!recording || !ml_rec_request || lj_aud_drop || (out_audio_ch==2 && stereo_fault) ||
                (ml_rec_request==RAW_ARMED && now-osd_start_ms>=60000))
            {
                cancelled=1;
                ml_rec_request=0;
                lj_auto_mode=0;
                lj_qtail=lj_qhead;
                if (lj_space_sem) give_semaphore(lj_space_sem);
                if (!lj_cap_run && !lj_cap_alive && !lj_enc_alive) break;
                msleep(5);
                continue;
            }
            int waiting=ml_rec_request==RAW_ARMED && !lj_event;
            unsigned depth=lj_qhead-lj_qtail;
            __asm__ volatile ("" ::: "memory");
            unsigned blocked=lj_stats[6];
            unsigned release=pre_release(depth,limit,waiting && blocked!=waits);
            if (auto_history && waiting && blocked!=waits && release<depth)
            {
                struct lj_place cursor={lj_alloc_area,lj_alloc_pos,0};
                unsigned fit=pre_make_room(lj_q,LJ_QMAX-1,lj_qtail,depth,release,
                    cursor,lj_area_start,lj_area_end,lj_nareas,sizeof(mlv_vidf_hdr_t),
                    LJ_ALIGN,LJ_OUTMAX);
                if (lj_qhead-lj_qtail==depth && ml_rec_request==RAW_ARMED && !lj_event)
                    release=fit;
            }
            waits=blocked;
            /* A stalled encoder can leave a short FIFO older than the
             * available PCM. Keep one second of margin for callbacks. */
            if (depth && lj_aud_rpos)
            {
                uint32_t stamp=get_us_clock();
                while (release<depth &&
                       stamp-lj_q[(lj_qtail+release)%LJ_QMAX].tick>3000000u)
                    release++;
            }
            if (release)
            {
                if (rp_on)
                    for (unsigned j=0;j<release;j++)
                    {
                        struct lj_record *r=&lj_q[(lj_qtail+j)%LJ_QMAX];
                        rp->released+=r->end-r->hdr;
                    }
                lj_qtail+=release;
                if (lj_space_sem) give_semaphore(lj_space_sem);
            }
            if (waiting)
            {
                lj_aud_rpos=pre_audio_tail(lj_aud_wpos,LJ_AUD_BPS);
                if (now-osd_last_ms>=250)
                {
                    osd_last_ms=now;
                    /* Retained PRE frames are history, not a disk backlog.
                     * Drain the mailbox even before the trigger. */
                    if (lj_meter.mode && lj_meter.ready)
                    {
                        meter_consume(&lj_meter,&meter);
                        meter_draw(1);
                    }
                    REC_LINE(0,0,
                        "LJ PRE %s %u/%u  REC saves  %u s   ",
                        lj_auto_mode==3?"Flash":lj_auto_mode==2?"Focus":lj_auto_mode?"Motion":"Manual",
                        depth-release,limit,60-(now-osd_start_ms)/1000);
                }
                msleep(5);
                continue;
            }
            /* Never revive a cancelled request when an auto trigger arrives. */
            uint32_t irq = cli();
            if (ml_rec_request == RAW_ARMED) ml_rec_request = 1;
            int committed = ml_rec_request == 1;
            sei(irq);
            if (!committed) continue;
            lj_auto_mode=0;
            armed=0;
            osd_start_ms=osd_last_ms=remaining.start_ms=now;
            settings_begin();
            clip_info_settings();   /* the wait may have been long */
            osd_last_ms=now-500; /* refresh the recording status immediately */
        }
        /* Write during the take, including while an encode is in flight. */
        uint32_t qdepth = lj_qhead - lj_qtail;
        /* v16: drain the whole queue before sleeping (was 2 runs, then msleep 5 even with frames queued). */
        for (int batch = 0; qdepth && batch < 64 && lj_qhead != lj_qtail; batch++)
        {
            uint32_t t = lj_qtail, i = t % LJ_QMAX;
            uint32_t ready = lj_qhead - t;
            __asm__ volatile ("" ::: "memory");
            if (!have_first)
            {
                if (recording)
                    lj_timing_valid = fps_5d4_timing(&lj_line_clocks, &lj_frame_lines);
                lj_first_queue_ms = get_ms_clock() - lj_sess_ms;
                first_tick = lj_q[i].tick;
                if (precapture) lj_origin_frame=lj_q[i].frame;
                have_first = 1;
            }
            /* Coalesce smaller JPEGs when behind, still capped at 16 MiB
             * and the current grant by lj_span. */
            /* lj_span sees exact padded lengths. An earlier noisy frame
             * must not limit how many small ready records fit this write. */
            int n = (int)MIN(ready, batch_limit), k = 0;
            if (pressure)
            {
                uint32_t next = lj_encoded_next;
                uint32_t captured = lj_captured;
                /* The capture currently in progress isn't published yet. */
                n = (int)budget_pressure(n, captured-next+(unsigned)!!lj_cap_run, lj_nring);
            }
            uint64_t before = out.written;
            int chunk = out.chunk;
            int wrote_ok = 0;
            if (disk && free_bytes <= RESERVE_BYTES + total_written + out.written + 16 * 1024 * 1024)
            {
                /* Treat the reserve as terminal. Otherwise the failure path
                 * retires one frame and continues capturing without saving. */
                out.ok = 0;
            }
            else
            {
                uint32_t tw = (uint32_t)get_us_clock();
                lj_hb_mark();
                wrote_ok = lj_write_run(&out, t, n, first_tick, &k,
                                        adaptive ? budget_bytes(ready) : 16u<<20);
                uint64_t offset = out.chunk == chunk ? before : (uint64_t)header_bytes();
                if (out.written > offset)
                    lj_wlog(tw, offset, (uint32_t)(out.written - offset), 0);
            }
            for (int j=0;j<k;j++)
            {
                struct lj_record *written=&lj_q[(t+j)%LJ_QMAX];
                clip_frame(&clip,written->tick);
                review_written(strip,written->frame);
                budget_note(&scene,written->end-written->hdr);
            }
            saved += k;                       /* complete frames, even after a torn write */
            if (!wrote_ok)
            {
                failures++;
                if (!out.ok)
                {
                    /* The card write failed. End the take and drop what is queued. */
                    ml_rec_request = 0;
                    k = (int)(lj_qhead - t);
                    if (k < 1)
                        k = 1;
                }
                else
                    k = 1;
            }
            if (out.chunk != chunk)
                total_written += before;
            __asm__ volatile ("" ::: "memory");
            if (rp_on)
                for (int j=0;j<k;j++)
                {
                    struct lj_record *r=&lj_q[(t+j)%LJ_QMAX];
                    rp->released+=r->end-r->hdr;
                }
            lj_qtail = t + k;
            if (lj_space_sem) give_semaphore(lj_space_sem);
            if ((int)(get_ms_clock() - osd_last_ms) >= 500)
                break;              /* v18: keep the status OSD updating while the card is busy */
        }
        uint32_t audio_limit = have_first && out_audio_ch ? lj_aud_limit(first_tick) : 0;
        if (!lj_cap_run && !lj_cap_alive && !lj_enc_alive && lj_aud_take &&
            (!out.ok || lj_aud_covered(first_tick,audio_limit)))
            lj_aud_stop();
        if (have_first && out.ok && !lj_aud_write(&out, first_tick, audio_limit, 0, &total_written))
        {
            ml_rec_request=0;
            failures++;
        }
        if ((int)(get_ms_clock() - osd_last_ms) >= 500)
        {
            uint32_t draw=rp_now();
            osd_last_ms = get_ms_clock();
            if (rp_on) rp_sample_now(osd_last_ms-lj_sess_ms,lj_stats[0],lj_stats[1],
                saved,lj_stats[3]+lj_stats[4]+lj_stats[5],lj_qhead-lj_qtail,efic_temp);
            int seconds = recording && policy.ms ? (int)take_left(&policy,osd_last_ms)
                                                : (int)((osd_last_ms-osd_start_ms)/1000);
            /* Keep essential status visible. Skip optional graphics
             * while the card is more than one normal run behind. */
            int backlog = lj_qhead-lj_qtail > LJ_RUN_MAX;
            if (lj_meter.mode)
            {
                meter_consume(&lj_meter,&meter);
                meter_draw(recording && !backlog);
            }
            if (settings.count && recording) settings_read(osd_last_ms - osd_start_ms);
            rec_aux(recording && (estimate_left || (!backlog && sound_meter.enabled)));
            uint64_t available=0;
            if (estimate_left)
                available=draw_remaining(&remaining, card, osd_last_ms, saved, free_bytes,
                               total_written + out.written, recording,
                               out.ok && !failures && lj_qhead - lj_qtail <= LJ_RUN_MAX);
            /* Track the queue even while behind: that is when a scene
             * heavier than the card needs the warning. Text only. */
            if (recording && saved && write_bytes)
            {
                uint32_t average=(uint32_t)(write_bytes/saved);
                if (scene.heavy>average) average=scene.heavy;
                unsigned capacity=capacity_bytes/(average+LJ_ALIGN);
                queue_observe(&trend,osd_last_ms,lj_qhead-lj_qtail,MIN(capacity,LJ_QMAX));
                if (trend.seconds)
                {
                    bmp_fill(COLOR_EMPTY,40,12,220,22);
                    if (trend.rising>=8)
                        bmp_printf(FONT_SMALL,40,12,"Too detailed ~%us: 12-bit",trend.seconds);
                    else
                        bmp_printf(FONT_SMALL,40,12,"Queue fills ~%u s",trend.seconds);
                }
            }
            if (recording && estimate_left && !backlog && saved && write_bytes)
            {
                if (adaptive && scene.frames>=25 && remaining.rate)
                {
                    unsigned rate=(scene.heavy*25u+(out_audio_ch?LJ_AUD_BPS:0));
                    unsigned sec=available/rate;
                    bmp_printf(FONT_SMALL,260,12,"Scene ~%u s  %u MB/s    ",sec,rate/1000000u);
                }
            }
            if (recording && !backlog) sound_draw(osd_last_ms);
            int lost = (int)(lj_stats[3] + lj_stats[4] + lj_stats[5]);
            REC_LINE(recording,0,
                       "%s%02d:%02d %dx%d %u.%u MB/s %d lost Q%d %d/%d%s",
                       recording ? (policy.ms ? "REC -" : "REC ") : "SAVE ",
                       seconds / 60, seconds % 60, (int)out_width, (int)out_height,
                       WRITE_RATE_MB, lost, (int)(lj_qhead - lj_qtail), (int)saved, (int)lj_stats[1],
                       clip_marks_osd());
            snprintf(status, sizeof(status), "Lossless %s: %d enc, %d saved, %d lost, %d retries",
                     usb_running ? "USB" : card->type, (int)lj_stats[1], (int)saved,
                     (int)(lj_stats[3] + lj_stats[4] + lj_stats[5]), (int)lj_stats[2]);
            rp_elapsed(RP_osd,draw);
        }
        if (!lj_cap_run && !lj_cap_alive && !lj_enc_alive && lj_qhead == lj_qtail)
            break;
        /* Do not sleep with a backlog. Bound idle waits for stop and audio servicing. */
        if (lj_qhead == lj_qtail)
        {
            if (lj_writer_sem)
            {
                int woke=take_semaphore(lj_writer_sem,5)==0;
                if (rp_on && woke && lj_qhead!=lj_qtail) rp_elapsed(RP_writer_wake,lj_published[lj_qtail % LJ_QMAX]);
            }
            else msleep(5);
        }
    }
    if (rp_on)
        rp_finish_sample((uint32_t)get_ms_clock()-lj_sess_ms,lj_stats[0],lj_stats[1],
                         saved,lj_stats[3]+lj_stats[4]+lj_stats[5],lj_qhead-lj_qtail,efic_temp);
    if (rp_cpu)
    {
        rp_cpu(3,rp->cpu);
        rp->cpu_us=rp_now()-rp->cpu_start;
    }
    if (lj_meter.mode) meter_draw(0);
    rec_clear();
    uint32_t target = have_first && out.ok && out_audio_ch ? lj_aud_limit(first_tick) : 0;
    if (!ram) lj_aud_finish(first_tick, target);
    if (out_audio_ch==2) stereo_finish();
    lj_hb_stop();
    if (have_first && out.ok && !lj_aud_write(&out, first_tick, target, 1, &total_written))
        failures++;
    if (target && out.ok && (lj_aud_drop || lj_aud_bytes_out != target))
        lj_aud_err |= 0x100;
    int count = out.chunk + !!(out.frames || out.audio_frames);
    if (disk)
    {
        uint32_t closing=rp_now();
        write_marks(&out);
        if (!out.ok) mlv_stop_flags |= 8;
        close_chunk(&out);
        if (!out.ok) mlv_stop_flags |= 8;
        if (count > 0 && !patch_file_counts(&out, count))
        {
            out.ok = 0;
            NotifyBox(4000, "RAW: clip count not written to every piece");
        }
        if (!out.ok && !failures) failures++;
        clip_info_done(out.base, saved, header_blocks_bytes());
        rp_elapsed(RP_close,closing);
    }
#ifdef USB_LJ_MIRROR
    if (disk) mirror_send(!lj_huff_error && saved && out.ok && !failures && !mlv_stop_flags && (!out_audio_ch || !lj_aud_err) ? 4 : 5,
                  NULL, 0, 0);
#endif
    /* The PC names these bits in tools/5d4_lj_mirror.py (REASONS). */
    if (usb_running)
        usb_reason = (!!lj_canon_conflict) | (!!srm_pending_seen) << 1 | (!!lj_engine_dead) << 2 |
            (!!lj_huff_error) << 3 | (!out.ok) << 4 | (!!failures) << 5 | (!!mlv_stop_flags) << 6 |
            (clip.invalid || clip.gaps) << 7 | (!!lj_stats[3]) << 8 | (!!lj_stats[4]) << 9 |
            (!!lj_stats[5]) << 10 | (!!lj_aud_drop) << 11 | (!!lj_aud_err) << 12 |
            (!target || lj_aud_bytes_out != target) << 13 | (saved != lj_stats[0]) << 14 | (!saved) << 15;
    if (usb_running)
        usb_success = saved && saved == lj_stats[0] && !lj_canon_conflict && !srm_pending_seen &&
                      !lj_engine_dead && !lj_huff_error && out.ok && !failures &&
                      !mlv_stop_flags && !clip.invalid && !clip.gaps && !lj_stats[3] &&
                      !lj_stats[4] && !lj_stats[5] && out_audio_ch==1 && lj_aud_frames &&
                      !lj_aud_err && !lj_aud_drop && target && lj_aud_bytes_out==target;
    if (disk && !strip && saved && out.ok && !failures)
    {
        snprintf(review_name,sizeof(review_name),"%s",out.base);
        review_guid=session_guid;
        review_count=saved;
        play_chunks=count;
        play_depth=lj_bits;
        review_header=header_bytes();
        play_w=out_width; play_h=out_height;
    }
    if (disk && !cancelled && !failures && out.ok && !rp_on)
    {
        budget_from=format;
        budget_crop=out_width*65536u+out_height;
        budget_card=card;
        /* Include time lost between writes only while video was queued.
         * A slow producer leaves the card idle and should not penalize it. */
        budget_to=budget_format(&scene,format,write_us_total + lj_wr_idle_q_us,
                                precapture?0:lj_alloc_wait_us);
    }
    review_first=lj_origin_frame;
    rp_mark(RP_CLOSE);
    if (disk)
    {
        take_finish("LJ92",saved,lj_stats[3]+lj_stats[4]+lj_stats[5],failures,policy.reason);
        take_report.lj = 1;
        take_report.audio = take_audio(out_audio_ch, target, lj_aud_bytes_out, lj_aud_drop, lj_aud_err);
        take_report.audio_drops = lj_aud_drop;
        take_report.gaps = clip.gaps;
        if (saved && clip.frames == saved && !clip.invalid && out.ok && !failures)
            take_report.rate = take_kbps(write_bytes, 0, clip.elapsed + clip.period);
    }
    if (lj_verify) lj_exposure_note(-2, get_us_clock());
    /* No more encoder or writer users. Release before opening the log.
     * A failed encoder stop may still have DMA targeting either pool. */
    if (!lj_engine_dead) lj_shoot_release();
    if (disk && !cancelled) lj_save_log(file_ok ? out.base : "(no file)", card, saved, failures, first_tick);
    /* v33: keep LTKIDS armed between takes. lj_disarm's lv_set_raw_wp(2) after take 1 put Canon in the
     * 2304x1290 layout for takes 2+, while ch8 kept the 2248 size (row shear). */
    lj_disable_save_raw();
    if (!lj_engine_dead) srm_release_all();
    if (!usb_running && rp_on && !cancelled)
    {
        FILE *profile = FIO_CreateFileOrAppend("ML/LOGS/RAW4K.LOG");
        if (profile)
        {
            if (ram)
                my_fprintf(profile,"\nRAM FHD-LJ92 captured=%u encoded=%u failed=%u overruns=%u cap_stalls=%u saved=0 write_fail=0\n",
                           lj_stats[0],lj_stats[1],lj_stats[3],lj_stats[4],lj_stats[5]);
            if (lj_shoot_bytes)
            {
                my_fprintf(profile,"\nRPAREAS %u", (unsigned)SRM_MAX_GRANTS);
                for (int i=0;i<lj_nareas;i++)
                    my_fprintf(profile," %u",lj_area_end[i]-lj_area_start[i]);
            }
            my_fprintf(profile,"\nRPPOLICY %u %u", (unsigned)pressure, (unsigned)advise);
            my_fprintf(profile,"\nRPOPT %u %u %u %u",batch_limit,precapture,
                       (unsigned)settings_menu,(unsigned)show_remaining);
            for (int mod=module_get_next_loaded(-1);mod>=0;mod=module_get_next_loaded(mod))
                my_fprintf(profile,"\nRPMOD %s",module_get_name(mod));
            my_fprintf(profile,"\nRPMETA %u %d %d %d %d %d %s %d %d %d %d %d %d\n",
                       rp_request_ms, format, (int)out_width, (int)out_height, (int)out_x,
                       (int)out_y, card->type, lj_verify, lj_prewrite, !!out_audio_ch,
                       (int)lj_meter.mode, lj_nring, lj_nareas);
            rp_dump(profile);
            FIO_CloseFile(profile);
        }
    }
    out_lj92 = 0; out_audio_ch = 0;
    if (ram) redraw();
    if (disk && saved)
    {
        const char *base = out.base;
        for (const char *c = out.base; *c; c++)
            if (*c == '/')
                base = c + 1;
        snprintf(last_file, sizeof(last_file), "%s%s", base, out.chunk ? " +" : "");
    }
    take_result(status,sizeof(status),&clip,saved,
                result_total(lj_stats[0],lj_origin_frame),write_kbps());
    if (!ram && (lj_aud_err & 0x100))
        snprintf(status,sizeof(status),"LJ: %u saved, audio incomplete",saved);
    if (!ram && (lj_aud_err & 0x80))
        snprintf(status,sizeof(status),"LJ: %u saved, audio missing (PRE sync)",saved);
    if (!ram && (lj_aud_err & 0x200))
        snprintf(status,sizeof(status),"LJ: %u saved, stereo fault",saved);
    if (ram) snprintf(status,sizeof(status),"RAM: %u cap, %u enc. No clip.",lj_stats[0],lj_stats[1]);
    if (cancelled) snprintf(status,sizeof(status),"LJ PRE cancelled%s",(lj_aud_drop || (lj_aud_err&0x200))?" (audio loss)":"");
    if (!ram && (lj_aud_err & 0x200) && stereo_phase==ST_LOCKED)
        snprintf(status,sizeof(status),"Stereo fault. Restart camera.");
    if (!workers_ok) snprintf(status, sizeof(status), "LJ recorder worker unavailable");
    if (lj_huff_error)
        snprintf(status, sizeof(status), "Unexpected Canon JPEG table. Recording stopped.");
    if (lj_engine_dead)
        snprintf(status, sizeof(status), "DMA fault after %u saved. Restart camera.", saved);
    if (!ram && !cancelled && !lj_engine_dead && !lj_huff_error && !(lj_aud_err & 0x380) &&
        !failures && !mlv_stop_flags && saved && saved==lj_stats[0]-lj_origin_frame &&
        !lj_stats[2] && !lj_stats[3] && !lj_stats[4] && !lj_stats[5])
    {
        REC_LINE(0,3000,"%s",status);
    }
    else if (lj_stats[2] && !ram && !cancelled && !lj_engine_dead && !lj_huff_error && !(lj_aud_err & 0x380))
        REC_LINE(0,5000,"%s  %u retries",status,(unsigned)lj_stats[2]);
    else REC_LINE(0,5000,"RAW: %s",status);
}
