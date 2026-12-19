/* crop_exp: 5D4 1.3.3 sensor-window shift test (crop-mode-plan.md step 1).
 *
 * WRITES CAMERA RAM. Only 20 words of Canon's RAM copy of the CMOS register
 * table (property 0x10022, pointer at 0x12F38+0x2C) are changed: the 4K
 * (type 2) image-window registers HMD8 (0x74) and HMD9 (0x75) in the plain
 * mode-change image and in all nine ISO-bank images. The window moves 192
 * sensor px left at the same width (start 1320->1128, end 5424->5232), so
 * no size, timing or DIGIC geometry changes. Canon applies the table at the
 * next mode change (toggle 4K -> 1080p -> 4K).
 *
 * No MMIO, engio, property, flash or EEPROM writes. Every original word is
 * verified against the values logged on 2026-11-22 (two boots) before any
 * write and saved; Restore and module unload write them back. The table is
 * RAM, rebuilt at boot, so a power cycle also restores.
 *
 * Source: research/crop4k/crop-mode-plan.md, 4k-readout-findings.md §8-9.
 */
#include <dryos.h>
#include <module.h>
#include <menu.h>
#include <property.h>
#include <propvalues.h>
#include <fio-ml.h>
#include <string.h>
#include <stdint.h>

extern volatile int lv_5d4;
extern uint32_t shamem_read(uint32_t addr);
extern int gui_menu_shown(void);

#define SCANMODE_ADDR   0x1362C
#define BLOB_SLOT       (0x12F38 + 0x2C)
#define EXPECTED_BLOB   0x7E12307C   /* same on every log so far (2 boots) */
#define SCAN_4K         11

#define NPATCH 20
struct word_patch { uint32_t off, old, new; };
static const struct word_patch patches[NPATCH] = {
    /* plain mode-change image, type 2: addr<<22 | data */
    {0x0BA8, 0x1D00072A, 0x1D00062A},   /* HMD8 0x74: 1320 -> 1128 */
    {0x0BAC, 0x1D401D0B, 0x1D401C0B},   /* HMD9 0x75: 5424 -> 5232 */
    /* SIO (ror16) images, type 2, ISO banks 0..8 at +0x1F14 + 196*k */
#define B(k) {0x1F24 + 196 * (k), 0x072A1D00, 0x062A1D00}, \
             {0x1F28 + 196 * (k), 0x1D0B1D40, 0x1C0B1D40}
    B(0), B(1), B(2), B(3), B(4), B(5), B(6), B(7), B(8),
#undef B
};

static uint32_t saved_addr[NPATCH], saved_old[NPATCH];
static int armed;          /* patches are in RAM */
static int saw_other_mode; /* left 4K after arming */
static int snap_due_ms;    /* when to take the post re-entry snapshot */
static int snap_done;
static int req_arm, req_restore;
static char status[48] = "idle";

/* ---- log file helpers (batched writes; Canon vsnprintf has no %u) ---- */
static FILE *file;
static int io_error;
static char wbuf[4096];
static int wlen;

static void flush_out(void)
{
    if (file && !io_error && wlen > 0 && FIO_WriteFile(file, wbuf, wlen) != wlen)
        io_error = 1;
    wlen = 0;
}

static void out(const char *fmt, ...)
{
    char line[256];   /* longest line (mt_geo AFTER_RESTORE) is ~141 chars */
    if (!file || io_error) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if (n >= (int)sizeof(line)) n = sizeof(line) - 1;
    if (wlen + n > (int)sizeof(wbuf)) flush_out();
    memcpy(wbuf + wlen, line, n);
    wlen += n;
}

static int open_log(void)
{
    char name[32];
    FIO_CreateDirectory("ML/LOGS");
    for (int n = 0; n < 1000; n++)
    {
        uint32_t existing;
        snprintf(name, sizeof(name), "ML/LOGS/CX%03d.LOG", n);
        if (FIO_GetFileSize(name, &existing) == 0) continue;
        file = FIO_CreateFile(name);
        io_error = 0;
        wlen = 0;
        return file ? n : -1;
    }
    return -1;
}

static void close_log(void)
{
    flush_out();
    if (file) FIO_CloseFile(file);
    file = 0;
}

static int ram_ok(uint32_t a, uint32_t len)
{
    uint32_t phys = a & 0x3FFFFFFF;
    return !(a & 3) && a < 0x80000000 && phys >= 0x4000 && phys + len <= 0x40000000;
}

static uint32_t blob(void) { return *(volatile uint32_t *)BLOB_SLOT; }

static void dump(const char *name, uint32_t a, uint32_t len)
{
    if (!ram_ok(a, len)) { out("BLK %s %08X %X INVALID\n", name, a, len); return; }
    out("BLK %s %08X %X\n", name, a, len);
    for (uint32_t o = 0; o < len; o += 16)
    {
        volatile uint32_t *p = (volatile uint32_t *)(a + o);
        out("%08X: %08X %08X %08X %08X\n", a + o, p[0], p[1], p[2], p[3]);
    }
    out("END %s\n", name);
}

/* Snapshot of everything needed to judge the result. */
static void snapshot(const char *why)
{
    uint32_t b = blob();
    out("SNAP %s ms=%d armed=%d scanmode=%08X vsize=%08X res=%d fps=%d disp=%d rec=%d lv=%d\n",
        why, get_ms_clock(), armed, *(volatile uint32_t *)SCANMODE_ADDR,
        *(volatile uint32_t *)(0x12F38 + 0x3C), video_mode_resolution, video_mode_fps,
        lv_dispsize, RECORDING_STATE, lv_5d4);
    out("BLOB %08X\n", b);
    if (ram_ok(b, 0x8000))
        for (int i = 0; i < NPATCH; i++)
        {
            uint32_t v = *(volatile uint32_t *)(b + patches[i].off);
            out("W +%04X %08X %s\n", patches[i].off, v,
                v == patches[i].new ? "NEW" : v == patches[i].old ? "ORIG" : "OTHER");
        }
    dump("lvpath", 0x13600, 0x100);
    dump("lvhead", 0x12F00, 0x600);
    dump("hmdglob", 0x21A54, 0x80);
    if (ram_ok(b, 0x8000))
    {
        dump("type2_plain", b + 0xB20, 0x100);
        dump("type2_banks", b + 0x1F10, 0x6E8);
    }
    static const uint32_t ch[] = {0xD0026400, 0xD0058000, 0xD0058C00};
    for (unsigned int i = 0; i < COUNT(ch); i++)
        out("EDM %08X addr=%08X geo=%08X\n", ch[i], shamem_read(ch[i] + 8),
            shamem_read(ch[i] + 0x10));
}

/* ---- automatic shift measurement on Canon's 4K Pepper RAW (EDMAC 22) ----
 * Read-only use of Canon's buffer: 4104 x 2166 RAW12, 6156 bytes/row
 * (geometry 0x0875180C, logged on 2026-11-21/22). One group = 6 bytes =
 * 4 pixels; the byte sum of a group tracks brightness well enough for a
 * horizontal correlation even though the exact bit packing is unresolved.
 * Expected result: +48 groups = +192 px (content moves right). */
