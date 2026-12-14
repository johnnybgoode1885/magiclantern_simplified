/* 5D4 1080p25 lossless RAW (14-bit LJ92) — target ≥24.976 fps (Canon 25.00).
 * Included by mlv_lite_5d4.c.
 *
 * LTKIDS 2248×1265 packed RAW14 to a single LJ92 slice, 25 fps.
 * Hold lv_save_raw(1). Capture = PepperPack2 kick into ML ring. Steal-after-prime
 * false-triggered — disabled until continuous ch8 is proven another way.
 * RAM / engine registers only; nothing persistent. */

#include "fhd_lj_decisions.h"
#include "fhd_lj_geometry.h"
#include "fhd_lj_huffman.h"

#define LJ_W(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define LJ_P0 ((volatile uint32_t *)0x56a30)
#define LJ_GEOM_REC  0x04f00f5eu           /* 2248×1265 packed (LTKIDS) — Canon 1080p source */
#define LJ_EDMAC 0xd0026400u
#define LJ_RING_MAX 6                      /* ring=4 overran; ring=6 did not */
#define LJ_RSLOT 0x00500000u
#define LJ_OUTMAX 0x00500000u              /* > one uncompressed 2248×1265 frame */
#define LJ_ALIGN 0x1000u
#define LJ_RUN_MAX 6                       /* ~16 MB card writes */
#define LJ_QMAX 128                        /* v37: four blocks hold ~70-80 frames */
#define LJ_STALL_US 50000                  /* v39: jobs finish in <= 24 ms; 90 ms cost 2-3 frames per stall. use one attempt per frame */
#define LJ_ATTEMPTS 3
#define LJ_EMPTY 0xffffffffu
#define LJ_SPILL_Q 8                       /* only used if write_live */

static int *raw_lossless_ptr;
#define raw_lossless (*raw_lossless_ptr)
static int *lj_area_ptr;
static const struct lj_window *lj_active_window;

static uint32_t lj_param_mem, lj_thumb;
static uint32_t lj_ring[LJ_RING_MAX], lj_scratch;
static int lj_nring;
static uint32_t lj_area_start[SRM_MAX_GRANTS], lj_area_end[SRM_MAX_GRANTS];
static int lj_nareas;
static uint32_t lj_q_max;          /* v36: most encoded frames waiting for the card */
static int lj_lvr_count;

static struct { uint32_t hdr, addr, size, end, frame, tick; } lj_q[LJ_QMAX];
static volatile uint32_t lj_qhead, lj_qtail;
static volatile uint32_t lj_captured, lj_encoded_next;
static uint32_t lj_tick[LJ_RING_MAX];
static uint8_t lj_ok[LJ_RING_MAX];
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
static struct semaphore *lj_cap_sem;
static struct semaphore *lj_space_sem;   /* v40: writer frees queue space */
static uint32_t lj_bits = 14;
static const uint32_t *lj_huffman;
static volatile int lj_huff_error;
enum { LJ_HUFF_STOCK = 1, LJ_HUFF_WRITE, LJ_HUFF_DHT, LJ_HUFF_RESTORE };
static uint32_t lj_alloc_wait_us, lj_alloc_wait_max_us;
static volatile int lj_engine_dead;        /* latched until reboot after Stop fault */

static int lj_sem_ok(struct semaphore *s)
{
    return lj_sem_handle_ok((uintptr_t)s);
}

