#include "../../src/rom_guard_5d4.h"
/* Movie > High speed RAW clip: a short 100/119.88 fps RAW burst on the 5D4 1.3.3, saved as MLV.
 *
 * Canon's High Frame Rate standby runs at 50/60 fps and goes to 100/120 only while it records. We make the same
 * change without recording: two words in the Live View state and Canon's own event 9 (FE21F9C2, back FE21FB82).
 * Canon's per-frame RAW request (Bayer driver table entry +30, FE20B0D0) then gets our buffers instead of its fixed
 * one, so nothing is copied while the clip runs. The table is swapped for a RAM copy and put back.
 * RAM only. */
#include "dryos.h"
#include "module.h"
#include "menu.h"
#include "config.h"
#include "property.h"
#include "propvalues.h"
#include "lens.h"
#include "raw.h"
#include "shoot.h"
#include "fps.h"
#include "../raw_video/mlv_rec/mlv.h"

#ifndef HOST
#define R(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define PTR(a) ((void *)(uintptr_t)(a))
#define PUBLISH(g, rate, scan, index) ((void (*)(uint32_t, uint32_t, uint32_t, uint32_t)) 0xFE417C61)(g, rate, scan, index)
/* queued to Canon's Live View control task */
#define POST(g, event) ((uint32_t (*)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t)) 0xFE43515C)(R(g), g, event, 0, 0)
#define CANON_REQUEST(arg) ((int (*)(void *)) 0xFE20B0D1)(arg)
extern int raw_lv_is_enabled(void);
extern void *lv_raw_get_buffer(void);
struct memSuite; struct memChunk;
extern struct memSuite *shoot_malloc_suite(size_t);
extern void shoot_free_suite(struct memSuite *);
extern struct memChunk *GetFirstChunkFromSuite(struct memSuite *);
extern struct memChunk *GetNextMemoryChunk(struct memSuite *, struct memChunk *);
extern int GetSizeOfMemoryChunk(struct memChunk *);
extern void *GetMemoryAddressOfMemoryChunk(struct memChunk *);
#endif
#define T4(s) { s[0], s[1], s[2], s[3] }
#define US() ((uint32_t) get_us_clock())
#define MS() ((uint32_t) get_ms_clock())

/* Live View state, pointer in 4E68 */
enum { GMTP = 0x4E68, PATH = 0x13710, RATE = 0x124, SCAN = 0x128, REQUEST = 0x14C, INDEX = 0x2B8, READY = 0x7C0,
       MODE = 0x924, PUBLISHED = 0xF24, PENDING = 0xF28, AFBUSY = 0x124C, BLOCK = 0x12C8 };
/* full frame as Canon writes it, and the picture without the black reference: 48 columns left, 22 rows on top */
enum { PITCH = 4032, ROWS = 786, SIZE = PITCH * ROWS, STEP = (SIZE + 64 + 511) & ~511, LEFT = 84, TOP = 22,
       W = 2256, H = 764, OUT_PITCH = W * 14 / 8, 
       /* whole blocks of 4 KB, so that every write starts at a sector of the card */
       HEAD = 4096, FRAME = ((int) sizeof(mlv_vidf_hdr_t) + OUT_PITCH * H + 4095) & ~4095,
       MAX_FRAMES = 200, SLOT = 0x842C };
#define CANON_BUF  0x46201988u
#define TABLE      0xFEDE372Cu
#define SHADOW     0x40D6C000u          /* Canon's copy of the engine registers */
#define LIVE       0xD0026408u          /* channel 8 write position */
#define MAGIC      0x541FEA44u

enum { OK, E_STATE, E_SWITCH, E_RAW, E_MEMORY, E_FRAMES, E_FILE, E_BACK, E_STUCK };
static const char *const message[] = { "Clip saved", "Not ready for a clip", "Camera did not switch to high speed",
    "No RAW picture", "Not enough memory", "Frames were lost, nothing saved", "Could not save, card full?",
    "Live View did not return, leave movie mode", "Restart the camera before the next clip" };