#define RAW_ROW_BYTES 6156
#define RAW_ROWS      2166
#define RAW_GEO       0x0875180C
#define GROUPS        (RAW_ROW_BYTES / 6)      /* 1026 */
#define BAND_ROW0     1000
#define BAND_ROWS     64
#define MAX_SHIFT     120                       /* groups searched each way */

static uint32_t prof_before[GROUPS], prof_after[GROUPS];
static uint8_t rowbuf[RAW_ROW_BYTES] __attribute__((aligned(4)));
static int have_before;

static uint32_t raw_buffer(void)
{
    if (shamem_read(0xD0058010) != RAW_GEO) return 0;
    uint32_t a = (shamem_read(0xD0058008) & 0x3FFFFFFF) | 0x40000000;   /* uncached */
    return ram_ok(a, RAW_ROW_BYTES * RAW_ROWS) ? a : 0;
}

/* Build the column profile and optionally save the band to a file. */
static int grab_profile(uint32_t *prof, const char *fname)
{
    uint32_t a = raw_buffer();
    if (!a) return 0;
    FILE *f = fname ? FIO_CreateFile(fname) : 0;
    memset(prof, 0, GROUPS * sizeof(uint32_t));
    for (int r = 0; r < BAND_ROWS; r++)
    {
        /* Uncached buffer: one bus read per word, not per byte (a and the
         * 6156-byte row pitch are both word aligned). */
        volatile uint32_t *src = (volatile uint32_t *)(a + (BAND_ROW0 + r) * RAW_ROW_BYTES);
        uint32_t *dst = (uint32_t *)rowbuf;
        for (int i = 0; i < RAW_ROW_BYTES / 4; i++) dst[i] = src[i];
        for (int g = 0; g < GROUPS; g++)
        {
            uint8_t *q = rowbuf + 6 * g;
            prof[g] += q[0] + q[1] + q[2] + q[3] + q[4] + q[5];
        }
        if (f) FIO_WriteFile(f, rowbuf, RAW_ROW_BYTES);
    }
    if (f) FIO_CloseFile(f);
    return 1;
}

/* Shift s (groups) minimising mean |after[g+s] - before[g]|. */
static int best_shift(int *quality)
{
    int64_t best = -1; int best_s = 0;
    int64_t second = -1;
    for (int s = -MAX_SHIFT; s <= MAX_SHIFT; s++)
    {
        int64_t sad = 0; int n = 0;
        for (int g = 0; g < GROUPS; g++)
        {
            int h = g + s;
            if (h < 0 || h >= GROUPS) continue;
            int64_t d = (int64_t)prof_after[h] - (int64_t)prof_before[g];
            sad += d < 0 ? -d : d; n++;
        }
        sad = n ? sad * 1000 / n : 0;
        if (best < 0 || sad < best) { second = best; best = sad; best_s = s; }
        else if (second < 0 || sad < second) second = sad;
    }
    *quality = (int)(best >= 0 ? best : 0);
    return best_s;
}

static void restore_words(const char *why)
{
    if (!armed) return;
    /* Write back only words that still hold our value in the same table.
     * If Canon moved or rewrote the table meanwhile, the old address may
     * belong to something else now; leave it alone (a power cycle restores). */
    int skipped = 0;
    uint32_t flags = cli();
    int same_table = blob() == saved_addr[0] - patches[0].off;
    for (int i = 0; i < NPATCH; i++)
    {
        volatile uint32_t *p = (volatile uint32_t *)saved_addr[i];
        if (same_table && *p == patches[i].new) *p = saved_old[i];
        else skipped++;
    }
    armed = 0;
    sei(flags);
    saw_other_mode = 0;
    snap_due_ms = 0;
    if (skipped)
        NotifyBox(5000, "crop_exp: %d words changed by Canon, not restored", skipped);
    if (open_log() >= 0)
    {
        out("CROPEXP 2 RESTORE %s same_table=%d skipped=%d\n", why, same_table, skipped);
        snapshot("after_restore_write");
        out("NOTE toggle 4K->1080p->4K (or power cycle) for Canon to send the original window\n");
        close_log();
    }
}

static int test_number = -1;
static int mt_armed;
static void mt_poll(void);
static int req_vt, req_vtc;
static int req_tp, tp_due;
static void test_pack(void);
static void vt_probe(int dry);
static void mt_restore(const char *why);
static int req_bayer;
static void bayer_test(void);

static void do_arm(void)
{
    if (armed) { snprintf(status, sizeof(status), "already running"); return; }
    if (RECORDING) { snprintf(status, sizeof(status), "refused: recording"); return; }
    if (!is_movie_mode()) { snprintf(status, sizeof(status), "refused: not movie"); return; }
    uint32_t sm = *(volatile uint32_t *)SCANMODE_ADDR;
    if (sm != SCAN_4K || lv_dispsize != 1)
    {
        snprintf(status, sizeof(status), "refused: need 4K x1 LV (sm=%d)", sm);
        NotifyBox(5000, "crop_exp: refused, need 4K x1 Live View");
        return;
    }
    uint32_t b = blob();
    if (b != EXPECTED_BLOB || !ram_ok(b, 0x8000))
    {
        snprintf(status, sizeof(status), "refused: table at %08X", b);
        NotifyBox(5000, "crop_exp: %s", status);
        return;
    }
    for (int i = 0; i < NPATCH; i++)
    {
        uint32_t v = *(volatile uint32_t *)(b + patches[i].off);
        if (v != patches[i].old)
        {
            snprintf(status, sizeof(status), "refused: +%04X=%08X", patches[i].off, v);
            NotifyBox(5000, "crop_exp: %s", status);
            return;
        }
    }

    test_number = open_log();
    char fname[32];
    snprintf(fname, sizeof(fname), "ML/LOGS/CX%03dA.RAW", test_number);
    have_before = grab_profile(prof_before, test_number >= 0 ? fname : 0);
    out("CROPEXP 2 RUN shift image window 192 px left (HMD8/9 type 2)\n");
    out("BEFORE raw_buffer=%08X profile=%d band_rows=%d..%d\n", raw_buffer(), have_before,
        BAND_ROW0, BAND_ROW0 + BAND_ROWS - 1);
    snapshot("before_arm");

    uint32_t flags = cli();
    for (int i = 0; i < NPATCH; i++)
    {
        saved_addr[i] = b + patches[i].off;
        saved_old[i] = *(volatile uint32_t *)saved_addr[i];
        *(volatile uint32_t *)saved_addr[i] = patches[i].new;
    }
    armed = 1;
    sei(flags);
    saw_other_mode = 0;
    snap_done = 0;

    snapshot("after_arm_write");
    close_log();
    snprintf(status, sizeof(status), "now switch 4K > 1080p > 4K");
    NotifyBox(8000, "crop_exp: now switch movie size 4K -> 1080p -> 4K");
}

