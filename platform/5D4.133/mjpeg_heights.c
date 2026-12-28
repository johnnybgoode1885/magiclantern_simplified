#include "../../src/rom_guard_5d4.h"
/** \file
 * 4K MJPEG heights for Canon's own movie recorder, 5D4 1.3.3 (RAM only), and the shared DryosDebugMsg hook.
 *
 * What Canon does (ROM1 1.3.3, sha256 f8c99dda...e159; file offset = address - FE000000):
 *  - StartUp FE3B46C4 (from mvrRecStart, once per record start) stores W/H 4096/2160 at ENCDRWRAP ctx +0xF1C/+0xF20
 *    (FE3B4822/FE3B4794) and logs "Done encdrwrapStartUpMJpegSingleEncoder" (FE3B48BA, lr FE3B48BF).
 *  - Per frame, FE3B55FE logs "ENCDRWRAP_StartEncode" (FE3B5618, lr FE3B561D, r5 = the 68-byte request), copies the
 *    request to ring ctx+0x3FC+(ctx[+0xEC0]%10)*0x128 (FE3B5642), and FE3B5434 hands ring word 0 (the input address,
 *    FE3B5478) and W/H (FE3B5468) to the JPEG job builder FE5C7E92, then logs "MJpegSingle StartEncode" (FE3B5498,
 *    lr FE3B549D). The completion FE3B2C1A logs "MJpegSingleEncCompCBR" (FE3B2C54, lr FE3B2C59) before it hands the
 *    ring entry of ctx[+0xEC8]%10 back to the producer.
 *  - The MOV writer keeps W/H at MOVW ctx ([0xEEF4]) +0x1CC/+0x1D0 and copies them to moov-info [ctx+0xA4]
 *    +0x14/+0x18 (FE3891B0/B4); only tkhd (FE64D5BA) and stsd (FE64DAC0, FE64CFC8) read them.
 * What this does, only for a 4K MJPEG take with a height other than 2160 chosen:
 *  S   at the StartUp log: height word +0xF20 = H (checked: MJPEG, 4K size index, a known rate, 4096x2160, no frame
 *      yet, both input slots valid). Any failed check leaves the take at Canon's 4096x2160.
 *  E1  each frame: request word 0, when it is one of the two input slots (+0xFC0/+0xFC4), moves down by the first
 *      row x 8192 bytes, so the JPEG job reads the middle rows; moov-info and MOVW height = H while they hold 2160
 *      (also catches a new file after a 4 GB split).
 *  E2  same frame, after the job is built: request and ring entry get Canon's address back.
 *  E3  completion: a ring entry still moved (E2 missed) goes back before the producer sees it.
 * Hardware: 4096x1712 centred, 25p, two takes, header right, 0 asserts (2026-12-27, centre kit). Other heights and
 * rates: replay and static only until the camera test.
 * Width (one width x height table, 2026-12-27): a width below 4096 is cut by Canon's two JPEG cores themselves.
 *  W   at the StartUp log, after the checks above and the width checks (ROM words of both senders and the context
 *      switch, MPU privileged write and Canon's two words at the TCM copy routine 0x80007C24, no task paused between
 *      those two words): the copy shim (mjpeg_size_shim.S) goes in at 0x80007C24 with this take's width, first column
 *      and height. Each "[JPW] Core1/Core2 GO" descriptor of the take (pitch 4096, width 4096, height = the take's,
 *      X = Y = 0, Canon's two table words) gets read and output width W and X = first column. HW (probe kit, run
 *      uhd2): 3840x2160 25p, every frame through both cores. The MOV header gets W x H at E1 like the height.
 *  R   the shim goes out when the encoder has finished the take's last frame (ENCDRWRAP +0xEC0 == +0xEC8 on two
 *      100 ms polls after PROP_MVR_REC_START 0, at most 10 s), and at any take start that is not to be changed.
 *      Its block stays in the core: a copy paused inside it resumes there, or at 0x80007C2C, which never changes.
 * The hook is in only while a size other than 4096x2160 is chosen and the movie size is 4K; it is never changed
 * during a take. If 0xC14 is already hooked (a USB probe kit), nothing is installed and takes stay stock.
 */