static CONFIG_INT("hfr.clip.start", start_mode, 0);
static volatile int busy;
static int stuck;                       /* the memory may still be in use: keep it, no more clips */

static uint32_t table[18], frame[MAX_FRAMES], when[MAX_FRAMES];
static volatile uint32_t asked, armed, inside;
static uint32_t frames, capture_ms, pack_ms, save_ms, lines, clocks;

static int ram(uint32_t p) { return p >= 0x1000 && p < 0x10000000 && !(p & 3); }

static int firmware_ok(void)
{
    return R(0xFE2470AC) == GMTP && ML5D4_CHECK(0xfe417c60, 0x50c7be80u) && ML5D4_CHECK(0xfe43515c, 0x95023d78u) && R(0xFE435160) == 0x235B &&
           R(0xFEB63044) == 0xFEF24A73 && R(0xFEB67480) == 0xFEF24C08 && R(TABLE + 48) == 0xFE20B0D1;
}

/* 0 when a clip can start, else the reason for the menu */
static const char *not_ready(void)
{
    uint32_t g = R(GMTP);
    if (stuck) return message[E_STUCK];
    if (!lv || !is_movie_mode()) return "Movie mode with Live View needed.";
    if (RECORDING) return "Stop the recording first.";
    if (raw_lv_is_enabled()) return "Turn RAW video off first.";
    if (!ram(g) || !ram(R(g)) || !ram(R(g + 8)) || !ram(R(g + 12))) return "Live View is not ready.";
    if (R(g + REQUEST) != 10 && R(g + REQUEST) != 11) return "Turn on Canon's High Frame Rate first.";
    uint32_t state = R(g + 8), movie = R(g + 12);
    if (R(state + 4) != 0xFEF24A73 || R(state + 0x18) != 23 || R(movie + 4) != 0xFEF24C08 || R(movie + 0x18) != 9 ||
        R(state + 0x1C) != 6 || R(movie + 0x1C) || R(g + RATE) != R(g + REQUEST) - 10 || R(g + SCAN) != 6 || R(g + INDEX) != 2 ||
        R(g + READY) != 0x31 || R(g + MODE) != 1 || (int32_t) R(g + PENDING) > 0 || (R(g + PUBLISHED) & 3) || R(g + AFBUSY) ||
        R(g + BLOCK) || R(PATH) != 0x10003 || R(SLOT) != TABLE)
        return "Live View is busy, try again.";
    return 0;
}

static int state_is(uint32_t g, uint32_t path) { return R(PATH) == path && R(R(g + 8) + 0x1C) == 6; }

static int wait_state(uint32_t g, uint32_t path)
{
    for (uint32_t t = MS(); MS() - t < 2000; msleep(5))
        if (state_is(g, path)) return 1;
    return 0;
}

static int to_high_speed(uint32_t g)
{
    uint32_t request = R(g + REQUEST);
    /* RAW output on before the switch: Canon sets up its channel when the readout starts */
    call("lv_unpack_raw", 0);
    call("lv_set_raw_wp", 2);
    call("lv_save_raw", 1);
    R(g + RATE) = request;
    PUBLISH(g, request, R(g + SCAN), R(g + INDEX));
    POST(g, 9);
    return wait_state(g, 0x10002);
}

static int to_standby(uint32_t g, uint32_t rate)
{
    call("lv_save_raw", 0);
    for (int i = 0; i < 3; i++)
    {
        for (uint32_t t = MS(); MS() - t < 2000 && R(R(g + 8) + 0x1C) != 6; msleep(5));
        R(g + RATE) = rate;
        if (R(R(g + 8) + 0x1C) != 6) return 0;  /* leaving movie mode sets everything up again */
        POST(g, 9);
        if (wait_state(g, 0x10003)) return 1;
    }
    return 0;
}