static void finish_test(void)
{
    int n = open_log();
    char fname[32];
    snprintf(fname, sizeof(fname), "ML/LOGS/CX%03dB.RAW", test_number);
    int have_after = grab_profile(prof_after, test_number >= 0 ? fname : 0);
    out("CROPEXP 2 REENTRY (test CX%03d) after 4K re-entry with patched table\n", test_number);
    snapshot("after_4k_reentry");
    int shift_px = 0, q = 0, ok = have_before && have_after;
    if (ok)
    {
        int s = best_shift(&q);
        shift_px = 4 * s;
        out("RESULT measured_shift_px=%d groups=%d mean_abs_diff_x1000=%d expected_px=192\n",
            shift_px, s, q);
        out("RESULT_FILES before=CX%03dA.RAW after=CX%03dB.RAW rows=%d..%d 6156B/row\n",
            test_number, test_number, BAND_ROW0, BAND_ROW0 + BAND_ROWS - 1);
    }
    else
        out("RESULT no_measurement before=%d after=%d (RAW buffer geometry not 4K?)\n",
            have_before, have_after);
    close_log();

    restore_words("auto_after_measure");
    if (ok)
        snprintf(status, sizeof(status), "shift %d px (exp. 192), restored", shift_px);
    else
        snprintf(status, sizeof(status), "no measurement, restored (CX%03d)", n);
    NotifyBox(10000, "crop_exp: %s. Switch 4K>1080p>4K once more.", status);
}

static unsigned int poll(unsigned int ctx)
{
    (void)ctx;
    if (req_arm && !gui_menu_shown()) { req_arm = 0; do_arm(); }
    if (req_bayer && !gui_menu_shown()) { req_bayer = 0; bayer_test(); }
    mt_poll();
    if (req_vt && !gui_menu_shown()) { req_vt = 0; vt_probe(1); }   /* dry run, no swap */
    if (req_vtc && !gui_menu_shown()) { req_vtc = 0; vt_probe(2); } /* exact-copy swap */
    if (req_tp)
    {
        if (gui_menu_shown()) tp_due = 0;
        else if (!tp_due) tp_due = get_ms_clock() + 3000;   /* let LV settle */
        else if (get_ms_clock() >= tp_due) { req_tp = 0; tp_due = 0; test_pack(); }
    }
    if (req_restore && !gui_menu_shown())
    {
        req_restore = 0;
        if (armed || mt_armed) { restore_words("menu"); mt_restore("menu"); snprintf(status, sizeof(status), "restored: switch 4K>1080p>4K"); }
        else snprintf(status, sizeof(status), "nothing to restore");
    }
    if (armed && !snap_done)
    {
        uint32_t sm = *(volatile uint32_t *)SCANMODE_ADDR;
        if (sm != SCAN_4K) { saw_other_mode = 1; snap_due_ms = 0; }
        else if (saw_other_mode && !snap_due_ms) snap_due_ms = get_ms_clock() + 3000;
        if (snap_due_ms && get_ms_clock() >= snap_due_ms && sm == SCAN_4K && !RECORDING)
        {
            snap_done = 1;
            finish_test();
        }
    }
    return CBR_RET_CONTINUE;
}


/* ---- v3: Bayer RAW path size-table test (crop-mode-plan.md step 2a) ----
 * BayerRawPath SetDriver (FE20B9AC) fetches its size tables through getters
 * FE20D21A/23A/25A that read the RAM pointers at 0x136AC/0x136B0/0x136B4
 * (ROM tables FEE31E40/FEE3217C/FEE32278 in 4K). Test: for one table at a
 * time, point the RAM pointer at a RAM copy whose 2214-row field is 2112,
 * enable ML LV raw (raw_lv_request), read EDMAC 8 geometry, disable raw,
 * restore the pointer. Shrinks only; sensor untouched. */
extern void raw_lv_request(void);
extern void raw_lv_release(void);
extern void msleep(int);

struct tbl_test { uint32_t ptr_addr, rom, off, old, new; const char *name; };
static const struct tbl_test tbl_tests[3] = {
    {0x136B0, 0xFEE3217C, 0x08, 2214,       2112,       "136B0"},
    {0x136AC, 0xFEE31E40, 0x10, 2214,       2112,       "136AC"},
    {0x136B4, 0xFEE32278, 0x04, 0x109808A6, 0x10980840, "136B4"},
};
static uint32_t tbl_copy[64] __attribute__((aligned(32)));

static void geo_line(const char *tag)
{
    out("%s ch8 addr=%08X geo=%08X live=%08X ch22 geo=%08X mem1wr2 geo=%08X\n", tag,
        shamem_read(0xD0026408), shamem_read(0xD0026410),
        *(volatile uint32_t *)0xD0026408, shamem_read(0xD0058010),
        shamem_read(0xD0004210));
}

static void bayer_test(void)
{
    if (armed || RECORDING || !is_movie_mode() ||
        *(volatile uint32_t *)SCANMODE_ADDR != SCAN_4K || lv_dispsize != 1)
    {
        snprintf(status, sizeof(status), "refused: need 4K x1 LV, idle");
        NotifyBox(5000, "crop_exp: %s", status);
        return;
    }
    for (int t = 0; t < 3; t++)
    {
        const struct tbl_test *T = &tbl_tests[t];
        if (*(volatile uint32_t *)T->ptr_addr != T->rom ||
            *(volatile uint32_t *)(T->rom + T->off) != T->old)
        {
            snprintf(status, sizeof(status), "refused: %s=%08X", T->name,
                     *(volatile uint32_t *)T->ptr_addr);
            NotifyBox(5000, "crop_exp: %s", status);
            return;
        }
    }
    if (shamem_read(0xD0026410) != 0x03751270)
    {
        snprintf(status, sizeof(status), "refused: ML raw already on?");
        NotifyBox(5000, "crop_exp: %s (ch8 geo %08X)", status, shamem_read(0xD0026410));
        return;
    }

    int n = open_log();
    out("CROPEXP 3 BAYER size-table test (4K, height 2214->2112 in a RAM copy)\n");
    snapshot("before_bayer");
    geo_line("RAWOFF");

    /* baseline: raw on/off with Canon's own tables */
    raw_lv_request(); msleep(1500); geo_line("BASE_RAWON"); raw_lv_release(); msleep(1000);
    geo_line("BASE_RAWOFF");

    int used = -1;
    for (int t = 0; t < 3; t++)
    {
        const struct tbl_test *T = &tbl_tests[t];
        for (int i = 0; i < 64; i++) tbl_copy[i] = *(volatile uint32_t *)(T->rom + 4 * i);
        tbl_copy[T->off / 4] = T->new;
        uint32_t flags = cli();
        *(volatile uint32_t *)T->ptr_addr = (uint32_t)tbl_copy;
        sei(flags);
        raw_lv_request(); msleep(1500);
        uint32_t geo = shamem_read(0xD0026410);
        out("TEST %s copy=%08X ", T->name, (uint32_t)tbl_copy);
        geo_line("RAWON");
        raw_lv_release(); msleep(500);
        flags = cli();
        uint32_t seen = *(volatile uint32_t *)T->ptr_addr;
        if (seen == (uint32_t)tbl_copy)
            *(volatile uint32_t *)T->ptr_addr = T->rom;  /* restore, unless Canon re-set it */
        sei(flags);
        msleep(500);
        out("RESTORED %s ptr=%08X seen=%08X\n", T->name, *(volatile uint32_t *)T->ptr_addr, seen);
        if (((geo >> 16) + 1) == 2112 && used < 0) used = t;
    }
    /* final baseline after restore */
    raw_lv_request(); msleep(1500); geo_line("FINAL_RAWON"); raw_lv_release(); msleep(500);
    geo_line("FINAL_RAWOFF");
    out("RESULT bayer_override=%s\n", used < 0 ? "none" : tbl_tests[used].name);
    snapshot("after_bayer");
    close_log();
    snprintf(status, sizeof(status), "Bayer test: %s (CX%03d)",
             used < 0 ? "no override" : tbl_tests[used].name, n);
    NotifyBox(8000, "crop_exp: %s", status);
}