#ifdef MJH_SIM
#include "mjh_sim_env.h"
#else
#include "dryos.h"
#include "property.h"
#include "propvalues.h"
#include "config.h"
#include "arm-mcr.h"
#include "mjpeg_heights.h"
/* fixed addresses through an opaque pointer (GCC's array-bounds check rejects small constant addresses) */
static inline volatile uint32_t *mjh_word(uint32_t a) { uintptr_t p = a; asm("" : "+r"(p)); return (volatile uint32_t *)p; }
#define MEMW(a) (*mjh_word((uint32_t)(a)))
#define ROMW(a) MEMW(a)
#endif

/* ---------------------------------------------------------------- shared DryosDebugMsg hook ---------------- */

#define DM_ADDR      0xc14u
/* Original words at the source of the ATCM boot copy. */
#define DM_HEAD0 ROMW(0xfef2aca8u)
#define DM_HEAD1 ROMW(0xfef2acacu)
#define DM_HEAD2 ROMW(0xfef2acb0u)
#define DM_LIT       0xdd8u
#define DM_STUB0     0xC004F8DFu      /* ldr.w r12,[pc,#4] */
#define DM_STUB1     0xBF004760u      /* bx r12; nop */
#define DM_SLOTS     4

static int ram_ok(uint32_t a) { return !(a & 3) && a >= 0x1000 && a < 0x80000000u; }

static dm5d4_filter volatile dm_filters[DM_SLOTS];
static volatile int dm_on;
uint32_t dm5d4_lit;                   /* Canon's literal at 0xDD8, replayed by the shim */

/* Called from dm5d4_shim inside DryosDebugMsg, in the caller's task. */
void __attribute__((used)) dm5d4_dispatch(uint32_t lr, uint32_t fmt, uint32_t r5)
{
    for (int i = 0; i < DM_SLOTS; i++) {
        dm5d4_filter f = dm_filters[i];
        if (f) f(lr, fmt, r5);
    }
}

#ifndef MJH_SIM
void dm5d4_shim(void);
/* 0xC14 becomes: ldr.w r12,[pc,#4]; bx r12; nop; .word dm5d4_shim|1. The shim calls the dispatcher with
 * (lr, format, r5), prepares the continuation frame and goes on at 0xC20. */
asm(
    ".syntax unified\n.text\n.thumb\n.align 2\n.global dm5d4_shim\n.thumb_func\n"
    "dm5d4_shim:\n"
    "    push    {r0-r3, r12, lr}\n"
    "    mov     r0, lr\n"
    "    mov     r1, r2\n"
    "    mov     r2, r5\n"
    "    ldr     r12, 1f\n"
    "    blx     r12\n"
    "    pop     {r0-r3, r12, lr}\n"
    "    push    {r0-r3}\n"
    "    push.w  {r4-r8, lr}\n"
    "    mov     r6, r1\n"
    "    ldr     r2, 3f\n"
    "    ldr     r2, [r2]\n"
    "    ldr     r1, [r2]\n"
    "    ldr.w   pc, 2f\n"
    ".align 2\n"
    "1:  .word   dm5d4_dispatch\n"
    "2:  .word   0x00000c21\n"
    "3:  .word   dm5d4_lit\n"
);
#define SHIM_ADDR ((uint32_t)(uintptr_t)&dm5d4_shim)
#define CACHE_SYNC() sync_caches()
#endif

static int dm_head_canon(void)
{
    return MEMW(DM_ADDR) == DM_HEAD0 && MEMW(DM_ADDR + 4) == DM_HEAD1 && MEMW(DM_ADDR + 8) == DM_HEAD2;
}
static int dm_head_ours(void)
{
    return MEMW(DM_ADDR) == DM_STUB0 && MEMW(DM_ADDR + 4) == DM_STUB1 && MEMW(DM_ADDR + 8) == SHIM_ADDR;
}

int dm5d4_installed(void) { return dm_on && dm_head_ours(); }