/* Runs in Canon's task. Only the destination changes, only for Canon's fixed buffer. */
static int request(void *arg)
{
    volatile uint32_t *p = arg;
    uint32_t saved = p[0x7C / 4], i = asked;
    int mine = saved == CANON_BUF && i < armed;
    inside++;
    if (mine)
    {
        when[i] = US();
        p[0x7C / 4] = frame[i];
        asked = i + 1;
    }
    int r = CANON_REQUEST(arg);
    if (mine) p[0x7C / 4] = saved;
    inside--;
    return r;
}

static uint32_t find_frames(struct memSuite *suite)
{
    uint32_t n = 0;
    for (struct memChunk *k = GetFirstChunkFromSuite(suite); k; k = GetNextMemoryChunk(suite, k))
    {
        uint32_t a = (uint32_t)(uintptr_t) GetMemoryAddressOfMemoryChunk(k) | 0x40000000, end = a + GetSizeOfMemoryChunk(k);
        uint32_t bank = a & 0x20000000;         /* stay inside one half of the memory */
        if (a < 0x40010000 + bank) a = 0x40010000 + bank;
        if (end > 0x5FF00000 + bank) end = 0x5FF00000 + bank;
        for (a = (a + 511) & ~511u; n < MAX_FRAMES && a < end && end - a >= STEP; a += STEP) frame[n++] = a;
    }
    return n;
}

static int swap_table(uint32_t from, uint32_t to)
{
    uint32_t old = cli();
    int ok = R(SLOT) == from;
    if (ok) R(SLOT) = to;
    sei(old);
    return ok;
}

/* The buffers are free again when the channel has stayed in Canon's own buffer for 50 ms. */
static int channel_back(void)
{
    uint32_t t = US(), quiet = t, base = CANON_BUF & 0x3FFFFFFF;
    while (US() - t < 500000)
    {
        uint32_t p = R(LIVE) & 0x3FFFFFFF;
        if (inside || p < base || p > base + SIZE || ((R(SHADOW + 0x26408) ^ CANON_BUF) & 0x3FFFFFFF)) quiet = US();
        if (US() - quiet >= 50000) return 1;
        msleep(1);
    }
    return 0;
}

static int capture(void)
{
    uint32_t mine = (uint32_t)(uintptr_t) table, n = frames;
    for (uint32_t i = 0; i < n; i++)
        R(frame[i]) = R(frame[i] + (SIZE / 2 & ~3)) = R(frame[i] + SIZE - 4) = R(frame[i] + SIZE) = MAGIC;
    for (int i = 0; i < 18; i++) table[i] = R(TABLE + 4 * i);
    table[12] = (uint32_t)(uintptr_t) request;
    asked = 0;
    armed = n;
    if (!swap_table(TABLE, mine)) { armed = 0; return E_STATE; }
    uint32_t t = MS();
    while (asked < n && MS() - t < n * 10 + 300 && R(SLOT) == mine && lv) msleep(2);
    msleep(30);                         /* the last frame is still being written */
    capture_ms = MS() - t;
    armed = 0;
    int ours = swap_table(mine, TABLE) || R(SLOT) == TABLE;
    if (!ours || !channel_back()) { stuck = 1; return E_STUCK; }
    if (asked != n) return E_FRAMES;
    for (uint32_t i = 0; i < n; i++)
    {
        if (R(frame[i]) == MAGIC || R(frame[i] + (SIZE / 2 & ~3)) == MAGIC || R(frame[i] + SIZE - 4) == MAGIC ||
            R(frame[i] + SIZE) != MAGIC) return E_FRAMES;
        if (i && when[i] - when[i - 1] > 15000) return E_FRAMES;
    }
    return OK;
}