static MENU_SELECT_FUNC(bayer_select) { req_bayer = 1; }


/* ---- v4: mode-table size test (property 0x30039, RAM) ----
 * Canon's LV mode table (pointer at 0x12F38+0x0C, 0x7E213E30 on every log)
 * holds the 4K size word 0x08A61098 (2214 << 16 | 4248) at +0x000, +0x1C0
 * and +0x1EC. Test: change the height to 2112 (0x08401098) in all three,
 * user toggles 4K -> 1080p -> 4K, then log FIFO/EDMAC geometry and restore.
 * Only shrinks; sensor table untouched. Answers: does any DIGIC size
 * (EDMAC 22 Pepper, EDMAC 8, LvPath FIFO) follow this RAM table? */
#define MT_SLOT   (0x12F38 + 0x0C)
#define MT_BASE   0x7E213E30
static const uint32_t mt_off[3] = {0x000, 0x1C0, 0x1EC};
#define MT_OLD    0x08A61098
#define MT_NEW    0x08401098
static uint32_t mt_saved[3];
static int mt_saw_other, mt_due, mt_done, req_mt;
static uint32_t mt_geo22_before, mt_geo8_before, mt_fifo_before;

static void mt_geo(const char *tag)
{
    out("%s scanmode=%08X fifo=%08Xx%08X ch8 geo=%08X ch22 geo=%08X ch41 geo=%08X words=%08X %08X %08X\n",
        tag, *(volatile uint32_t *)SCANMODE_ADDR, *(volatile uint32_t *)0x13658,
        *(volatile uint32_t *)0x1365C, shamem_read(0xD0026410), shamem_read(0xD0058010),
        shamem_read(0xD0058C10), *(volatile uint32_t *)(MT_BASE + mt_off[0]),
        *(volatile uint32_t *)(MT_BASE + mt_off[1]), *(volatile uint32_t *)(MT_BASE + mt_off[2]));
}

static void mt_restore(const char *why)
{
    if (!mt_armed) return;
    /* As restore_words(): only undo our own words in the same table. */
    int skipped = 0;
    uint32_t f = cli();
    int same_table = *(volatile uint32_t *)MT_SLOT == MT_BASE;
    for (int i = 0; i < 3; i++)
    {
        volatile uint32_t *p = (volatile uint32_t *)(MT_BASE + mt_off[i]);
        if (same_table && *p == MT_NEW) *p = mt_saved[i];
        else skipped++;
    }
    mt_armed = 0;
    sei(f);
    if (skipped)
        NotifyBox(5000, "crop_exp: %d size words changed by Canon, not restored", skipped);
    if (open_log() >= 0)
    {
        out("CROPEXP 4 SIZE RESTORE %s same_table=%d skipped=%d\n", why, same_table, skipped);
        mt_geo("AFTER_RESTORE");
        close_log();
    }
}

static void mt_arm(void)
{
    if (armed || mt_armed || RECORDING || !is_movie_mode() ||
        *(volatile uint32_t *)SCANMODE_ADDR != SCAN_4K || lv_dispsize != 1)
    { snprintf(status, sizeof(status), "refused: need 4K x1 LV, idle"); NotifyBox(5000, "crop_exp: %s", status); return; }
    if (*(volatile uint32_t *)MT_SLOT != MT_BASE)
    { snprintf(status, sizeof(status), "refused: table at %08X", *(volatile uint32_t *)MT_SLOT); NotifyBox(5000, "crop_exp: %s", status); return; }
    for (int i = 0; i < 3; i++)
        if (*(volatile uint32_t *)(MT_BASE + mt_off[i]) != MT_OLD)
        { snprintf(status, sizeof(status), "refused: +%03X=%08X", mt_off[i], *(volatile uint32_t *)(MT_BASE + mt_off[i])); NotifyBox(5000, "crop_exp: %s", status); return; }
    mt_geo22_before = shamem_read(0xD0058010);
    mt_geo8_before = shamem_read(0xD0026410);
    mt_fifo_before = *(volatile uint32_t *)0x1365C;
    int n = open_log();
    out("CROPEXP 4 SIZE mode-table height 2214->2112 at +000/+1C0/+1EC\n");
    mt_geo("BEFORE");
    uint32_t f = cli();
    for (int i = 0; i < 3; i++)
    {
        mt_saved[i] = *(volatile uint32_t *)(MT_BASE + mt_off[i]);
        *(volatile uint32_t *)(MT_BASE + mt_off[i]) = MT_NEW;
    }
    mt_armed = 1; mt_saw_other = 0; mt_due = 0; mt_done = 0;
    sei(f);
    mt_geo("AFTER_WRITE");
    close_log();
    snprintf(status, sizeof(status), "size test: switch 4K>1080p>4K (CX%03d)", n);
    NotifyBox(8000, "crop_exp: now switch movie size 4K -> 1080p -> 4K");
}

static void mt_poll(void)
{
    if (req_mt && !gui_menu_shown()) { req_mt = 0; mt_arm(); }
    if (!mt_armed || mt_done) return;
    uint32_t sm = *(volatile uint32_t *)SCANMODE_ADDR;
    if (sm != SCAN_4K) { mt_saw_other = 1; mt_due = 0; return; }
    if (mt_saw_other && !mt_due) mt_due = get_ms_clock() + 3000;
    if (mt_due && get_ms_clock() >= mt_due && !RECORDING)
    {
        mt_done = 1;
        uint32_t g22 = shamem_read(0xD0058010), g8 = shamem_read(0xD0026410);
        uint32_t fifo = *(volatile uint32_t *)0x1365C;
        int n = open_log();
        out("CROPEXP 4 SIZE REENTRY\n");
        mt_geo("REENTRY");
        int changed = (g22 != mt_geo22_before) || (g8 != mt_geo8_before) || (fifo != mt_fifo_before);
        out("RESULT size_follows_table=%s ch22 %08X->%08X ch8 %08X->%08X fifoH %d->%d\n",
            changed ? "YES" : "no", mt_geo22_before, g22, mt_geo8_before, g8, mt_fifo_before, fifo);
        snapshot("size_reentry");
        close_log();
        mt_restore("auto_after_measure");
        snprintf(status, sizeof(status), "size test: %s (CX%03d), restored", changed ? "CHANGED" : "no change", n);
        NotifyBox(10000, "crop_exp: %s. Switch 4K>1080p>4K once more.", status);
    }
}