int dm5d4_add(dm5d4_filter filter)
{
    int r = -2;
    uint32_t old = cli();
    for (int i = 0; i < DM_SLOTS; i++)
        if (dm_filters[i] == filter) { r = 0; goto out; }
    if (!dm_on) {
        uint32_t lit = MEMW(DM_LIT);
        if (!dm_head_canon() || !ram_ok(lit)) { r = -1; goto out; }
        dm5d4_lit = lit;
    } else if (!dm_head_ours()) { r = -1; goto out; }
    for (int i = 0; i < DM_SLOTS; i++)
        if (!dm_filters[i]) { dm_filters[i] = filter; r = 0; break; }
    if (r == 0 && !dm_on) {
        MEMW(DM_ADDR + 8) = SHIM_ADDR;
        MEMW(DM_ADDR + 4) = DM_STUB1;
        MEMW(DM_ADDR)     = DM_STUB0;
        CACHE_SYNC();
        dm_on = 1;
    }
out:
    sei(old);
    return r;
}

void dm5d4_remove(dm5d4_filter filter)
{
    uint32_t old = cli();
    int left = 0;
    for (int i = 0; i < DM_SLOTS; i++) {
        if (dm_filters[i] == filter) dm_filters[i] = 0;
        left |= !!dm_filters[i];
    }
    if (dm_on && !left && dm_head_ours()) {
        MEMW(DM_ADDR)     = DM_HEAD0;
        MEMW(DM_ADDR + 4) = DM_HEAD1;
        MEMW(DM_ADDR + 8) = DM_HEAD2;
        CACHE_SYNC();
        dm_on = 0;
    }
    sei(old);
}

/* ---------------------------------------------------------------- MJPEG heights ----------------------------- */

#define S_LR   0xfe3b48bfu
#define S_FMT  0xfe3b4948u
#define E1_LR  0xfe3b561du
#define E1_FMT 0xfe3b5890u
#define E2_LR  0xfe3b549du
#define E2_FMT 0xfe3b584cu
#define E3_LR  0xfe3b2c59u
#define E3_FMT 0xfe3b2dc0u
#define CTXP   0xef28u
#define C_F08 0xf08u            /* size index, 3 = 4096x2160 */
#define C_F0C 0xf0cu            /* rate, fps x 100 */
#define C_F10 0xf10u            /* codec, 4 = MJPEG */
#define C_F1C 0xf1cu
#define C_F20 0xf20u
#define C_EC0 0xec0u
#define C_EC8 0xec8u
#define C_SLOT0 0xfc0u
#define C_SLOT1 0xfc4u
#define RING0   0x3fcu
#define RING_STRIDE 0x128u
#define ROW_BYTES 8192u
#define SLOT_ROWS 2752u                 /* 0x1580000 bytes per input slot */
#define MOVWP   0xeef4u
#define M_INFO  0xa4u
#define M_BRAND 0x1c8u
#define M_H     0x1d0u
#define M_CODEC 0x1dcu
#define I_W     0x14u
#define I_H     0x18u
#define FOURCC_MOV  0x20766f6du
#define FOURCC_JPEG 0x6765706au

/* refusal bits of a take start */
#define MJH_R_CTX     (1u << 0)
#define MJH_R_CODEC   (1u << 1)
#define MJH_R_SIZE    (1u << 2)
#define MJH_R_RATE    (1u << 3)
#define MJH_R_WH      (1u << 4)
#define MJH_R_FRAMES  (1u << 5)
#define MJH_R_SLOTS   (1u << 6)
#define MJH_R_HEIGHT  (1u << 7)
#define MJH_R_READBACK (1u << 8)
#define MJH_R_W_ROM    (1u << 9)          /* width: a ROM word of the two senders or the context switch differs */
#define MJH_R_W_MPU    (1u << 10)         /* width: the MPU gives no privileged write to 0x80007C24 */
#define MJH_R_W_TCM    (1u << 11)         /* width: 0x80007C24 holds neither Canon's two words nor our shim */
#define MJH_R_W_TASKS  (1u << 12)         /* width: a paused task sits between the two words, or the task list did not read */
#define MJH_R_W_INSTALL (1u << 13)        /* width: the words did not read back */

static const uint16_t heights[] = {2160, 2048, 1744, 1712};
#define N_HEIGHTS ((int)(sizeof(heights) / sizeof(heights[0])))
/* Widths: multiples of 16 up to 4096 (the JPEG cores' cut-out, OW3840 replay); 3840 HW-tested (probe kit). */
static const uint16_t widths[] = {4096, 3840};
#define N_WIDTHS ((int)(sizeof(widths) / sizeof(widths[0])))