static void copy_row(uint32_t dst, uint32_t src)
{
#ifdef HOST
    memcpy(PTR(dst), PTR(src), OUT_PITCH);
#else
    uint32_t n = OUT_PITCH / 32;
    asm volatile(
        "1: ldmia %1!, {r3-r6, r8-r10, r12}\n"
        "   stmia %0!, {r3-r6, r8-r10, r12}\n"
        "   subs %2, %2, #1\n"
        "   bne 1b\n"
        "   ldmia %1!, {r3-r5}\n"       /* 3948 = 123 * 32 + 12 */
        "   stmia %0!, {r3-r5}\n"
        : "+r"(dst), "+r"(src), "+r"(n) : : "r3", "r4", "r5", "r6", "r8", "r9", "r10", "r12", "cc", "memory");
#endif
}

/* Cuts the black reference and puts MLV headers in front, in place. Frames that lie next to each other in memory
 * become one piece for the card. Everything moves towards lower addresses. */
static uint32_t piece[MAX_FRAMES], piece_size[MAX_FRAMES];
static uint32_t pack(void)
{
    uint32_t pieces = 0, to = 0, t = MS();
    for (uint32_t i = 0; i < frames; i++)
    {
        if (!i || frame[i] != frame[i - 1] + STEP) { piece[pieces] = to = frame[i]; piece_size[pieces++] = 0; }
        for (int y = 0; y < H; y++)
            copy_row(to + sizeof(mlv_vidf_hdr_t) + y * OUT_PITCH, frame[i] + (TOP + y) * PITCH + LEFT);
        mlv_vidf_hdr_t h = { .blockType = T4("VIDF"), .blockSize = FRAME, .timestamp = 1000 + when[i] - when[0], .frameNumber = i };
        memcpy(PTR(to), &h, sizeof(h));
        to += FRAME;
        piece_size[pieces - 1] += FRAME;
        if (!(i & 7)) msleep(10);
    }
    pack_ms = MS() - t;
    return pieces;
}

static uint32_t file_header(uint8_t *b)
{
    /* same values as ML's RAW video for this camera. Only the size and the 3x5 grouping differ; the grouping comes from
     * the picture size */
    static const int32_t matrix[18] = { 6446, 10000, -366, 10000, -864, 10000, -4436, 10000, 12204, 10000, 2513, 10000,
                                        -952, 10000, 2496, 10000, 6348, 10000 };
    int fast = lines && clocks && 50000000 / (lines * clocks) > 110;
    uint8_t *p = b;
    mlv_file_hdr_t file = { .fileMagic = T4("MLVI"), .blockSize = sizeof(file), .versionString = "v2.0", .fileGuid = US(), .fileCount = 1,
        .videoClass = 1, .videoFrameCount = frames, .sourceFpsNom = fast ? 120000 : 100, .sourceFpsDenom = fast ? 1001 : 1 };
    memcpy(p, &file, sizeof(file)); p += sizeof(file);

    int32_t raw[40] = { 1, 0, H, W, OUT_PITCH, OUT_PITCH * H, 14, 2048, 16383, 0, 0, W, H, 0, 0, H, W, 0, 1, 0x02010100, 21 };
    memcpy(raw + 21, matrix, sizeof(matrix));
    raw[39] = 1100;
    struct { mlv_hdr_t h; uint16_t w, hh; } __attribute__((packed)) rawi = { { T4("RAWI"), 180, 1 }, W, H };
    memcpy(p, &rawi, 20); memcpy(p + 20, raw, 160); p += 180;

    struct { mlv_hdr_t h; uint16_t v[4]; uint8_t bin[4]; int16_t off[2]; } __attribute__((packed)) rawc =
        { { T4("RAWC"), 32, 2 }, { 6720, 4480, 100, 0 }, { 3, 0, 5, 0 }, { 0, 0 } };
    memcpy(p, &rawc, 32); p += 32;

    mlv_idnt_hdr_t idnt = { .blockType = T4("IDNT"), .blockSize = sizeof(idnt), .timestamp = 3, .cameraModel = camera_model_id };
    memcpy(idnt.cameraName, camera_model, 32);
    memcpy(idnt.cameraSerial, camera_serial, 32);
    memcpy(p, &idnt, sizeof(idnt)); p += sizeof(idnt);

    mlv_expo_hdr_t expo = { .blockType = T4("EXPO"), .blockSize = sizeof(expo), .timestamp = 4, .isoMode = !lens_info.iso,
        .isoValue = lens_info.iso ? lens_info.iso : lens_info.iso_auto, .isoAnalog = lens_info.iso_analog_raw,
        .digitalGain = lens_info.iso_digital_ev };
    int x1000 = get_current_shutter_reciprocal_x1000();
    if (x1000 > 0) expo.shutterValue = 1000000000u / x1000;
    memcpy(p, &expo, sizeof(expo)); p += sizeof(expo);

    mlv_wbal_hdr_t wbal = { .blockType = T4("WBAL"), .blockSize = sizeof(wbal), .timestamp = 5, .wb_mode = lens_info.wb_mode,
        .kelvin = lens_info.kelvin, .wbgain_r = lens_info.WBGain_R, .wbgain_g = lens_info.WBGain_G, .wbgain_b = lens_info.WBGain_B,
        .wbs_gm = lens_info.wbs_gm, .wbs_ba = lens_info.wbs_ba };
    memcpy(p, &wbal, sizeof(wbal)); p += sizeof(wbal);
    mlv_hdr_t pad = { T4("NULL"), HEAD - (p - b), 6 };
    memcpy(p, &pad, sizeof(pad));
    return HEAD;
}