static MENU_SELECT_FUNC(mt_select) { req_mt = 1; }


/* ---- v5: count-only hook probe on the active capture-path vtable ----
 * RAM 0x842C holds the active capture-path vtable (4K: FEDE36E4,
 * BayerRawPath; 1080p: FEDE372C, DirectSSCapture). Canon's dispatchers
 * (FE13FE10..FE13FF56) re-read [0x842C] on every call. Probe: copy the 17
 * entries to RAM, replace each with an ARM stub that increments a counter
 * and tail-jumps to Canon's original (registers, stack and lr preserved;
 * LDM to PC interworks to Thumb), point 0x842C at the copy for 10 s, then
 * restore. Changes no camera settings; logs call counts per entry. */
#define VT_SLOT  0x842C
#define VT_4K    0xFEDE36E4
#define VT_N     18   /* vtables are 72 bytes (18 entries); v5 copied only 17 */
uint32_t vt_cnt[VT_N];
uint32_t vt_orig[VT_N];
static uint32_t vt_copy[VT_N] __attribute__((aligned(32)));
__attribute__((naked, used)) static void vt_stub0(void)
{
    asm volatile(
        "sub sp, sp, #4\n"
        "stmfd sp!, {r0, r1}\n"
        "ldr r0, =vt_cnt+0\n"
        "ldr r1, [r0]\n"
        "add r1, r1, #1\n"
        "str r1, [r0]\n"
        "ldr r0, =vt_orig+0\n"
        "ldr r0, [r0]\n"
        "str r0, [sp, #8]\n"
        "ldmfd sp!, {r0, r1, pc}\n"
        ".ltorg\n");
}
__attribute__((naked, used)) static void vt_stub1(void)
{
    asm volatile(
        "sub sp, sp, #4\n"
        "stmfd sp!, {r0, r1}\n"
        "ldr r0, =vt_cnt+4\n"
        "ldr r1, [r0]\n"
        "add r1, r1, #1\n"
        "str r1, [r0]\n"
        "ldr r0, =vt_orig+4\n"
        "ldr r0, [r0]\n"
        "str r0, [sp, #8]\n"
        "ldmfd sp!, {r0, r1, pc}\n"
        ".ltorg\n");
}
__attribute__((naked, used)) static void vt_stub2(void)
{
    asm volatile(
        "sub sp, sp, #4\n"
        "stmfd sp!, {r0, r1}\n"
        "ldr r0, =vt_cnt+8\n"
        "ldr r1, [r0]\n"
        "add r1, r1, #1\n"
        "str r1, [r0]\n"
        "ldr r0, =vt_orig+8\n"
        "ldr r0, [r0]\n"
        "str r0, [sp, #8]\n"
        "ldmfd sp!, {r0, r1, pc}\n"
        ".ltorg\n");
}
__attribute__((naked, used)) static void vt_stub3(void)
{
    asm volatile(
        "sub sp, sp, #4\n"
        "stmfd sp!, {r0, r1}\n"
        "ldr r0, =vt_cnt+12\n"
        "ldr r1, [r0]\n"
        "add r1, r1, #1\n"
        "str r1, [r0]\n"
        "ldr r0, =vt_orig+12\n"
        "ldr r0, [r0]\n"
        "str r0, [sp, #8]\n"
        "ldmfd sp!, {r0, r1, pc}\n"
        ".ltorg\n");
}
__attribute__((naked, used)) static void vt_stub4(void)
{
    asm volatile(
        "sub sp, sp, #4\n"
        "stmfd sp!, {r0, r1}\n"
        "ldr r0, =vt_cnt+16\n"
        "ldr r1, [r0]\n"
        "add r1, r1, #1\n"
        "str r1, [r0]\n"
        "ldr r0, =vt_orig+16\n"
        "ldr r0, [r0]\n"
        "str r0, [sp, #8]\n"
        "ldmfd sp!, {r0, r1, pc}\n"
        ".ltorg\n");
}
__attribute__((naked, used)) static void vt_stub5(void)
{
    asm volatile(
        "sub sp, sp, #4\n"
        "stmfd sp!, {r0, r1}\n"
        "ldr r0, =vt_cnt+20\n"
        "ldr r1, [r0]\n"
        "add r1, r1, #1\n"
        "str r1, [r0]\n"
        "ldr r0, =vt_orig+20\n"
        "ldr r0, [r0]\n"
        "str r0, [sp, #8]\n"
        "ldmfd sp!, {r0, r1, pc}\n"
        ".ltorg\n");
}
__attribute__((naked, used)) static void vt_stub6(void)
{
    asm volatile(
        "sub sp, sp, #4\n"
        "stmfd sp!, {r0, r1}\n"
        "ldr r0, =vt_cnt+24\n"
        "ldr r1, [r0]\n"
        "add r1, r1, #1\n"
        "str r1, [r0]\n"
        "ldr r0, =vt_orig+24\n"
        "ldr r0, [r0]\n"
        "str r0, [sp, #8]\n"
        "ldmfd sp!, {r0, r1, pc}\n"
        ".ltorg\n");
}
__attribute__((naked, used)) static void vt_stub7(void)
{
    asm volatile(
        "sub sp, sp, #4\n"
        "stmfd sp!, {r0, r1}\n"
        "ldr r0, =vt_cnt+28\n"
        "ldr r1, [r0]\n"
        "add r1, r1, #1\n"
        "str r1, [r0]\n"
        "ldr r0, =vt_orig+28\n"
        "ldr r0, [r0]\n"
        "str r0, [sp, #8]\n"
        "ldmfd sp!, {r0, r1, pc}\n"
        ".ltorg\n");
}
__attribute__((naked, used)) static void vt_stub8(void)
{
    asm volatile(
        "sub sp, sp, #4\n"
        "stmfd sp!, {r0, r1}\n"
        "ldr r0, =vt_cnt+32\n"
        "ldr r1, [r0]\n"
        "add r1, r1, #1\n"
        "str r1, [r0]\n"
        "ldr r0, =vt_orig+32\n"
        "ldr r0, [r0]\n"
        "str r0, [sp, #8]\n"
        "ldmfd sp!, {r0, r1, pc}\n"
        ".ltorg\n");
}
__attribute__((naked, used)) static void vt_stub9(void)
{
    asm volatile(
        "sub sp, sp, #4\n"
        "stmfd sp!, {r0, r1}\n"
        "ldr r0, =vt_cnt+36\n"
        "ldr r1, [r0]\n"
        "add r1, r1, #1\n"
        "str r1, [r0]\n"
        "ldr r0, =vt_orig+36\n"
        "ldr r0, [r0]\n"
        "str r0, [sp, #8]\n"
        "ldmfd sp!, {r0, r1, pc}\n"
        ".ltorg\n");
}
__attribute__((naked, used)) static void vt_stub10(void)
{
    asm volatile(
        "sub sp, sp, #4\n"
        "stmfd sp!, {r0, r1}\n"
        "ldr r0, =vt_cnt+40\n"
        "ldr r1, [r0]\n"
        "add r1, r1, #1\n"
        "str r1, [r0]\n"
        "ldr r0, =vt_orig+40\n"
        "ldr r0, [r0]\n"
        "str r0, [sp, #8]\n"
        "ldmfd sp!, {r0, r1, pc}\n"
        ".ltorg\n");
}
__attribute__((naked, used)) static void vt_stub11(void)
{
    asm volatile(
        "sub sp, sp, #4\n"
        "stmfd sp!, {r0, r1}\n"
        "ldr r0, =vt_cnt+44\n"
        "ldr r1, [r0]\n"
        "add r1, r1, #1\n"
        "str r1, [r0]\n"
        "ldr r0, =vt_orig+44\n"
        "ldr r0, [r0]\n"
        "str r0, [sp, #8]\n"
        "ldmfd sp!, {r0, r1, pc}\n"
        ".ltorg\n");
}
__attribute__((naked, used)) static void vt_stub12(void)
{
    asm volatile(
        "sub sp, sp, #4\n"
        "stmfd sp!, {r0, r1}\n"
        "ldr r0, =vt_cnt+48\n"
        "ldr r1, [r0]\n"
        "add r1, r1, #1\n"
        "str r1, [r0]\n"
        "ldr r0, =vt_orig+48\n"
        "ldr r0, [r0]\n"
        "str r0, [sp, #8]\n"
        "ldmfd sp!, {r0, r1, pc}\n"
        ".ltorg\n");
}
__attribute__((naked, used)) static void vt_stub13(void)
{
    asm volatile(
        "sub sp, sp, #4\n"
        "stmfd sp!, {r0, r1}\n"
        "ldr r0, =vt_cnt+52\n"
        "ldr r1, [r0]\n"
        "add r1, r1, #1\n"
        "str r1, [r0]\n"
        "ldr r0, =vt_orig+52\n"
        "ldr r0, [r0]\n"
        "str r0, [sp, #8]\n"
        "ldmfd sp!, {r0, r1, pc}\n"
        ".ltorg\n");
}
__attribute__((naked, used)) static void vt_stub14(void)
{
    asm volatile(
        "sub sp, sp, #4\n"
        "stmfd sp!, {r0, r1}\n"
        "ldr r0, =vt_cnt+56\n"
        "ldr r1, [r0]\n"
        "add r1, r1, #1\n"
        "str r1, [r0]\n"
        "ldr r0, =vt_orig+56\n"
        "ldr r0, [r0]\n"
        "str r0, [sp, #8]\n"
        "ldmfd sp!, {r0, r1, pc}\n"
        ".ltorg\n");
}
__attribute__((naked, used)) static void vt_stub15(void)
{
    asm volatile(
        "sub sp, sp, #4\n"
        "stmfd sp!, {r0, r1}\n"
        "ldr r0, =vt_cnt+60\n"
        "ldr r1, [r0]\n"
        "add r1, r1, #1\n"
        "str r1, [r0]\n"
        "ldr r0, =vt_orig+60\n"
        "ldr r0, [r0]\n"
        "str r0, [sp, #8]\n"
        "ldmfd sp!, {r0, r1, pc}\n"
        ".ltorg\n");
}
__attribute__((naked, used)) static void vt_stub16(void)
{
    asm volatile(
        "sub sp, sp, #4\n"
        "stmfd sp!, {r0, r1}\n"
        "ldr r0, =vt_cnt+64\n"
        "ldr r1, [r0]\n"
        "add r1, r1, #1\n"
        "str r1, [r0]\n"
        "ldr r0, =vt_orig+64\n"
        "ldr r0, [r0]\n"
        "str r0, [sp, #8]\n"
        "ldmfd sp!, {r0, r1, pc}\n"
        ".ltorg\n");
}
__attribute__((naked, used)) static void vt_stub17(void)
{
    asm volatile(
        "sub sp, sp, #4\n"
        "stmfd sp!, {r0, r1}\n"
        "ldr r0, =vt_cnt+68\n"
        "ldr r1, [r0]\n"
        "add r1, r1, #1\n"
        "str r1, [r0]\n"
        "ldr r0, =vt_orig+68\n"
        "ldr r0, [r0]\n"
        "str r0, [sp, #8]\n"
        "ldmfd sp!, {r0, r1, pc}\n"
        ".ltorg\n");
}
static void (*const vt_stubs[VT_N])(void) = {
    vt_stub0, vt_stub1, vt_stub2, vt_stub3, vt_stub4, vt_stub5, vt_stub6, vt_stub7, vt_stub8,
    vt_stub9, vt_stub10, vt_stub11, vt_stub12, vt_stub13, vt_stub14, vt_stub15, vt_stub16, vt_stub17 };