/* ROM words the width relies on: the two senders' copies and their return addresses, the veneer to 0x80007C24,
 * DryOS's IRQ entry and voluntary switch that save a task's pc (the paused-task check). */
static const uint32_t rom_check_w[] = {
    0xfe43522c, 0xfe435230, 0xfe54b1b4, 0xfe54b1c4, 0xfe54b244, 0xfe54b254,
    0xfe5c7894, 0xfe5c7bdc, 0xfe5c7be0, 0xfe54b20c, 0xfe54b29c, 0xfe0dd638,
    0xfe36624e, 0xfe366254,
};

/* Rate words: the encoder wrapper's rate decoder FE3B2F90..FE3B308C knows 2398 (23.976), 2400, 2500, 2997, 5000,
 * 5994, 10000 and 11988; 5000 and up take another path (FE3B4B7A, FE3B5654). 2500 seen at +0xF0C on the camera. */
static const uint16_t rates[] = {2398, 2400, 2500, 2997};

/* ROM addresses the hooks rely on (checked once before the first install). */
static const uint32_t rom_check[] = {
    0xfe3b48b8, 0xfe3b48bc, 0xfe3b4948, 0xfe3b4970, 0xfe3b4794, 0xfe3b4820,
    0xfe3b4824, 0xfe3b5468, 0xfe3b5648, 0xfe5e2aa8, 0xfe5e2aac, 0xfe43525c,
    0xfe435260, 0xfe3b4918, 0xfe3b5600, 0xfe3b5618, 0xfe3b561c, 0xfe3b5638,
    0xfe3b563c, 0xfe3b5640, 0xfe3b5890, 0xfe3b5474, 0xfe3b5478, 0xfe3b5494,
    0xfe3b5498, 0xfe3b584c, 0xfe3b5844, 0xfe3b2c24, 0xfe3b2c3c, 0xfe3b2c54,
    0xfe3b2c60, 0xfe3b2dc0, 0xfe3b56b4, 0xfe3b472c, 0xfe3b4738, 0xfe389850,
    0xfe38963c, 0xfe389640, 0xfe3891b0, 0xfe3891b4, 0xfe64d638, 0xfe64d648,
    0xfe64dae0, 0xfe64daf4, 0xfe389854, 0xfe389858, 0xfe3b2fd0, 0xfe3b2fe8,
    0xfe3b3004,
};

#ifndef MJH_SIM
static CONFIG_INT("movie.mjpeg.height", chosen, 2160);
static CONFIG_INT("movie.mjpeg.width", chosen_w, 4096);
#else
static int chosen = 2160, chosen_w = 4096;
#endif

static volatile int hook_on, held, rom_state;           /* rom_state: 0 unchecked, 1 good, 2 bad */
static volatile uint32_t t_h, t_ctx, t_off, t_c0, t_c1; /* the take being changed (t_h = 0: none) */
static volatile uint32_t pend_req, pend_old, pend_ring;
static volatile uint32_t last_refusal, last_rate, applied_h, refused;
static volatile uint32_t stats_moved, stats_back, stats_late, stats_header;
static volatile uint32_t t_w, t_hv;                     /* the take's width and height (t_w = 0: no take changed) */
static volatile int rom_w_state, w_in, w_poll, w_idle;  /* width: ROM 0/1/2, shim in, poll running, idle polls seen */
static volatile uint32_t w_gen;                         /* poll chain generation: a stale callback does nothing */
static volatile uint32_t w_takes, w_refused, w_installs, w_removes, w_late;

static uint32_t mod10(uint32_t v) { return v - (uint32_t)(((uint64_t)v * 0xCCCCCCCDu) >> 35) * 10u; }