static int save(void)
{
    static uint8_t head[HEAD] __attribute__((aligned(64)));
    static char name[64], pattern[64];
    uint32_t t = MS(), pieces = pack(), size = file_header(head), done = 0;
    snprintf(pattern, sizeof(pattern), "%s/HFR_%%04d.MLV", get_dcim_dir());
    get_numbered_file_name(pattern, 9999, name, sizeof(name));
    t = MS();
    FILE *f = FIO_CreateFile(name);
    if (!f) return E_FILE;
    int ok = FIO_WriteFile(f, head, size) == (int) size;
    for (uint32_t i = 0; ok && i < pieces; i++)
    {
        NotifyBox(10000, "Saving clip %d%%", done * 100 / frames);
        ok = FIO_WriteFile(f, PTR(piece[i]), piece_size[i]) == (int) piece_size[i];
        done += piece_size[i] / FRAME;
    }
    FIO_CloseFile(f);
    save_ms = MS() - t;
    if (!ok) FIO_RemoveFile(name);
    return ok ? OK : E_FILE;
}

static int clip(void)
{
    if (not_ready()) return E_STATE;
    uint32_t g = R(GMTP), rate = R(g + RATE);
    int why = OK;
    struct memSuite *suite = 0;
    frames = capture_ms = pack_ms = save_ms = 0;
    if (!to_high_speed(g)) why = E_SWITCH;
    if (!why)
    {
        uint32_t t = MS(), p = R(LIVE);
        lines = R(0x47BF0); clocks = R(0x47BF4);
        msleep(200);
        while (MS() - t < 700 && R(LIVE) == p) msleep(1);
        if (R(LIVE) == p || R(SHADOW + 0x26410) != ((ROWS - 1) << 16 | PITCH) || R(0x9FE8) != SHADOW ||
            (uint32_t)(uintptr_t) lv_raw_get_buffer() != CANON_BUF || ((R(SHADOW + 0x26408) ^ CANON_BUF) & 0x3FFFFFFF)) why = E_RAW;
    }
    if (!why && !(suite = shoot_malloc_suite(0))) why = E_MEMORY;
    if (!why && (frames = find_frames(suite)) < 20) why = E_MEMORY;
    if (!why) why = capture();
#ifndef SAVE_IN_STANDBY
    if (!why) why = save();
    if (suite && !stuck) shoot_free_suite(suite);
#endif
    int back = to_standby(g, rate);
#ifdef SAVE_IN_STANDBY
    if (!why) why = save();
    if (suite && !stuck) shoot_free_suite(suite);
#endif
    return !back && why != E_STUCK ? E_BACK : why;
}