static void vt_probe(int dry)
{
    if (armed || mt_armed || RECORDING || !is_movie_mode() ||
        *(volatile uint32_t *)SCANMODE_ADDR != SCAN_4K || lv_dispsize != 1)
    { snprintf(status, sizeof(status), "refused: need 4K x1 LV, idle"); NotifyBox(5000, "crop_exp: %s", status); return; }
    if (*(volatile uint32_t *)VT_SLOT != VT_4K)
    { snprintf(status, sizeof(status), "refused: 842C=%08X", *(volatile uint32_t *)VT_SLOT); NotifyBox(5000, "crop_exp: %s", status); return; }
    if (shamem_read(0xD0026410) != 0x03751270)
    { snprintf(status, sizeof(status), "refused: ML RAW on? (ch8 %08X)", shamem_read(0xD0026410)); NotifyBox(5000, "crop_exp: %s", status); return; }
    for (int i = 0; i < VT_N; i++)
    {
        uint32_t f = *(volatile uint32_t *)(VT_4K + 4 * i);
        if ((f & 0xFFF00001) != 0xFE200001)   /* all entries are Thumb FE20xxxx */
        { snprintf(status, sizeof(status), "refused: vt[%d]=%08X", i, f); NotifyBox(5000, "crop_exp: %s", status); return; }
        vt_orig[i] = f;
        vt_cnt[i] = 0;
        vt_copy[i] = (dry == 2) ? f : (uint32_t)vt_stubs[i];
    }
    int n = open_log();
    out("CROPEXP 5 VTPROBE mode=%s on 0x842C (orig %08X, copy %08X)\n", dry == 2 ? "copy" : dry ? "dry" : "stubs", VT_4K, (uint32_t)vt_copy);
    for (int i = 0; i < VT_N; i++) out("ENTRY %d orig=%08X stub=%08X\n", i, vt_orig[i], vt_copy[i]);
    close_log();

    if (dry == 1)
    {
        /* Step A: everything up to the pre-swap log, no swap. Wait, then
         * confirm the log reached the card and record the stack/ROM checks. */
        msleep(3000);
        char nm[32]; uint32_t sz = 0;
        snprintf(nm, sizeof(nm), "ML/LOGS/CX%03d.LOG", n);
        int ok = FIO_GetFileSize(nm, &sz) == 0;
        open_log();
        out("CROPEXP 5A DRYRUN no swap; prelog=CX%03d present=%d size=%d slot=%08X\n",
            n, ok, (int)sz, *(volatile uint32_t *)VT_SLOT);
        close_log();
        snprintf(status, sizeof(status), "DRY RUN OK (CX%03d, %d B)", n, (int)sz);
        NotifyBox(6000, "crop_exp: %s", status);
        return;
    }

    if (dry == 2)
    {
        /* Pointer copy test: log is closed; wait so the card commits it,
         * then point 0x842C at an exact RAM copy of Canon's 18 entries
         * (no ML code in the call path) for 2 s, restore, log survival. */
        NotifyBox(3000, "crop_exp: POINTER COPY running (log CX%03d saved)", n);
        msleep(3000);
        uint32_t fl = cli();
        *(volatile uint32_t *)VT_SLOT = (uint32_t)vt_copy;
        sei(fl);
        msleep(2000);
        fl = cli();
        uint32_t seen = *(volatile uint32_t *)VT_SLOT;
        int still = seen == (uint32_t)vt_copy;
        if (still) *(volatile uint32_t *)VT_SLOT = VT_4K;
        sei(fl);
        open_log();
        out("CROPEXP 5B COPYTEST survived 2 s with exact copy at %08X; slot_at_end=%08X restored=%d now=%08X\n",
            (uint32_t)vt_copy, seen, still, *(volatile uint32_t *)VT_SLOT);
        close_log();
        snprintf(status, sizeof(status), "POINTER COPY SURVIVED (CX%03d)", n);
        NotifyBox(10000, "crop_exp: POINTER COPY SURVIVED - pointer restored (CX%03d)", n);
        return;
    }

    uint32_t f = cli();
    *(volatile uint32_t *)VT_SLOT = (uint32_t)vt_copy;
    sei(f);

    char line[160];
    uint32_t snap[10][VT_N];
    uint32_t slot_seen[10];
    for (int t = 0; t < 10; t++)
    {
        msleep(1000);
        slot_seen[t] = *(volatile uint32_t *)VT_SLOT;
        for (int i = 0; i < VT_N; i++) snap[t][i] = vt_cnt[i];
    }
    f = cli();
    int ours = *(volatile uint32_t *)VT_SLOT == (uint32_t)vt_copy;
    if (ours) *(volatile uint32_t *)VT_SLOT = VT_4K;      /* restore */
    sei(f);
    (void)line;

    open_log();
    out("CROPEXP 5 VTPROBE result (counts per entry, cumulative, 1 s steps)\n");
    for (int t = 0; t < 10; t++)
    {
        out("T%d slot=%08X", t + 1, slot_seen[t]);
        for (int i = 0; i < VT_N; i++) out(" %d", snap[t][i]);
        out("\n");
    }
    out("RESTORE slot_was_ours=%d slot_now=%08X\n", ours, *(volatile uint32_t *)VT_SLOT);
    int total = 0; for (int i = 0; i < VT_N; i++) total += vt_cnt[i];
    out("RESULT total_calls=%d entry6_SetDriver=%d\n", total, vt_cnt[6]);
    close_log();
    snprintf(status, sizeof(status), "hook probe: %d calls (CX%03d)", total, n);
    NotifyBox(8000, "crop_exp: %s, restored", status);
}