int mjpeg_height_count(void) { return N_HEIGHTS; }
int mjpeg_width_count(void) { return N_WIDTHS; }
int mjpeg_width_at(int i) { return i >= 0 && i < N_WIDTHS ? widths[i] : MJPEG_WIDTH_STOCK; }
int mjpeg_width_first_col(int w) { return w > 0 && w <= 4096 ? ((4096 - w) / 2) & ~15 : 0; }
static int width_ok(uint32_t w)
{
    for (int i = 0; i < N_WIDTHS; i++) if (widths[i] == w) return 1;
    return 0;
}
int mjpeg_height_at(int i) { return i >= 0 && i < N_HEIGHTS ? heights[i] : MJPEG_HEIGHT_STOCK; }
int mjpeg_height_first_row(int h) { return h > 0 && h <= 2160 ? ((2160 - h) / 2) & ~7 : 0; }
static int height_ok(uint32_t h)
{
    for (int i = 0; i < N_HEIGHTS; i++) if (heights[i] == h) return 1;
    return 0;
}
static int rate_ok(uint32_t r)
{
    for (unsigned i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) if (rates[i] == r) return 1;
    return 0;
}
int mjpeg_height_get(void) { return height_ok(chosen) ? chosen : MJPEG_HEIGHT_STOCK; }
static int width_get(void) { return width_ok(chosen_w) ? chosen_w : MJPEG_WIDTH_STOCK; }
static int size_stock(void) { return mjpeg_height_get() == MJPEG_HEIGHT_STOCK && width_get() == MJPEG_WIDTH_STOCK; }
int mjpeg_size_count(void) { return N_WIDTHS * N_HEIGHTS; }
int mjpeg_size_at(int i, int *w, int *h)
{
    int ok = i >= 0 && i < N_WIDTHS * N_HEIGHTS;
    if (w) *w = ok ? widths[i / N_HEIGHTS] : MJPEG_WIDTH_STOCK;
    if (h) *h = ok ? heights[i % N_HEIGHTS] : MJPEG_HEIGHT_STOCK;
    return ok ? 0 : -1;
}
void mjpeg_size_get(int *w, int *h) { if (w) *w = width_get(); if (h) *h = mjpeg_height_get(); }
uint32_t mjpeg_height_last_refusal(void) { return last_refusal; }
uint32_t mjpeg_height_last_rate(void) { return last_rate; }

int mjpeg_height_state(void)
{
    if (held) return MJH_HELD;
    if (!hook_on) return MJH_STOCK;
    if (RECORDING && t_w) return MJH_RECORDING;
    if (refused) return MJH_REFUSED;
    return MJH_READY;
}

static int is_slot(uint32_t v)
{
    uint32_t m = v & 0x3fffffffu;
    return m && (m == (t_c0 & 0x3fffffffu) || m == (t_c1 & 0x3fffffffu));
}

/* a moved address goes back (only one this feature moved) */
static uint32_t put_back(uint32_t a)
{
    uint32_t v = MEMW(a);
    if (!t_off || !is_slot(v - t_off) || is_slot(v)) return 0;
    MEMW(a) = v - t_off;
    return 1;
}

static void put_back_pending(void)
{
    if (!pend_req) return;
    if (MEMW(pend_req) == pend_old + t_off) { MEMW(pend_req) = pend_old; stats_late++; }
    stats_late += put_back(pend_ring);
    pend_req = 0;
}

static void sweep(void)
{
    put_back_pending();
    if (!t_off || !ram_ok(t_ctx)) return;
    for (uint32_t i = 0; i < 10; i++) stats_late += put_back(t_ctx + RING0 + i * RING_STRIDE);
}

/* ---------------------------------------------------------------- width: the copy shim at 0x80007C24 -------- */

#ifndef MJH_SIM
#include "mjpeg_tcm_5d4.h"
#include "tasks.h"
extern uint32_t mjs_shim_start[];
extern volatile uint32_t mjs_shim_mode, mjs_shim_w, mjs_shim_x, mjs_shim_h, mjs_shim_misses, mjs_shim_odd_n;
extern volatile uint32_t mjs_shim_hits[], mjs_shim_seen[], mjs_shim_changed[];  /* [0] core 1, [4] core 2 */
extern unsigned int task_max;
#define W_ENTRY ((uint32_t)(uintptr_t)mjs_shim_start)
#define W_WIN0  0x80007c24u
#define W_WIN1  0x80007c2cu
static int w_mpu_ok(void) { return uhd_mpu_priv_write(uhd_mpu_lookup(UHD_TCM_ENTRY)); }
/* 0 Canon's words, 1 ours, -1 anything else */
static int w_tcm_state(void)
{
    if (UHD_TCM_WORD(UHD_TCM_ENTRY) == UHD_CANON_W0 && UHD_TCM_WORD(UHD_TCM_ENTRY + 4) == UHD_CANON_W1) return 0;
    return uhd_tcm_installed(W_ENTRY) ? 1 : -1;
}
/* With IRQ and FIQ masked: no paused task may sit between Canon's two words (it would run our address as an
 * instruction). DryOS keeps tasks in an array (first_task, task_max); a paused task's frame (V2 task +0x50) holds
 * r0-r12, lr, pc (+0x38) and cpsr (+0x3C) as the IRQ entry FE0DD638 and the switch FE36624E store them; +0x34..+0x3C
 * are all checked. Refused when fewer than 5 tasks read as valid (then the list is not what we think). */