static void clip_task(void *unused)
{
    gui_stop_menu();
    for (uint32_t t = MS(); gui_menu_shown() && MS() - t < 3000; msleep(50));
    msleep(500);
    if (start_mode == 1)
        for (int s = 3; s; s--) { NotifyBox(1000, "Clip in %d", s); msleep(1000); }
    if (start_mode == 2)
    {
        NotifyBox(30000, "Half-press the shutter to start");
        uint32_t t = MS();
        while (!get_halfshutter_pressed() && MS() - t < 30000 && lv) msleep(10);
        if (!get_halfshutter_pressed()) { NotifyBox(2000, "Clip cancelled"); busy = 0; return; }
    }
    NotifyBoxHide();
    gui_uilock(UILOCK_EVERYTHING);
    int why = clip();
    gui_uilock(UILOCK_NONE);
    if (why && why != E_BACK) frames = 0;
    if (why) NotifyBox(5000, "%s", message[why]);
    else NotifyBox(5000, "Clip saved, %d frames in %d s", frames, (pack_ms + save_ms + 500) / 1000);
    busy = 0;
}

int hfr_clip_run(void)
{
    if (busy || not_ready()) return 0;
    unsigned irq = cli();
    if (busy) { sei(irq); return 0; }
    busy = 1;
    sei(irq);
#ifdef HOST
    task_create("hfr_clip", 0x1C, 0x2000, clip_task, 0);
#else
    if (task_create("hfr_clip", 0x1C, 0x2000, clip_task, 0) & 1) {
        busy = 0;
        return 0;
    }
#endif
    return 1;
}

static MENU_SELECT_FUNC(clip_select)
{
    hfr_clip_run();
}

static MENU_UPDATE_FUNC(clip_update)
{
    const char *why = busy ? "Clip running." : not_ready();
    if (frames) MENU_SET_VALUE("%d frames", frames);
    if (frames) MENU_SET_HELP("Last clip: %d ms, packed in %d ms, saved in %d ms.", capture_ms, pack_ms, save_ms);
    if (why) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "%s", why);
    else if (pic_quality != PICQ_RAW) MENU_SET_WARNING(MENU_WARN_ADVICE, "Only 0.4 s. Set photo quality to RAW only for 1.4 s.");
}

static struct menu_entry hfr_clip_menu[] =
{
    {
        .name    = "High speed RAW clip",
        .select  = clip_select,
        .update  = clip_update,
        .help    = "Press SET: up to 1.4 s of RAW at 100 or 119.88 fps, no sound.",
        .help2   = "Canon's High Frame Rate must be on. Saving takes a while.",
        .children = (struct menu_entry[]) {
            {
                .name    = "Record clip",
                .select  = clip_select,
                .update  = clip_update,
                .help    = "Records into memory, then saves one MLV file.",
            },
            {
                .name    = "Start",
                .priv    = &start_mode,
                .max     = 2,
                .choices = CHOICES("At once", "After 3 seconds", "Half-press"),
                .help    = "When the clip starts after you press SET.",
            },
            MENU_EOL,
        },
    },
};

static unsigned int hfr_clip_init(void)
{
    if (!is_camera("5D4", "1.3.3") || !firmware_ok()) return 1;
    menu_add("Movie", hfr_clip_menu, COUNT(hfr_clip_menu));
    return 0;
}

static unsigned int hfr_clip_deinit(void)
{
    if (busy) return 1;
    menu_remove("Movie", hfr_clip_menu, COUNT(hfr_clip_menu));
    return 0;
}

MODULE_INFO_START()
    MODULE_INIT(hfr_clip_init)
    MODULE_DEINIT(hfr_clip_deinit)
MODULE_INFO_END()

MODULE_CONFIGS_START()
    MODULE_CONFIG(start_mode)
MODULE_CONFIGS_END()