static MENU_SELECT_FUNC(vt_select)
{
    req_vt = 1;
    snprintf(status, sizeof(status), "DRY RUN queued: close menu");
    NotifyBox(4000, "crop_exp: DRY RUN queued - close the menu");
}
static MENU_SELECT_FUNC(vtc_select)
{
    req_vtc = 1;
    snprintf(status, sizeof(status), "POINTER COPY queued: close menu");
    NotifyBox(4000, "crop_exp: POINTER COPY queued - close the menu");
}


/* ---- v6: TEST PACK (one press per mode) ----
 * After the menu closes (and a short settle delay):
 *  1. TPnnn.LOG  : mode tag, all RAM state crop_log v7 had (LvHead, LvPath,
 *     HMD globals, video mode, path states/params/descriptors, path table,
 *     property tables mode/p28/CMOS/IFE, EDMAC shadow words) - RAM reads only.
 *  2. TPnnnA.BIN / TPnnnB.BIN : Canon's complete engine-register shadow
 *     ([0x9FE8], 1 MiB = D0000000..D00FFFFF) in two 512 KiB halves (Pepper,
 *     Cleur, Prewin, SbFifo, Dfmkii, Xreson, EDMAC, ...). RAM reads only.
 *  3. 4K x1 only, LAST: the pointer copy test (exact 18-entry copy of Canon's
 *     capture-path vtable for 2 s, CX log flushed before the swap).
 * Every file is closed before the next step, so a crash loses nothing. */
static uint8_t tp_chunk[8192];

static int tp_open(const char *fmt, int n)
{
    char nm[32];
    snprintf(nm, sizeof(nm), fmt, n);
    io_error = 0; wlen = 0;
    file = FIO_CreateFile(nm);
    return file != 0;
}

static int tp_next_number(void)
{
    FIO_CreateDirectory("ML/LOGS");
    for (int n = 0; n < 1000; n++)
    {
        char nm[32]; uint32_t sz;
        snprintf(nm, sizeof(nm), "ML/LOGS/TP%03d.LOG", n);
        if (FIO_GetFileSize(nm, &sz) != 0) return n;
    }
    return -1;
}

static void tp_prop(const char *name, uint32_t slot, uint32_t len)
{
    uint32_t p = *(volatile uint32_t *)slot;
    out("PTR %s slot=%08X value=%08X\n", name, slot, p);
    dump(name, p, len);
}

static int tp_shadow_half(int n, int half)
{
    uint32_t sh = *(volatile uint32_t *)0x9FE8;
    uint32_t base = sh + half * 0x80000;
    if (!ram_ok(base, 0x80000)) return 0;
    if (!tp_open(half ? "ML/LOGS/TP%03dB.BIN" : "ML/LOGS/TP%03dA.BIN", n)) return 0;
    int ok = 1;
    for (uint32_t o = 0; o < 0x80000 && ok; o += sizeof(tp_chunk))
    {
        for (uint32_t i = 0; i < sizeof(tp_chunk); i += 4)
            *(uint32_t *)(tp_chunk + i) = *(volatile uint32_t *)(base + o + i);
        if (FIO_WriteFile(file, tp_chunk, sizeof(tp_chunk)) != (int)sizeof(tp_chunk)) ok = 0;
    }
    FIO_CloseFile(file); file = 0;
    return ok;
}