static int w_tasks_clear(void)
{
    if (!first_task || !task_max || task_max > 512) return 0;
    int valid = 0;
    for (unsigned i = 0; i < task_max; i++) {
        struct task *t = &first_task[i];
        if (t->self != t || t == current_task) continue;
        uint32_t c = (uint32_t)(uintptr_t)t->context;
        if (!ram_ok(c)) continue;
        valid++;
        for (uint32_t k = 0x34; k <= 0x3c; k += 4) {
            uint32_t v = MEMW(c + k) & ~1u;
            if (v >= W_WIN0 && v < W_WIN1) return 0;
        }
    }
    return valid >= 5;
}
static uint32_t w_install(void)
{
    uint32_t bits = 0, old = cli();
    int st = w_tcm_state();
    if (st < 0) bits = MJH_R_W_TCM;
    else if (st == 0) {
        if (!w_tasks_clear()) bits = MJH_R_W_TASKS;
        else if (uhd_tcm_install(W_ENTRY) != UHD_OK) bits = MJH_R_W_INSTALL;
    }
    sei(old);
    return bits;
}
static void w_remove_words(void) { uhd_tcm_remove(W_ENTRY); }
#define W_SHIM(n) (n)
#define W_COUNT(a, i) ((a)[i])
#endif

static int rom_w_good(void)
{
    if (!rom_w_state) {
        uint32_t sample[sizeof(rom_check_w)/sizeof(*rom_check_w)];
        for (unsigned i = 0; i < sizeof(sample)/sizeof(*sample); i++)
            sample[i] = ROMW(rom_check_w[i]);
        rom_w_state = ml5d4_fingerprint(sample, sizeof(sample)) == 0x46f79428u ? 1 : 2;
    }
    return rom_w_state == 1;
}

/* the shim's descriptor change off and its words out (block kept) */
static void w_out(int late)
{
    mjs_shim_mode = 0;
    if (w_in) { w_remove_words(); w_in = 0; w_removes++; w_late += late; }
    w_poll = 0;
}

/* after a take: out once the encoder has handed back every frame (two idle polls), at most 10 s */
/* Only the encoder decides (ML's recording flag may lag the property); a new take's StartUp ends the chain. */
static void w_poll_cbr(int expiry, void *arg)
{
    (void)expiry;
    if (!w_poll || (uint32_t)(uintptr_t)arg != w_gen) return;
    uint32_t c = MEMW(CTXP);
    int idle = !ram_ok(c) || MEMW(c + C_EC0) == MEMW(c + C_EC8);
    w_idle = idle ? w_idle + 1 : 0;
    if (w_idle >= 2) { w_out(0); return; }
    if (++w_poll > 100) { w_out(1); return; }
    delayed_call(100, w_poll_cbr, (void *)(uintptr_t)w_gen);
}
static void w_after_take(void)
{
    if (!w_in || w_poll) return;
    w_poll = 1; w_idle = 0; w_gen++;
    delayed_call(100, w_poll_cbr, (void *)(uintptr_t)w_gen);
}

void mjpeg_width_stats(struct mjpeg_width_stats *o)
{
    o->takes = w_takes; o->refused = w_refused;
    o->core1_seen = mjs_shim_seen[0]; o->core1_changed = mjs_shim_changed[0];
    o->core2_seen = mjs_shim_seen[4]; o->core2_changed = mjs_shim_changed[4];
    o->other_jobs = mjs_shim_hits[0] + mjs_shim_hits[4] - mjs_shim_seen[0] - mjs_shim_seen[4];
    o->installs = w_installs; o->removes = w_removes; o->removes_late = w_late; o->odd_path = mjs_shim_odd_n;
}