static void lj_done_cb(uint32_t r0, uint32_t r1)
{
    lj_slots[4] = r0;
    lj_slots[5] = r1;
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

static int lj_save_raw_on;                 /* 1 after arm/test turned it on */

/* FE129AD4 updates the flag at [FE129E9C] + 4 itself. */
static void lj_enable_save_raw(void)
{
    call("lv_save_raw", 1);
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
    LJ_W(LJ_EDMAC) = 0;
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
    while (get_us_clock() - t0 < need)
        lj_e_poll();
    lj_kd_n++;
    lj_kd_cur = need;
    lj_kd_max = MAX(lj_kd_max, need);
}
static int lj_kick_to(uint32_t sb, uint32_t base, uint32_t *off_out)
{
    if (!sb || sb != lj_shadow_base() || !lj_capture_address(base) ||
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
    LJ_W(LJ_EDMAC) = 0;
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
        if (live == last && prev_poll && now - lm >= 3000 && !p_off &&
            live > base && live - base < LJ_CAPTURE_BYTES)
            p_off = live - base;            /* cursor stood still mid-capture: inter-frame pause */
        prev_poll = now;
        if (live != last) { last = live; lm = now; }
        if (!g_done && live > base && live - base <= LJ_RSLOT)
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
        if (live >= base && live - base <= LJ_RSLOT)
        {
            off = live - base;
            if (off >= LJ_CAPTURE_BYTES)
            {
                if (off_out) *off_out = off;
                LJ_W(LJ_EDMAC) = 0;
                if (LJ_P0[1] != LJ_SEL_REC)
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
    if (off_out) *off_out = off;
    LJ_W(LJ_EDMAC) = 0;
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
        if (a != a0)
            return 1;
        msleep(10);
    }
    return 0;
}

/* Prime with the live channel 8 destination. Never replay a previous take. */
static int lj_prime_canon(void)
{
    if (!lj_wait_live_preview(800))
        return 0;
    call("lv_set_raw_wp", 13);          /* v34: selector 0x2E must match the 2248 ch8 size */
    msleep(50);
    lj_enable_save_raw();
    msleep(400);                /* match stream-first-run settle before kick */
    uint32_t sb = lj_shadow_base();
    uint32_t off = 0;
    for (int try = 0; try < 6; try++)
    {
        if (try == 3)
        {
            /* v34: no fallback to selector 0x8, it feeds 2304-px rows into the 2248 layout */
            call("lv_set_raw_wp", 13);
            msleep(50);
            lj_enable_save_raw();
            msleep(200);
        }
        if (!sb || sb != lj_shadow_base() || !lj_save_raw_on) return 0;
        uint32_t shadow = LJ_W(sb + 0x26408);
        if (shadow & 0x80000000u) return 0;
        if (lj_kick_to(sb, shadow & 0x3fffffffu, &off))
            return 1;
    }
    return 0;
}

/* After SRM ring exists: optional warm kick into slot 0. */
static void lj_prime_ring(void)
{
    uint32_t sb = lj_shadow_base(), off = 0;
    for (int try = 0; try < 3; try++)
    {
        if (lj_kick_to(sb, lj_ring[0] & 0x3fffffff, &off))
            return;
        msleep(20);
    }
}

/* ltkbench3 (HW): a job running across Canon LV's per-frame D0082408 write that SETS bit 28 dies (output DMA
 * and JpCore never finish); jobs started 0..4 ms after the bit-28 clear or 32..36 ms after it (i.e. just after
 * the set) all complete in 21.7 ms. So Start right after the 0->1 edge of bit 28: ~38 ms until the next one.
 * Sleep until shortly before the predicted edge, then watch it; fall back to watching a whole frame. */
static uint32_t lj_last_rise;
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
    uint32_t shb = lj_shadow_base();
    if (!shb) return 0;
    volatile uint32_t *c8 = (volatile uint32_t *)(shb + 0x82408);
    /* v9 (ltkbench8, 20/20): LV frame event E = ch41 (preview reader) address swap, seen in the shared shadow.
     * A job started E+2..E+10 ms finishes before the event ~5-7 ms ahead of the next E that kills running jobs. */
    *ready_us = 0;
    uint32_t ts = get_us_clock();
    while (get_us_clock() - ts < 300000)
    {
        int ready = *unpack_shadow == 0x20;
        uint32_t now = get_us_clock();
        lj_e_poll();
        uint32_t el = lj_e_last;            /* snapshot before now: capture task may update it */
        now = get_us_clock();
        int hi = (*c8 & 0x10000000) != 0;
        if (ready && !*ready_us) *ready_us = now - t0;
        uint32_t ph = now - el;
        int known = el && ph < 38000;   /* older: an E was missed, fall back to bit 28 */
        int kick_recent = now - lj_kick_t < LJ_KG_BEFORE;
        if (ready && kick_recent && ((known && ph >= 2000 && ph <= 10000) || (!known && hi)))
        {
            lj_kwait++;
            continue;
        }
        if (ready && ((known && ph >= 2000 && ph <= 10000) || (!known && hi)))
        {
            if (!hi) lj_late_start++;
            lj_last_rise = now;
            lj_start_ph = known ? ph : 0xffffffff;
            return 1;
        }
        /* v10: ready but past the window: give the CPU to the card writer (lower priority) instead of
         * spinning; one 10 ms tick only while the next window (E+40+2 ms) is >= 22 ms away. */
        if (ready && known && ph > 7000 && 42000 - ph >= 22000)
        {
            lj_sleeps++;
            msleep(10);
        }
    }
    lj_phase_miss++;
    return *unpack_shadow == 0x20;
}

static uint32_t lj_encode(uint32_t input, uint32_t out, uint32_t *us)
{
    if (lj_engine_dead)
        return 0;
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
    dcache_clean(B, 0x1000);
    /* Drop a stale SOI so a failed job cannot be accepted as the previous JPEG. */
    *(volatile uint16_t *)out_uc = 0;
    uint32_t size = 0, t0 = get_us_clock(), count0 = lj_done_count;
    uint32_t unpack_us = 0, cbr_us = 0, stop_us = 0;
    int wrote_during = lj_writing;
    lj_in_job = 1;
    set(args, lj_done_cb);
    /* Set is a message to Canon's own task: do not spin (Set->ready 21 ms while spinning;
     * ltkbench sleeping waits). Capture runs concurrently: no kick mutex (ltkbench C: 20/20 kicks
     * during encodes; failures were frame-phase, not overlap). */
    int go = lj_wait_ready_phase(unpack_shadow, t0, &unpack_us);
    /* 5D4.133 Mem1ToRaw Set replay: D0120400 and D0120440.
     * Touch only a stock pair in our ready job, never in Canon modes. */
    volatile uint32_t *banks = (volatile uint32_t *)0xd0120400;
    int ready = go && *unpack_shadow == 0x20;
    int changed = 0;
    if (ready && lj_huffman)
    {
        if (!lj_banks_match(banks, lj_canon))
            lj_huff_error = LJ_HUFF_STOCK;
        else
        {
            changed = 1;
            if (!lj_write_banks(banks, lj_huffman))
                lj_huff_error = LJ_HUFF_WRITE;
        }
    }
    if (ready && !lj_huff_error)
    {
        lj_job_e1 = 0;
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
            uint32_t rec = lj_slots[5], guess = 0, err = 0;
            if ((rec & 3) == 0 && (rec & 0x3fffffff) >= 0x1000 && (rec & 0x3fffffff) < 0x20000000)
            {
                uint32_t rec_uc = (rec & 0x3fffffff) | 0x40000000;
                guess = LJ_W(rec_uc);
                err = LJ_W(rec_uc + 4);          /* Mem1ToRawCompleteCBR word 1 */
            }
            if (err)
            {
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
                lj_spurious++;              /* late callback of an earlier job: keep waiting */
                continue;
            }
            if (!lj_matches_raster(p, guess, out_width, out_height))
            {
                lj_spurious++;
                break;
            }
            if (lj_huffman && !lj_dht_matches(p, guess, lj_huffman))
            {
                lj_huff_error = LJ_HUFF_DHT;
                break;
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
    /* Restore before releasing a completed job. On a timeout or encoder
     * error, stop the stream first so we never switch tables mid-scan. */
    if (changed && (size || lj_huff_error))
    {
        if (!lj_write_banks(banks, lj_canon))
            lj_huff_error = LJ_HUFF_RESTORE;
        changed = 0;
    }
    *us = get_us_clock() - t0;
    {
        uint32_t t_stop = get_us_clock();
        stop();
        stop_us = get_us_clock() - t_stop;
    }
    if (changed && !lj_write_banks(banks, lj_canon))
        lj_huff_error = LJ_HUFF_RESTORE;
    if (lj_huff_error)
    {
        size = 0;
        if (lj_huff_error == LJ_HUFF_RESTORE)
            lj_engine_dead = 1;
        ml_rec_request = 0;
    }
    lj_last_unpack_us = unpack_us;
    lj_last_cbr_us = cbr_us;
    lj_last_stop_us = stop_us;
    lj_in_job = 0;
    return size;
}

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

static uint32_t lj_alloc(void)
{
    for (int tries = 0; tries <= lj_nareas; tries++)
    {
        uint32_t pos = lj_alloc_pos;
        if (pos + LJ_ALIGN + LJ_OUTMAX <= lj_area_end[lj_alloc_area] && lj_range_free(pos, LJ_ALIGN + LJ_OUTMAX))
            return pos;
        if (pos + LJ_ALIGN + LJ_OUTMAX > lj_area_end[lj_alloc_area])
        {
            lj_alloc_area = (lj_alloc_area + 1) % lj_nareas;
            lj_alloc_pos = lj_area_start[lj_alloc_area];
            continue;
        }
        return 0;
    }
    return 0;
}

static void lj_encoder_task(void)
{
    lj_enc_alive = 1;
    while (!lj_engine_dead && !lj_huff_error && (lj_enc_run || lj_encoded_next < lj_captured))
    {
        uint32_t f = lj_encoded_next;
        if (f >= lj_captured)
        {
            take_semaphore(lj_cap_sem, 20);
            continue;
        }
        int r = f % lj_nring;
        if (lj_ok[r])
        {
            uint32_t pos = 0;
            uint32_t aw0 = 0;
            while (!(pos = lj_alloc()) && lj_qhead != lj_qtail)
            {
                lj_stats[6]++;
                if (!aw0) aw0 = get_us_clock();
                if (lj_space_sem) take_semaphore(lj_space_sem, 5); else msleep(5);
            }
            if (aw0)
            {
                uint32_t d = get_us_clock() - aw0;
                lj_alloc_wait_us += d;
                if (d > lj_alloc_wait_max_us) lj_alloc_wait_max_us = d;
            }
            if (pos && lj_qhead - lj_qtail < LJ_QMAX)
            {
                uint32_t out = (pos + sizeof(mlv_vidf_hdr_t) + LJ_ALIGN - 1) & ~(LJ_ALIGN - 1);
                uint32_t size = 0, us = 0, att = 0;
                while (att < LJ_ATTEMPTS && !size && !lj_engine_dead && !lj_huff_error)
                {
                    att++;
                    size = lj_encode(lj_ring[r] & 0x3fffffff, out, &us);
                    if (!size)
                        lj_stats[2]++;
                }
                if (lj_engine_dead)
                    break;    /* keep the input slot and unpublished output pinned */
                lj_stats[7] = MAX(lj_stats[7], att);
                if (size)
                {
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
                    lj_alloc_pos = lj_q[i].end;
                    lj_qhead = lj_qhead + 1;
                    lj_q_max = MAX(lj_q_max, lj_qhead - lj_qtail);
                    lj_stats[1]++;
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

/* Kick only when encoder idle — PepperPack2 vs Mem1ToRaw. */
static void lj_capture_task(void)
{
    lj_cap_alive = 1;
    uint32_t sb = lj_shadow_base();
    uint32_t f = 0;
    /* v32: v31 dropped one torn frame at the start of every take (the prime kick leaves a random phase).
     * Settle the phase on two scratch captures before frame 0. */
    for (int i = 0; i < 2 && lj_cap_run; i++)
    {
        uint32_t off = 0;
        lj_kick_guard();
        lj_kick_to(sb, lj_scratch & 0x3fffffff, &off);
    }
    while (lj_cap_run && ml_rec_request)
    {
        if (f >= lj_encoded_next + lj_nring)
        {
            /* Ring full: keep the frame cadence by capturing into a scratch slot (frame dropped). Waiting
             * and re-arming later lands at a random phase and costs up to two frame times (v4: 13 fps). */
            lj_stats[4]++;
            uint32_t off = 0;
            lj_kick_guard();
            lj_kick_to(sb, lj_scratch & 0x3fffffff, &off);
            continue;
        }
        /* No kick/encode mutex: ltkbench C ran 20/20 kicks during encodes (2026-12-05). */
        int r = f % lj_nring;
        uint32_t base = lj_ring[r] & 0x3fffffff;
        lj_kick_guard();
        uint32_t ts = get_us_clock(), off = 0;
        int ok = lj_kick_to(sb, base, &off);
        lj_ok[r] = ok;
        lj_tick[r] = ts;
        if (!ok)
            lj_stats[5]++;
        lj_stats[0]++;
        f++;
        lj_captured = f;
        give_semaphore(lj_cap_sem);
    }
    /* lj_kick_to stops the capture DMA after each frame. */
    lj_cap_alive = 0;
}

static int lj_write_run(struct output *out, uint32_t t, int n, uint32_t first_tick, int *written_frames)
{
    if (!out->ok)
        return 0;
    int k = 1;
    uint32_t bytes = lj_q[t % LJ_QMAX].end - lj_q[t % LJ_QMAX].hdr;
    while (k < n && lj_q[(t + k) % LJ_QMAX].hdr == lj_q[(t + k - 1) % LJ_QMAX].end &&
           bytes + (lj_q[(t + k) % LJ_QMAX].end - lj_q[(t + k) % LJ_QMAX].hdr) <= 16 * 1024 * 1024)
    {
        bytes += lj_q[(t + k) % LJ_QMAX].end - lj_q[(t + k) % LJ_QMAX].hdr;
        k++;
    }
    if (out->written + bytes > FILE_LIMIT)
    {
        close_chunk(out);
        out->chunk++;
        if (out->chunk > 99 || !open_chunk(out))
        {
            out->ok = 0;
            return 0;
        }
    }
    for (int j = 0; j < k; j++)
    {
        uint32_t i = (t + j) % LJ_QMAX;
        mlv_vidf_hdr_t *vidf = (mlv_vidf_hdr_t *)(lj_q[i].hdr | 0x40000000);
        memset(vidf, 0, sizeof(*vidf));
        set_type(vidf, "VIDF");
        vidf->blockSize = lj_q[i].end - lj_q[i].hdr;
        vidf->frameSpace = lj_q[i].addr - lj_q[i].hdr - sizeof(*vidf);
        int32_t offset = (int32_t)(lj_q[i].tick - first_tick);
        vidf->timestamp = offset > 0 ? (uint32_t)offset : 0;
        vidf->frameNumber = lj_q[i].frame;
        vidf->cropPosX = vidf->panPosX = out_x;
        vidf->cropPosY = vidf->panPosY = out_y;
#ifdef USB_LJ_MIRROR
        usbplus_lj_v1(2, vidf, vidf->blockSize, vidf->frameSpace);
#endif
    }
    uint64_t started = get_us_clock();
    lj_writing = 1;
    /* One write from the uncached alias: VIDF (CPU) + LJ92 (DMA) are both visible. */
    int wrote = FIO_WriteFile(out->file, (void *)(lj_q[t % LJ_QMAX].hdr | 0x40000000), bytes);
    lj_writing = 0;
    uint32_t elapsed = (uint32_t)(get_us_clock() - started);
    if (wrote != (int)bytes)
    {
        /* Count only frames that finished inside the bytes that landed. The
         * rest of this batch is a torn VIDF. A NULL block covers it so the
         * MLV walker skips it, and the clip stops. */
        uint32_t landed = wrote > 0 ? (uint32_t)wrote : 0, whole_bytes = 0;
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
        uint32_t torn = landed - whole_bytes;
        if (torn)
        {
            int64_t offset = (int64_t)out->written;
            int64_t seek_result = FIO_SeekSkipFile(out->file, offset, SEEK_SET);
            uint32_t cover = lj_torn_block_size(torn, offset, seek_result);
            if (cover)
            {
                mlv_hdr_t nul = {0};
                _Static_assert(sizeof(nul) == LJ_NULL_HEADER_BYTES, "MLV NULL header size");
                set_type(&nul, "NULL");
                nul.blockSize = cover;
                int header_written = FIO_WriteFile(out->file, &nul, sizeof(nul));
                /* Seek leaves the existing bytes beyond the header in place. */
                out->written += lj_torn_written(cover, header_written);
            }
        }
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

/* v16: writer accounting. idle_q = time frames were queued but no card write was in progress. */
static uint32_t lj_sess_ms, lj_wr_idle_q_us, lj_wr_last_end, lj_wr_calls;
/* v19: camera audio through Canon's music ADC path (./SoundDevice/AudioMusic.c). audprb (HW 2026-12-05):
 * FE27493C(1) music mode, FE274232 start at 48000 Hz / 16 bit / mono, callback (r0, obj) every 0.5 s with
 * 48000 bytes at obj+D4 {adr1, size1, adr2, size2}, FE27412A stop. Channel 2 is untested.
 * v21: the callback appends to a contiguous byte ring; the card writer emits one AUDF block per >= 4 s of
 * audio (v19/v20 wrote one 48 KB block per 0.5 s; each small card write cost ~28 ms and the take lost frames).
 * Sync: the first sample's time is estimated as min over callbacks of (callback time - bytes so far / byte
 * rate); samples before the first video frame are dropped, a late start is led in with silence. */
#define LJ_AUD_RATE 48000
#define LJ_AUD_CH 1
#define LJ_AUD_BPS (LJ_AUD_RATE * LJ_AUD_CH * 2)
#define LJ_AUD_BUF 0x000C0000u             /* 768 KB region: 64 B header room + byte ring (~8 s) */
#define LJ_AUD_CAP (LJ_AUD_BUF - 64u)
#define LJ_AUD_BATCH (LJ_AUD_BPS * 4)       /* write audio in >= 4 s blocks */
static uint32_t lj_aud_base, lj_aud_param[9];
static volatile uint32_t lj_aud_wpos, lj_aud_rpos, lj_aud_drop, lj_aud_stop_seen, lj_aud_on, lj_aud_cbs;
static volatile uint64_t lj_aud_bytes_in;
static volatile uint64_t lj_aud_t0;
static volatile int lj_aud_t0_valid;
static uint32_t lj_aud_settle_ms;
static uint32_t lj_warmup_blocks, lj_warmup_max_ms;
static int out_audio_ch_dead;
/* v25: card write timeline: first LJ_WL_N writes plus up to LJ_WL_N slow ones (>= 250 ms). Entry:
 * ms since session start, kB into the file before the write, kB written, duration ms. */
#define LJ_WL_N 40
static uint32_t lj_wl[2][LJ_WL_N][4], lj_wl_n[2];
/* v38: two tasks that wake every 10 ms, one just above the writer (0x1b) and one just below it (0x1d). If the lower
 * one keeps its pace during a slow write, the CPU was free and the write waited for the card or for a Canon lock;
 * if it stops, some task held the CPU. Per slow write: longest gap in ms of each. They end with the take. */
static volatile int lj_hb_run, lj_hb_alive[2];
static volatile uint32_t lj_hb_last[2], lj_hb_max[2];
static uint32_t lj_wl_hb[LJ_WL_N][2];
static void lj_hb_task(void *arg)
{
    int i = (int)arg;
    lj_hb_last[i] = get_ms_clock();
    while (lj_hb_run)
    {
        msleep(10);
        uint32_t now = get_ms_clock(), gap = now - lj_hb_last[i];
        if (gap > lj_hb_max[i]) lj_hb_max[i] = gap;
        lj_hb_last[i] = now;
    }
    lj_hb_alive[i] = 0;
}
static void lj_hb_start(void)
{
    if (lj_hb_alive[0] || lj_hb_alive[1]) return;      /* a task of the previous take has not ended */
    lj_hb_run = lj_hb_alive[0] = lj_hb_alive[1] = 1;
    lj_hb_last[0] = lj_hb_last[1] = get_ms_clock();
    task_create("raw_hb_hi", 0x1b, 0x800, lj_hb_task, (void *)0);
    task_create("raw_hb_lo", 0x1d, 0x800, lj_hb_task, (void *)1);
}
static void lj_hb_stop(void)
{
    lj_hb_run = 0;
    for (int w = 0; w < 100 && (lj_hb_alive[0] || lj_hb_alive[1]); w++)
        msleep(10);
}
static inline void lj_hb_mark(void) { lj_hb_max[0] = lj_hb_max[1] = 0; }
static void lj_wlog(uint32_t t0_us, uint64_t off, uint32_t bytes, int aud)
{
    uint32_t now = (uint32_t)get_us_clock(), dur = now - t0_us;
    int k = (dur >= 250000 && lj_wl_n[1] < LJ_WL_N) ? 1 : (lj_wl_n[0] < LJ_WL_N) ? 0 : -1;  /* v37: every slow write */
    if (k < 0) return;
    if (k == 1)
        for (int i = 0; i < 2; i++)
            lj_wl_hb[lj_wl_n[1]][i] = MAX(lj_hb_max[i], get_ms_clock() - lj_hb_last[i]);
    uint32_t *e = lj_wl[k][lj_wl_n[k]++];
    e[0] = get_ms_clock() - lj_sess_ms; e[1] = (uint32_t)(off >> 10); e[2] = aud ? (uint32_t)-(int)(bytes >> 10) : bytes >> 10; e[3] = dur / 1000;
}
static uint32_t lj_aud_skip_left, lj_aud_frames, lj_aud_started_write, lj_aud_err, lj_aud_bytes_out;
static int32_t lj_aud_offset_us;
static uint8_t lj_aud_zero[sizeof(mlv_audf_hdr_t) + LJ_AUD_BPS / 2] __attribute__((aligned(32)));

static inline uint8_t *lj_aud_ptr(uint32_t count)
{
    return (uint8_t *)((lj_aud_base + 64u + count % LJ_AUD_CAP) | 0x40000000);
}
static void lj_aud_put(uint32_t src, uint32_t n)
{
    while (n)
    {
        uint32_t room = LJ_AUD_CAP - lj_aud_wpos % LJ_AUD_CAP, k = MIN(n, room);
        memcpy(lj_aud_ptr(lj_aud_wpos), (void *)(src | 0x40000000), k);
        lj_aud_wpos += k;
        src += k;
        n -= k;
    }
}
static volatile uint32_t lj_aud_take, lj_aud_idle_cbs, lj_aud_boot_starts;
static void lj_aud_rec_cb(uint32_t r0, uint32_t obj)
{
    if (!lj_aud_take) { lj_aud_idle_cbs++; return; }
    uint64_t now = get_us_clock();
    uint32_t ad1 = LJ_W(obj + 0xd4), sz1 = LJ_W(obj + 0xd8), ad2 = LJ_W(obj + 0xdc), sz2 = LJ_W(obj + 0xe0);
    if (sz1 > 0x100000) sz1 = 0;
    if (sz2 > 0x100000) sz2 = 0;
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
    if (lj_aud_wpos - lj_aud_rpos + n > LJ_AUD_CAP - 64) { lj_aud_drop++; return; }
    if (sz1) lj_aud_put(ad1, sz1);
    if (sz2) lj_aud_put(ad2, sz2);
}
static void lj_aud_stop_cb(uint32_t r0, uint32_t r1) { lj_aud_stop_seen++; }

/* v27: Canon's stream stop (FE27412A) leaves the music ADC unable to deliver data again until a restart
 * (audprb2 fresh boot: 1st start 2 callbacks, starts 2-5 none; restoring mode word A5A8 and the rec object
 * words does not help, audfix). So the stream is started once per boot and kept running; takes only switch
 * the callback between recording into the ring and ignoring the data. */
static int lj_aud_start(void)
{
    lj_aud_take = 0;
    lj_aud_wpos = lj_aud_rpos = lj_aud_drop = lj_aud_stop_seen = lj_aud_cbs = 0;
    lj_aud_bytes_in = 0; lj_aud_t0 = 0; lj_aud_t0_valid = 0;
    lj_aud_skip_left = lj_aud_frames = lj_aud_started_write = lj_aud_err = lj_aud_bytes_out = 0;
    lj_aud_offset_us = 0; lj_aud_settle_ms = 0; out_audio_ch_dead = 0;
    if (!raw_sound) { lj_aud_err |= 0x20; return 0; }
    if (!lj_aud_base) { lj_aud_err |= 0x10; return 0; }
    if (lj_aud_on)
    {
        lj_aud_take = 1;    /* stream already running from an earlier take: reuse it */
        return 1;
    }
    int (*music_mode)(int) = (void *)0xfe27493d;
    int (*stream_start)(uint32_t *) = (void *)0xfe274233;
    if (music_mode(1) || LJ_W(0xa5a4 + 0x1c) != 1) { lj_aud_err |= 4; return 0; }
    memset(lj_aud_param, 0, sizeof(lj_aud_param));
    lj_aud_param[3] = LJ_AUD_RATE; lj_aud_param[4] = 16; lj_aud_param[5] = LJ_AUD_CH;
    lj_aud_param[6] = (uint32_t)lj_aud_rec_cb; lj_aud_param[7] = (uint32_t)lj_aud_stop_cb;
    lj_aud_take = 1;
    if (stream_start(lj_aud_param)) { lj_aud_take = 0; lj_aud_err |= 8; return 0; }
    lj_aud_on = 1;
    lj_aud_boot_starts++;
    return 1;
}

static void lj_aud_stop(void)
{
    /* v27: end of take only; the stream keeps running (see lj_aud_start). */
    lj_aud_take = 0;
}

static int lj_aud_emit(struct output *out, mlv_audf_hdr_t *h, uint32_t data, uint64_t *total_written)
{
    uint32_t bytes = sizeof(*h) + data;
    if (out->written + bytes > FILE_LIMIT)
    {
        uint64_t before = out->written;
        close_chunk(out);
        out->chunk++;
        if (out->chunk > 99 || !open_chunk(out)) { out->ok = 0; return 0; }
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
    usbplus_lj_v1(3, h, bytes, 0);
#endif
    int wr = FIO_WriteFile(out->file, h, bytes);
    lj_wlog(tw, out->written, bytes, 1);   /* negative kB = audio */
    if (wr != (int)bytes)
    {
        lj_aud_err |= 2;
        mlv_stop_flags = 8;
        out->ok = 0;
        return 0;
    }
    out->written += bytes;
    write_bytes += bytes;
    lj_aud_bytes_out += data;
    lj_aud_frames++;
    return 1;
}

/* Write queued audio. The first block waits for 4 callbacks (2 s) so the start-time estimate has settled.
 * Later blocks wait for LJ_AUD_BATCH bytes, unless final. Returns 0 on a card write error. */
static int lj_aud_write(struct output *out, uint32_t first_tick, int final, uint64_t *total_written)
{
    if (!out->ok || !lj_aud_base || !out_audio_ch || out_audio_ch_dead)
        return 1;
    if (!lj_aud_started_write)
    {
        if (!lj_aud_t0_valid || !first_tick)
            return 1;
        if (!final && lj_aud_cbs < 4)
            return 1;
        int32_t d = (int32_t)(first_tick - (uint32_t)lj_aud_t0);
        lj_aud_offset_us = d;
        if (d < 0)
        {
            /* audio starts after frame 0: lead in with silence (up to 0.5 s) */
            lj_aud_err |= 1;
            uint32_t pad = (uint32_t)((uint64_t)(-d) * LJ_AUD_BPS / 1000000u) & ~3u;
            if (pad > LJ_AUD_BPS / 2) pad = LJ_AUD_BPS / 2;
            memset(lj_aud_zero, 0, sizeof(lj_aud_zero));
            if (pad && !lj_aud_emit(out, (mlv_audf_hdr_t *)lj_aud_zero, pad, total_written))
                return 0;
            d = 0;
        }
        lj_aud_skip_left = (uint32_t)((uint64_t)d * LJ_AUD_BPS / 1000000u) & ~3u;
        lj_aud_started_write = 1;
    }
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
        if (!avail || (!final && avail < LJ_AUD_BATCH))
            return 1;
        uint32_t seg = MIN(avail, LJ_AUD_CAP - lj_aud_rpos % LJ_AUD_CAP) & ~3u;
        if (!seg)
            return 1;
        mlv_audf_hdr_t *h = (mlv_audf_hdr_t *)(lj_aud_ptr(lj_aud_rpos) - sizeof(mlv_audf_hdr_t));
        if (!lj_aud_emit(out, h, seg, total_written))
            return 0;
        lj_aud_rpos += seg;
    }
}

static void lj_save_log(const char *name, struct card_info *card, uint32_t saved, int failures)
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
        my_fprintf(log, "\n  session_ms=%d written_MB=%d.%d avg_frame_kB=%d data_MBps=%d.%d write_duty_pct=%d idle_with_queue_ms=%d write_calls=%d",
            (int)ms, (int)(mb10 / 10), (int)(mb10 % 10), saved ? (int)(write_bytes / 1024 / saved) : 0,
            ms ? (int)(write_bytes / 1048576 * 10000 / ms / 10) : 0, ms ? (int)(write_bytes / 1048576 * 10000 / ms % 10) : 0,
            ms ? (int)(write_us_total / 10 / ms) : 0, (int)(lj_wr_idle_q_us / 1000), (int)lj_wr_calls);
    }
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
    my_fprintf(log, "\n  v29 kick_delay n=%d max_us=%d skip=%d tight=%d start_wait=%d gap_min_us=%d gap_ms 0..20,21+:",
        (int)lj_kd_n, (int)lj_kd_max, (int)lj_kd_skip, (int)lj_kd_tight, (int)lj_kwait, (int)lj_gap_min);
    for (int i = 0; i < 22; i++) my_fprintf(log, " %d", (int)lj_gap_hist[i]);
    /* v40: bytes per saved frame x 25 (decimal MB); session_ms includes setup and warm-up */
    uint32_t need10 = saved ? (uint32_t)(write_bytes / saved * 25 / 100000) : 0;
    my_fprintf(log, "\n  Huffman=%s error=%d", lj_huffman ? "Navy" : "Canon", lj_huff_error);
    my_fprintf(log, "\n  v40 bits=%d need_MBps=%d.%d alloc_wait_ms=%d max=%d stall_us=50000 uptime_ms=%d slow writes hb_hi,hb_lo max gap ms:", (int)lj_bits, (int)(need10 / 10), (int)(need10 % 10),
        (int)(lj_alloc_wait_us / 1000), (int)(lj_alloc_wait_max_us / 1000), (int)lj_sess_ms);
    for (uint32_t i = 0; i < lj_wl_n[1]; i++) my_fprintf(log, " %d,%d", (int)lj_wl_hb[i][0], (int)lj_wl_hb[i][1]);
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
    FIO_CloseFile(log);
}

static void record_lj_session(void)
{
    if (lj_engine_dead)
    {
        NotifyBox(5000, "RAW lossless: restart camera");
        return;
    }

    mlv_stop_flags = 0;
    write_bytes = write_us_total = 0;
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
    lj_kd_n = lj_kd_max = lj_kd_skip = lj_kd_tight = lj_kwait = lj_kd_cur = lj_gap_n = lj_torn = lj_resync_at = lj_resync_n = lj_sel_bad = lj_sel_bad_val = 0; lj_gap_min = 0xffffffff;
    memset(lj_gap_hist, 0, sizeof(lj_gap_hist)); memset(lj_ke_hist, 0, sizeof(lj_ke_hist));
    memset(lj_fph, 0, sizeof(lj_fph)); memset(lj_okph, 0, sizeof(lj_okph));
    lj_last_rise = 0;
    lj_in_job = lj_writing = 0;
    lj_enc_us_max = lj_enc_us_total = 0;
    lj_unpack_us_total = lj_unpack_us_max = 0;
    lj_cbr_us_total = lj_cbr_us_max = 0;
    lj_stop_us_total = lj_stop_us_max = 0;
    lj_last_unpack_us = lj_last_cbr_us = lj_last_stop_us = 0;
    lj_qhead = lj_qtail = lj_q_max = 0;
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
    if (!lj_sem_ok(lj_space_sem))
    {
        struct semaphore *s = create_named_semaphore("raw_ljsp", 0);
        lj_space_sem = lj_sem_ok(s) ? s : 0;
    }
    if (!lj_sem_ok(lj_sem) || !lj_sem_ok(lj_cap_sem) || !lj_sem_ok(lj_kick_mx) ||
        LJ_W(0xa050 + 4) != 0)
    {
        snprintf(status, sizeof(status), "Lossless: encoder busy, restart camera");
        NotifyBox(4000, "RAW: %s", status);
        return;
    }

    /* Latch the preset once. Menu redraws and LV readiness checks must
     * never change the encoder while a clip is in progress. */
    lj_active_window = lj_window_for(*lj_area_ptr);
    out_width = lj_active_window->width;
    out_height = lj_active_window->height;
    out_x = lj_active_window->x;
    out_y = lj_active_window->y;
    int format = raw_lossless;
    lj_bits = lj_depth(format);
    lj_huffman = lj_navy_table(format);
    lj_huff_error = 0;
    out_bpp = 14;
    out_black = 2048 >> (14 - lj_bits);
    out_white = (1u << lj_bits) - 1;
    out_cfa = FHD_CFA_RGGB;
    out_rawc_y = 3;
    out_lj92 = 1;
    fps_nom = 25000;                /* Canon 1080p25; need sustained ≥24.976 */
    session_guid = ((uint64_t)get_us_clock() << 32) ^ get_ms_clock();

    /* MENU clears save_raw — re-enable only after geom is stuck, before SRM. */
    if (!lj_prime_canon())
    {
        int preview = lj_wait_live_preview(50);
        snprintf(status, sizeof(status), preview
                 ? "Lossless: kick failed — Record again"
                 : "Lossless: need live preview (exit ISO/Q)");
        NotifyBox(5000, "RAW: %s", status);
        /* leave save_raw on; do not disarm */
        out_lj92 = 0; out_audio_ch = 0;
        return;
    }

    struct card_info *card = raw_card();
    struct output out = {0};
    make_file_name(card, out.base, sizeof(out.base));
    out_audio_ch = raw_sound ? LJ_AUD_CH : 0; /* v19/v22 menu: WAVI header; AUDF blocks follow if audio starts */
    int file_ok = open_chunk(&out);
    uint64_t free_bytes = card_free_bytes(card);
    uint64_t total_written = 0;

    srm_grab(SRM_MAX_GRANTS);
    if (!file_ok || !srm_usable(0))
    {
        snprintf(status, sizeof(status), "Lossless: %s", file_ok ? "no SRM memory" : "file error");
        NotifyBox(4000, "RAW: %s", status);
        close_chunk(&out);
#ifdef USB_LJ_MIRROR
        usbplus_lj_v1(5, NULL, 0, 0);
#endif
        srm_release_all();
        out_lj92 = 0; out_audio_ch = 0;
        return;
    }
    uint32_t b0 = (srm_slot[0][0] + 0xfff) & ~0xfffu, b0end = (srm_slot[0][0] + SRM_GRANT_BYTES) & ~0xfffu;
    lj_param_mem = b0;
    /* QEMU ch12 for 2288x1286: 80 rows of 858 B = 0x10C20. 0x10000 overlaps the ring. */
    uint32_t thumb_bytes = 0x11000;
    lj_thumb = b0 + 0x1000;
    uint32_t ring0 = (lj_thumb + thumb_bytes + 0xfffu) & ~0xfffu;
    lj_nring = LJ_RING_MAX;
    if (ring0 + (lj_nring + 1) * LJ_RSLOT >= b0end)
    {
        snprintf(status, sizeof(status), "Lossless: no room for thumb+ring");
        NotifyBox(4000, "RAW: %s", status);
        close_chunk(&out);
#ifdef USB_LJ_MIRROR
        usbplus_lj_v1(5, NULL, 0, 0);
#endif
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
        lj_area_start[lj_nareas] = (srm_slot[g][0] + 0xfff) & ~0xfffu;
        lj_area_end[lj_nareas++] = (srm_slot[g][0] + SRM_GRANT_BYTES) & ~0xfffu;
    }
    /* v19: audio slots (768 KB) from the end of the first output area (~17 MB; the 16 MB warm-up still fits). */
    lj_aud_base = 0;
    if (lj_area_end[0] - lj_area_start[0] > 0x01000000u + LJ_AUD_BUF)
    {
        lj_area_end[0] -= LJ_AUD_BUF;
        lj_aud_base = lj_area_end[0];
    }
    lj_alloc_area = 0;
    lj_alloc_pos = lj_area_start[0];
    lj_prime_ring();
    /* v40: tell the rest of ML a take is running (menu autosave, overlays). Only after srm_grab, which
     * needs RECORDING_STATE == 0; raw4k_task clears it after the session. */
    set_recording_custom(CUSTOM_RECORDING_RAW);
    /* v20: start audio before the warm-up write: Canon's ADC delivered its first sample 62 ms after the first
     * video frame when started just before capture (v19). Samples before frame 0 are dropped by the writer. */
    lj_aud_start();
    /* v23: with audio on, every take had a ~2 s card stall in the first seconds (warm-up 1.9-2.2 s or a
     * 2.1-2.6 s write); without audio warm-up was 0.2 s. Let the audio stream settle (2 callbacks, <= 1.5 s)
     * before the card is touched. */
    {
        uint32_t t = get_ms_clock();
        while (lj_aud_on && lj_aud_cbs < 2 && get_ms_clock() - t < 1500)
            msleep(20);
        lj_aud_settle_ms = get_ms_clock() - t;
        if (lj_aud_on && lj_aud_cbs == 0)
        {
            /* v27: the running stream stopped delivering (e.g. Live View interrupted). A new start would
             * not deliver either (v25/v26, audprb2), so this take records video only. */
            lj_aud_err |= 0x40;
            lj_aud_take = 0;
            out_audio_ch_dead = 1;
        }
    }
    /* Card warm-up: NULL blocks right after the
     * headers, before capture starts. MLV readers skip NULL blocks. Uses the empty output area.
     * v28: most early card stalls (0.6-2.6 s of slow writes) came within the first ~16-60 MB of a file
     * (v16-v18 warm-up, v21, v22, v27 take 1). Write at least 4 x 16 MB, and keep going while a block
     * takes > 300 ms, up to 12 blocks or 5 s. */
    lj_hb_start();
    {
        uint32_t wsize = 16 * 1024 * 1024;
        if (lj_area_end[0] - lj_area_start[0] >= wsize)
        {
            mlv_hdr_t *nb = (mlv_hdr_t *)lj_area_start[0];
            memset(nb, 0, sizeof(*nb));
            memcpy(nb->blockType, "NULL", 4);
            nb->blockSize = wsize;
            uint64_t t0 = get_us_clock();
            for (int b = 0; b < 12; b++)
            {
                uint64_t tw = get_us_clock();
                uint64_t woff = out.written;
                lj_hb_mark();
                int wr = FIO_WriteFile(out.file, nb, wsize);
                lj_wlog((uint32_t)tw, woff, wsize, 0);
                if (wr != (int)wsize)
                    break;
                out.written += wsize;
                uint32_t ms = (uint32_t)(get_us_clock() - tw) / 1000;
                lj_warmup_blocks = b + 1;
                lj_warmup_max_ms = MAX(lj_warmup_max_ms, ms);
                if ((b >= 3 && ms <= 300) || get_us_clock() - t0 > 5000000)
                    break;
            }
            lj_warmup_us = (uint32_t)(get_us_clock() - t0);
        }
    }

    lj_enc_run = lj_cap_run = 1;
    task_create("raw_lj_enc", 0x19, 0x1000, lj_encoder_task, 0);
    task_create("raw_lj_cap", 0x17, 0x1000, lj_capture_task, 0);
    uint32_t osd_start_ms = get_ms_clock(), osd_last_ms = 0;
    NotifyBox(2000, "RAW REC %dx%d", (int)out_width, (int)out_height);

    if (raw4k_write_live_ptr && !raw4k_write_live)
        set_config_var_ptr(raw4k_write_live_ptr, 1);

    uint32_t saved = 0, first_tick = 0;
    int failures = 0, have_first = 0;
    for (;;)
    {
        int recording = raw4k_enabled && ml_rec_request && lv && movie_is_fhd25() && !RECORDING_H264;
        if (!recording && lj_cap_run)
        {
            lj_cap_run = 0;
            for (int wait = 0; wait < 100 && lj_cap_alive; wait++)
                msleep(10);
            lj_enc_run = 0;
            lj_aud_stop();
        }
        if (srm_held && srm_pending() && lj_cap_run)
        {
            srm_pending_seen++;
            ml_rec_request = 0;
        }
        /* Write during the take, including while an encode is in flight. */
        uint32_t qdepth = lj_qhead - lj_qtail;
        if (qdepth && lj_wr_last_end)
            lj_wr_idle_q_us += get_us_clock() - lj_wr_last_end;
        lj_wr_last_end = 0;
        /* v16: drain the whole queue before sleeping (was 2 runs, then msleep 5 even with frames queued). */
        for (int batch = 0; qdepth && batch < 64 && lj_qhead != lj_qtail; batch++)
        {
            uint32_t t = lj_qtail, i = t % LJ_QMAX;
            if (!have_first)
            {
                first_tick = lj_q[i].tick;
                have_first = 1;
            }
            int n = (int)MIN(lj_qhead - lj_qtail, LJ_RUN_MAX), k = 0;
            uint64_t before = out.written;
            int chunk = out.chunk;
            int wrote_ok = 0;
            if (free_bytes > RESERVE_BYTES + total_written + out.written + 16 * 1024 * 1024)
            {
                uint32_t tw = (uint32_t)get_us_clock();
                lj_hb_mark();
                wrote_ok = lj_write_run(&out, t, n, first_tick, &k);
                lj_wlog(tw, before, (uint32_t)(out.written - before), 0);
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
            lj_qtail = t + k;
            if (lj_space_sem) give_semaphore(lj_space_sem);
            lj_wr_calls++;
            lj_wr_last_end = get_us_clock();
            if ((int)(get_ms_clock() - osd_last_ms) >= 500)
                break;              /* v18: keep the status OSD updating while the card is busy */
        }
        if (have_first && out.ok)
            lj_aud_write(&out, first_tick, !lj_cap_run, &total_written);
        if ((int)(get_ms_clock() - osd_last_ms) >= 500)
        {
            osd_last_ms = get_ms_clock();
            int seconds = (int)(osd_last_ms - osd_start_ms) / 1000;
            int lost = (int)(lj_stats[3] + lj_stats[4] + lj_stats[5]);
            bmp_printf(FONT(FONT_MED, COLOR_WHITE, recording ? COLOR_RED : COLOR_BLACK), 40, 40,
                       "%s LJ %dx%d %02d:%02d  %d enc  %d sav  %d lost  %d q  %d MB/s ",
                       recording ? "RAW REC" : "SAVING ", (int)out_width, (int)out_height,
                       seconds / 60, seconds % 60, (int)lj_stats[1], (int)saved, lost,
                       (int)(lj_qhead - lj_qtail), (int)(write_kbps() / 1000));
        }
        snprintf(status, sizeof(status), "Lossless %s: %d enc, %d saved, %d lost, %d retries",
                 card->type, (int)lj_stats[1], (int)saved,
                 (int)(lj_stats[3] + lj_stats[4] + lj_stats[5]), (int)lj_stats[2]);
        if (!lj_cap_run && !lj_cap_alive && !lj_enc_alive && lj_qhead == lj_qtail)
            break;
        msleep(5);
    }
    lj_aud_stop();                  /* idempotent; also covers early loop exits */
    lj_hb_stop();
    if (have_first && out.ok)
        lj_aud_write(&out, first_tick, 1, &total_written);
    {
        int count = out.chunk + (out.frames > 0 ? 1 : 0);
        close_chunk(&out);
        if (count > 0 && !patch_file_counts(&out, count))
            NotifyBox(4000, "RAW: clip count not written to every piece");
    }
#ifdef USB_LJ_MIRROR
    usbplus_lj_v1(!lj_huff_error && saved && out.ok && !failures && !mlv_stop_flags && (!out_audio_ch || !lj_aud_err) ? 4 : 5,
                  NULL, 0, 0);
#endif
    lj_save_log(file_ok ? out.base : "(no file)", card, saved, failures);
    /* v33: keep LTKIDS armed between takes. lj_disarm's lv_set_raw_wp(2) after take 1 put Canon in the
     * 2304x1290 layout for takes 2+, while ch8 kept the 2248 size (row shear). */
    lj_disable_save_raw();
    LJ_W(LJ_EDMAC) = 0;
    srm_release_all();
    out_lj92 = 0; out_audio_ch = 0;
    redraw();
    if (saved)
    {
        const char *base = out.base;
        for (const char *c = out.base; *c; c++)
            if (*c == '/')
                base = c + 1;
        snprintf(last_file, sizeof(last_file), "%s%s", base, out.chunk ? " +" : "");
    }
    snprintf(status, sizeof(status), "Lossless: %d saved of %d, %d lost, %d retries, %d kB/s",
             (int)saved, (int)lj_stats[0], (int)(lj_stats[3] + lj_stats[4] + lj_stats[5]),
             (int)lj_stats[2], (int)write_kbps());
    if (lj_huff_error)
        snprintf(status, sizeof(status), "Navy error %d: %s", lj_huff_error,
                 lj_engine_dead ? "restart camera" : "select Canon lossless");
    NotifyBox(5000, "RAW: %s", status);
}