static void test_pack(void)
{
    if (RECORDING) { NotifyBox(5000, "TEST PACK: stop recording first"); return; }
    if (armed || mt_armed) { NotifyBox(5000, "TEST PACK: another test is active"); return; }
    int n = tp_next_number();
    if (n < 0 || !tp_open("ML/LOGS/TP%03d.LOG", n)) { NotifyBox(5000, "TEST PACK: cannot create log"); return; }
    uint32_t sm = *(volatile uint32_t *)SCANMODE_ADDR;
    const char *mode = sm == 11 ? "4K" : sm == 5 ? "FHD" : sm == 13 ? "ZOOM" : sm == 1 ? "SM1" : sm == 6 ? "SM6" : "OTHER";
    NotifyBox(3000, "TEST PACK %s: 1/3 RAM snapshot (TP%03d)", mode, n);
    out("TESTPACK 1 TP%03d mode=%s scanmode=%08X res=%d fps=%d disp=%d movie=%d rec=%d lv=%d ms=%d\n",
        n, mode, sm, video_mode_resolution, video_mode_fps, lv_dispsize, is_movie_mode(),
        RECORDING_STATE, lv_5d4, get_ms_clock());
    snapshot("testpack");
    dump("hmdglob", 0x21A54, 0x80);
    dump("videomode", 0x364B4, 0x40);
    dump("pathstates", 0x13580, 0x80);
    dump("descslots", 0x18C00, 0x80);
    dump("pathtab", 0x8000, 0x800);
    tp_prop("bayerparam", 0x13610, 0x400);
    tp_prop("bayerdesc", 0x18C30, 0x400);
    tp_prop("yuvdesc", 0x18C4C, 0x400);
    tp_prop("lvpath50", 0x1367C, 0x400);
    tp_prop("mode30039", 0x12F38 + 0x0C, 0x800);
    tp_prop("p28", 0x12F38 + 0x28, 0x400);
    tp_prop("cmos10022", 0x12F38 + 0x2C, 0x8000);
    tp_prop("ife1001f", 0x12F38 + 0x30, 0x1000);
    out("SHADOWBASE %08X\n", *(volatile uint32_t *)0x9FE8);
    out("KEY2 scanmode=%08X vsize=%08X\n", *(volatile uint32_t *)SCANMODE_ADDR,
        *(volatile uint32_t *)(0x12F38 + 0x3C));
    out("DONE io_error=%d\n", io_error);
    flush_out();
    FIO_CloseFile(file); file = 0;

    NotifyBox(3000, "TEST PACK %s: 2/3 register shadow (TP%03dA/B.BIN)", mode, n);
    int sa = tp_shadow_half(n, 0), sb = tp_shadow_half(n, 1);

    int run_copy = sm == SCAN_4K && lv_dispsize == 1 && is_movie_mode();
    if (run_copy)
    {
        NotifyBox(3000, "TEST PACK 4K: 3/3 pointer copy test");
        msleep(1500);
        vt_probe(2);             /* logs CXnnn.LOG itself; may refuse */
        char res[48];
        snprintf(res, sizeof(res), "%s", status);
        snprintf(status, sizeof(status), "TP%03d 4K DONE: %s", n, res);
        NotifyBox(10000, "TEST PACK DONE TP%03d shadow %s | %s", n, sa && sb ? "ok" : "ERR", res);
    }
    else
    {
        snprintf(status, sizeof(status), "TEST PACK %s DONE (TP%03d)", mode, n);
        NotifyBox(10000, "TEST PACK DONE TP%03d (%s) shadow %s", n, mode, sa && sb ? "ok" : "ERR");
    }
}

static MENU_SELECT_FUNC(tp_select)
{
    req_tp = 1;
    tp_due = 0;
    snprintf(status, sizeof(status), "TEST PACK queued: close menu");
    NotifyBox(4000, "TEST PACK queued - close the menu");
}

static MENU_SELECT_FUNC(arm_select) { req_arm = 1; }
static MENU_SELECT_FUNC(restore_select) { req_restore = 1; }
static MENU_UPDATE_FUNC(status_update) { MENU_SET_RINFO("%s", status); }

static struct menu_entry menu[] = {
    {
        .name = "Run shift test",
        .select = arm_select,
        .update = status_update,
        .help = "4K x1 LV: press, close menu, switch 4K>1080p>4K. Measures + restores.",
        .help2 = "Moves Canon's 4K sensor window 192 px left (RAM only), then undoes it.",
    },
    {
        .name = "Run Bayer size test",
        .select = bayer_select,
        .update = status_update,
        .help = "4K x1 LV, ML RAW off: tests if the RAW path reads a RAM size table.",
        .help2 = "Shrinks RAW height 2214->2112 briefly, then restores. RAM only.",
    },
    {
        .name = "Run size-table test",
        .select = mt_select,
        .update = status_update,
        .help = "4K x1 LV: shrink 4K height 2214->2112 in Canon's RAM mode table,",
        .help2 = "then switch 4K>1080p>4K. Logs geometry, restores automatically.",
    },
    /* "Run hook probe" removed after the 2026-11-22 crash; see findings §18.
     * Only the dry run (no swap) is offered. */
    {
        .name = "Run test pack",
        .select = tp_select,
        .update = status_update,
        .help = "One press per mode: full RAM snapshot + engine shadow (+ 4K pointer copy test).",
        .help2 = "Close the menu after pressing; wait for TEST PACK DONE.",
    },
    {
        .name = "Hook dry run",
        .select = vt_select,
        .update = status_update,
        .help = "4K x1 LV: checks + pre-swap log only, NO pointer swap.",
        .help2 = "Verifies the code path before the swap is safe. Read-only.",
    },
    {
        .name = "Pointer copy test",
        .select = vtc_select,
        .update = status_update,
        .help = "4K x1 LV: point Canon's path list at an exact RAM copy for 2 s.",
        .help2 = "No ML code is called. Crash = Canon checks the pointer. Restores.",
    },
    {
        .name = "Restore now",
        .select = restore_select,
        .update = status_update,
        .help = "Manual undo (normally automatic). Then switch 4K>1080p>4K.",
        .help2 = "A power cycle also restores (RAM only).",
    },
};

static unsigned int init(void)
{
    if (!is_camera("5D4", "1.3.3")) return 1;
    menu_add("Debug", menu, COUNT(menu));
    return 0;
}

static unsigned int deinit(void)
{
    restore_words("unload");
    mt_restore("unload");
    menu_remove("Debug", menu, COUNT(menu));
    return 0;
}

MODULE_INFO_START()
    MODULE_INIT(init)
    MODULE_DEINIT(deinit)
MODULE_INFO_END()
MODULE_CBRS_START()
    MODULE_CBR(CBR_SHOOT_TASK, poll, 0)
MODULE_CBRS_END()