/* ---------------------------------------------------------------- take start ---------------------------------- */

static void take_start(void)
{
    sweep();                                       /* anything left from the take before */
    t_h = 0; t_off = 0; t_w = 0; t_hv = 0;
    w_poll = 0; w_gen++;                           /* a late poll of the take before stops here */
    uint32_t h = mjpeg_height_get(), w = width_get();
    if (w == MJPEG_WIDTH_STOCK) w_out(0);          /* encoder idle at StartUp: no frame of this take yet */
    else mjs_shim_mode = 0;                        /* nothing changed until this take passes */
    if (h == MJPEG_HEIGHT_STOCK && w == MJPEG_WIDTH_STOCK) return;
    uint32_t c = MEMW(CTXP), bad = 0;
    if (!ram_ok(c)) { last_refusal = MJH_R_CTX; refused = 1; return; }
    uint32_t c0 = MEMW(c + C_SLOT0), c1 = MEMW(c + C_SLOT1), rows = mjpeg_height_first_row(h);
    last_rate = MEMW(c + C_F0C);
    bad |= (MEMW(c + C_F10) != 4) ? MJH_R_CODEC : 0;
    bad |= (MEMW(c + C_F08) != 3) ? MJH_R_SIZE : 0;
    bad |= !rate_ok(last_rate) ? MJH_R_RATE : 0;
    bad |= (MEMW(c + C_F1C) != 4096 || MEMW(c + C_F20) != 2160) ? MJH_R_WH : 0;
    bad |= MEMW(c + C_EC0) ? MJH_R_FRAMES : 0;
    bad |= (!ram_ok(c0 & 0x3fffffffu) || !ram_ok(c1 & 0x3fffffffu) || c0 == c1) ? MJH_R_SLOTS : 0;
    bad |= (h & 7 || h < 480 || h > 2160 || rows + h > 2160 || rows + h > SLOT_ROWS) ? MJH_R_HEIGHT : 0;
    if (w != MJPEG_WIDTH_STOCK && !bad) {
        w_takes++;
        bad |= (w & 15 || w < 1024 || w > 4096) ? MJH_R_HEIGHT : 0;
        bad |= !rom_w_good() ? MJH_R_W_ROM : 0;
        bad |= (!bad && !w_mpu_ok()) ? MJH_R_W_MPU : 0;
        if (!bad) {
            mjs_shim_w = w; mjs_shim_x = mjpeg_width_first_col(w); mjs_shim_h = h;   /* before the words go in */
            uint32_t r = w_install();
            if (r) bad |= r;
            else if (!w_in) { w_in = 1; w_installs++; }
        }
        if (bad) { w_refused++; w_out(0); }
    }
    if (bad) { last_refusal = bad; refused = 1; return; }
    if (h != MJPEG_HEIGHT_STOCK) {
        MEMW(c + C_F20) = h;
        if (MEMW(c + C_F20) != h) { last_refusal = MJH_R_READBACK; refused = 1; w_out(0); return; }
        t_off = rows * ROW_BYTES; applied_h = h; t_h = h;
    }
    t_ctx = c; t_c0 = c0; t_c1 = c1;
    t_w = w; t_hv = h;
    if (w != MJPEG_WIDTH_STOCK) mjs_shim_mode = 1;  /* the take's first job is built after this log */
    last_refusal = 0; refused = 0;
}

#include "mjpeg_header_5d4.h"          /* MOV header W x H, shared with the probe kits */

static void mjh_filter(uint32_t lr, uint32_t fmt, uint32_t r5)
{
    if (lr == E1_LR) {
        if (fmt != E1_FMT || !t_w) return;
        uint32_t c = MEMW(CTXP);
        if (c != t_ctx || MEMW(c + C_F20) != t_hv || MEMW(c + C_F1C) != 4096 || MEMW(c + C_F10) != 4) {
            sweep(); t_h = 0; t_w = 0; mjs_shim_mode = 0; return;   /* Canon changed the take: stop acting */
        }
        put_back_pending();
        stats_header += mjpeg_header_size(t_w, t_hv);   /* once per file: also a new file after a 4 GB split */
        if (!t_off || !ram_ok(r5)) return;
        uint32_t v = MEMW(r5);
        if (!is_slot(v)) return;
        pend_ring = c + RING0 + mod10(MEMW(c + C_EC0)) * RING_STRIDE;   /* where FE3B5642 copies it */
        pend_old = v; pend_req = r5;
        MEMW(r5) = v + t_off;
        stats_moved++;
        return;
    }
    if (lr == E2_LR) {
        if (fmt != E2_FMT || !pend_req) return;
        uint32_t moved = pend_old + t_off;
        if (MEMW(pend_req) == moved) MEMW(pend_req) = pend_old;
        if (MEMW(pend_ring) == moved) MEMW(pend_ring) = pend_old;
        pend_req = 0;
        stats_back++;
        return;
    }
    if (lr == E3_LR) {
        if (fmt != E3_FMT || !t_off || !ram_ok(t_ctx)) return;
        stats_late += put_back(t_ctx + RING0 + mod10(MEMW(t_ctx + C_EC8)) * RING_STRIDE);
        return;
    }
    if (lr == S_LR && fmt == S_FMT) take_start();
}

static int rom_good(void)
{
    if (!rom_state) {
        uint32_t sample[sizeof(rom_check)/sizeof(*rom_check)];
        for (unsigned i = 0; i < sizeof(sample)/sizeof(*sample); i++)
            sample[i] = ROMW(rom_check[i]);
        rom_state = ml5d4_fingerprint(sample, sizeof(sample)) == 0xe7694414u ? 1 : 2;
    }
    return rom_state == 1;
}

/* Hook in only while a size other than 4096x2160 is chosen and the movie size is 4K; never during a take.
 * res: Canon's movie resolution code (3 = 4K); recording: a take is running. */
static void mjh_update(int res, int recording)
{
    if (recording) return;
    int want = !size_stock() && res == 3;
    if (w_in && (!want || width_get() == MJPEG_WIDTH_STOCK)) {   /* width out: now if the encoder is idle */
        uint32_t c = MEMW(CTXP);
        if (!ram_ok(c) || MEMW(c + C_EC0) == MEMW(c + C_EC8)) w_out(0);
        else w_after_take();
    }
    if (want && !hook_on) {
        if (rom_good() && dm5d4_add(mjh_filter) == 0) { hook_on = 1; held = 0; }
        else held = rom_state == 1;            /* bad ROM: stay stock without saying held */
    } else if (!want) {
        held = 0;
        if (hook_on) {
            dm5d4_remove(mjh_filter);
            hook_on = 0;
            sweep();
            uint32_t c = MEMW(CTXP);           /* Canon's 2160 back if it still holds ours */
            if (applied_h && ram_ok(c) && MEMW(c + C_F20) == applied_h && MEMW(c + C_F1C) == 4096)
                MEMW(c + C_F20) = 2160;
            t_h = 0; t_off = 0; applied_h = 0; refused = 0; t_w = 0; t_hv = 0;
        }
    }
}

int mjpeg_height_set(int h)
{
    if (h < 0 || !height_ok((uint32_t)h)) return MJH_E_HEIGHT;
    if (RECORDING) return MJH_E_RECORDING;     /* the take keeps the height it started with */
    chosen = h; chosen_w = MJPEG_WIDTH_STOCK;
    mjh_update(video_mode_resolution, RECORDING);
    return 0;
}

int mjpeg_size_set(int w, int h)
{
    if (w < 0 || h < 0 || !width_ok((uint32_t)w) || !height_ok((uint32_t)h)) return MJH_E_HEIGHT;
    if (RECORDING) return MJH_E_RECORDING;
    chosen = h; chosen_w = w;
    mjh_update(video_mode_resolution, RECORDING);
    return 0;
}

#ifndef MJH_SIM
/* Read the property itself: propvalues.c's handler for the same property may run after this one. */
PROP_HANDLER(PROP_VIDEO_MODE) { if (buf && len == 8 * sizeof(*buf)) mjh_update(buf[1], RECORDING); }
PROP_HANDLER(PROP_MVR_REC_START) { if (buf && !buf[0]) { w_after_take(); mjh_update(video_mode_resolution, 0); } }
static void mjh_init(void *unused) { mjh_update(video_mode_resolution, RECORDING); }
INIT_FUNC("mjpeg_heights", mjh_init);
#endif
