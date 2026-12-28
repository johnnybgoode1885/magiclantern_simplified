/* The menu side of the electronic Night Sight with a pretend camera and engine: what is asked for first, room on the card, keys, stop, messages.
 * lens_take_picture is not defined here: a path to the mechanical shutter would not link. cc -Wall -Wextra -fsanitize=address,undefined hdrplus_electronic.c && ./a.out */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <assert.h>
#include <setjmp.h>
#include "canon_name.h"
enum { HQ_SHOTS = 100, GUISTATE_IDLE = 0, GUISTATE_PLAYMENU = 1, PICQ_RAW = 0x4060000, CUSTOM_RECORDING_RAW = 1, CUSTOM_RECORDING_NOT_RECORDING = 0,
       MODULE_KEY_PORTABLE = 1, MODULE_KEY_PRESS_HALFSHUTTER = 1, MODULE_KEY_REC = 27 };
struct card_info { const char *drive_letter; int folder_number; } cards[2] = {{"A", 100}, {"B", 101}}, *shooting = cards;
#define CARD_A 0
#define CARD_B 1
#define ELECTRONIC_TEST
static int there[2], fail_make[2], fail_write[2], short_file[2], on, open_files, made[2], last_errno; static char have[2000], logged[4000], made_name[64];
static int movie, lv, lv_paused, lv_dispsize, video_mode_fps, video_mode_resolution, video_mode_crop, recording, custom, continuous_af_movie, pic_quality, overlays, menu, gui_state, half, clock_ms, power, tasks, no_task, logs;
#define RECORDING (recording || custom)
static struct { int raw_iso, raw_shutter, job_state; } lens_info;
static int hdrplus_shots, hdrplus_running, hdrplus_cancelled, hdrplus_closing, ml_shutdown_requested, night_active;
static uint64_t card_free; static int card_ok; static char box[200];
static int is_movie_mode(void) { return movie; }
static int raw_lv_is_enabled(void) { return overlays; }
static int gui_menu_shown(void) { return menu; }
static void gui_stop_menu(void) { menu = 0; gui_state = 0; }
static int get_halfshutter_pressed(void) { return half; }
static int get_ms_clock(void) { return clock_ms; }
static void msleep(int ms) { clock_ms += ms; }
static struct card_info *get_shooting_card(void) { return shooting; }
static int get_card_free_bytes(const struct card_info *c, uint64_t *b) { (void)c; *b = card_free; return card_ok; }
static void powersave_prohibit(void) { power++; }
static void powersave_permit(void) { power--; }
static void set_recording_custom(int s) { custom = s; }
static int module_translate_key(int key, int dest) { (void)dest; return key == 100 ? MODULE_KEY_PRESS_HALFSHUTTER : key == 101 ? MODULE_KEY_REC : key == 102 ? 40 : 0; }
static struct card_info *get_card(int i) { return &cards[i]; }
static const char *get_dcim_dir_suffix(void) { return "EOS5D"; }
static int drive(const char *p) { assert((*p == 'A' || *p == 'B') && p[1] == ':' && p[2] == '/'); return *p - 'A'; }
static int is_dir(const char *p) { const int d = drive(p); if (!there[d]) last_errno = 2; return there[d]; }
static int is_file(const char *p) { return there[drive(p)] && strstr(have, p); }
int night_errno(void) { return last_errno; }
static uint8_t stored[4096]; static size_t position, length; static int spoilt[2], reading;
static FILE *FIO_CreateFile(const char *p)
{
    on = drive(p); assert(!is_file(p) && strlen(p) < 40);
    if (!canon_name(p)) { last_errno = 16; return 0; }
    if (!there[on] || fail_make[on]) { last_errno = there[on] ? 13 : 2; return 0; }
    made[on]++; open_files++; position = length = 0; strcpy(made_name, p); return (FILE *)&open_files;
}
#define O_RDONLY 0
#define O_SYNC 0
/* Memory for the card: only from fio_malloc, never cached. Reading into any other memory went wrong on the camera and not in the emulator. */
static uint32_t dma[1024]; static int dma_out, no_dma;
static void *fio_malloc(size_t n) { assert(n == sizeof(dma) && !dma_out); if (no_dma) return 0; dma_out = 1; return dma; }
static void fio_free(void *p) { assert(p == dma && dma_out && !reading && !open_files); dma_out = 0; }
static FILE *FIO_OpenFile(const char *p, unsigned m) { (void)m; assert(!open_files && !strcmp(p, made_name)); reading = 1; position = 0; return (FILE *)&reading; }
static int FIO_ReadFile(FILE *f, void *p, size_t n) { assert(p == dma && dma_out && n == 4096 && f == (FILE *)&reading && reading && position + n <= length);
    memcpy(p, stored + position, n); if (spoilt[on]) ((uint8_t *)p)[4000] ^= 1; position += n; return n; }
static int FIO_WriteFile(FILE *f, const void *p, size_t n) { if (f == (FILE *)&logs) { assert(strlen(logged) + n < sizeof(logged)); strncat(logged, p, n); return n; } assert(f == (FILE *)&open_files && open_files == 1 && position + n <= sizeof(stored)); if (fail_write[on]) { last_errno = 28; return -1; }
    memcpy(stored + position, p, n); position += n; if (position > length) length = position; return n; }
static int FIO_GetFileSize(const char *p, uint32_t *n) { assert(!open_files && !strcmp(p, made_name)); *n = short_file[on] ? 0 : length; return 0; }
static int FIO_RemoveFile(const char *p) { assert(!reading && !open_files && !strcmp(p, made_name)); made_name[0] = 0; return 0; }
static FILE *FIO_CreateFileOrAppend(const char *n) { assert(!strcmp(n, "ML/LOGS/NIGHT.LOG")); logs++; return (FILE *)&logs; }
static void FIO_CloseFile(FILE *f) { if (f == (FILE *)&reading) reading = 0; if (f == (FILE *)&open_files) open_files--; }
static int my_fprintf(FILE *f, const char *t, ...) { va_list v; va_start(v, t); (void)f; const size_t n = strlen(logged); int len = vsnprintf(logged + n, sizeof(logged) - n, t, v); assert(len >= 0 && len < 511); va_end(v); return 1; }
static void NotifyBox(int ms, const char *f, ...) { va_list v; va_start(v, f); (void)ms; vsnprintf(box, sizeof(box), f, v); va_end(v); }
static int hdrplus_claim(void) { if (hdrplus_running) return 0; hdrplus_cancelled = 0; return hdrplus_running = 1; }
static void (*task)(void *); static void *task_arg;
static int task_create_optional(const char *n, uint32_t p, uint32_t s, void (*f)(void *), void *a) { assert(!strcmp(n, "night_run") && p == 0x19 && s == 0x2000); if (no_task) return 0; tasks++; task = f; task_arg = a; return 1; }
#include "../burst/hdrplus_button.h"
#include "../burst/hdrplus_electronic.h"
static struct night_state st; static void (*during)(void); static int ran;
static char given[64];
int night_frames(unsigned n, const char *file) { ran++; snprintf(given, sizeof(given), "%s", file); assert(!made_name[0]); assert(custom == 1 && power == 1 && !menu); st.wanted = n; if (during) during(); return st.error; }
const struct night_state *night_frames_state(void) { return &st; }
static unsigned steps_made;
uint32_t night_step(unsigned i) { return i < steps_made ? (uint32_t)('A' + i % 26) << 24 | (i * 400) : 0; }

static void good(void)
{
    movie = lv = lv_dispsize = 1; video_mode_fps = 25; video_mode_resolution = 3; pic_quality = PICQ_RAW; lens_info.raw_iso = 88; lens_info.raw_shutter = 100;
    lv_paused = video_mode_crop = recording = custom = continuous_af_movie = overlays = menu = gui_state = half = no_task = lens_info.job_state = 0;
    electronic_restart = hdrplus_running = hdrplus_closing = ml_shutdown_requested = 0; hdrplus_shots = 8; card_free = 100ull << 30; card_ok = 1; shooting = cards;
    there[0] = there[1] = 1; memset(fail_make, 0, sizeof(fail_make)); memset(fail_write, 0, sizeof(fail_write)); memset(short_file, 0, sizeof(short_file)); memset(spoilt, 0, sizeof(spoilt)); assert(!dma_out); no_dma = 0; have[0] = logged[0] = made_name[0] = given[0] = 0; made[0] = made[1] = last_errno = 0;
    memset(&st, 0, sizeof(st)); during = 0; box[0] = 0; ran = tasks = logs = 0;
}
static void run(void) { assert(!electronic_begin()); assert(tasks == 1 && hdrplus_running && electronic_active); task(task_arg); assert(!hdrplus_running && !electronic_active && !night_active && !power && !custom); }
#define NEEDS(set, text) do { good(); set; const char *w = electronic_begin(); assert(w && strstr(w, text)); assert(!tasks && !hdrplus_running && !electronic_active && strlen(w) < 60); } while (0)
static void press(void) { assert(!night_asked()); assert(hdrplus_key(100) == 0); assert(night_asked() == 1); assert(hdrplus_key(102) == 0); assert(hdrplus_key(5) == 1); st.kept = 3; st.reason = 1; strcpy(st.name, "B:/DCIM/100EOS5D/NSGT0004.MLV"); }
static void rec(void) { assert(hdrplus_key(101) == 0 && night_asked() == 1); }
static void hold(void) { half = 0; assert(!night_asked()); half = 1; assert(!night_asked()); clock_ms += 299; assert(!night_asked()); clock_ms += 1; assert(night_asked() == 1); half = 0; assert(night_asked() == 1); }
static void off(void) { hdrplus_closing = 1; assert(night_asked() == 2); hdrplus_closing = 0; ml_shutdown_requested = 1; assert(night_asked() == 2); }
static void menu_cancel(void) { hdrplus_cancelled = 1; assert(night_asked() == 1); }
static void changed(void) { card_free -= ELECTRONIC_FRAME; shooting = cards + 1; }
static void unavailable(void) { card_ok = 0; }
static void space_test(void)
{
    uint64_t left, size = 8ull * ELECTRONIC_FRAME + 4096;
    good(); card_free = ELECTRONIC_SPARE + 2 * size;
    st.kept = 8; st.bytes = size;
    run(); assert(electronic_room(cards) == 8 && electronic_room(cards+1) == 16);
    tasks = 0; run(); assert(electronic_room(cards) == 0 && ran == 2);
    assert(strstr(electronic_begin(), "room for 0") && !hdrplus_running);
    shooting = cards+1; tasks = 0; run();
    assert(electronic_room(cards+1) == 8 && electronic_room(cards) == 0);
    card_free += 3 * size;                /* replacement with a different reading */
    assert(electronic_room(cards) == 40);
    shooting = cards; tasks = 0; run();
    during = changed; tasks = 0; run();   /* property and shooting card change mid-series */
    assert(night_space("A:/", &left) && left == card_free - 2 * size);
    assert(night_space("B:/", &left) && left == card_free);
    card_free--; assert(night_space("A:/", &left) && left == card_free);
    night_written("A:/HDR_0001.DNG", 61000000);
    assert(night_space("A:/", &left) && left == card_free - 61000000);
    good(); there[0] = 0; st.bytes = size; during = unavailable; run();
    assert(!electronic_room(cards+1));
    card_ok = 1; card_free = size - 1;
    assert(night_space("B:/", &left) && !left);
    assert(night_space("A:/", &left) && left == card_free);
    good(); st.bytes = 100ull * ELECTRONIC_FRAME + 8192; hdrplus_shots = st.kept = 100;
    run(); assert(night_space("A:/", &left) && left == card_free - st.bytes);
    puts("space: stale, during, after, swap, fallback, DNG, short and 100 good");
}

int main(void)
{
    space_test();
    assert(canon_name("B:/DCIM/100EOS5D/NSGT0001.MLV") && canon_name("B:/DCIM/100EOS5D/NSGT0001.M00") && canon_name("B:/DCIM/100EOS5D/NOEXTENS") && canon_name("B:/DCIM/100EOS5D/AB CD.MLV") && canon_name("ML/LOGS/NIGHT.LOG"));
    assert(!canon_name("B:/DCIM/100EOS5D/NSGT_0001.MLV") && !canon_name("B:/DCIM/100EOS5D/NSGT0001.MLVX") && !canon_name("B:/DCIM/100EOS5D/A.B.C") && !canon_name("B:/DCIM/100EOS5DX/NSGT0001.MLV") && !canon_name("B:/LONGFOLDR/A.MLV"));
    NEEDS(movie = 0, "movie mode"); NEEDS(video_mode_fps = 24, "4K 25p"); NEEDS(video_mode_resolution = 0, "4K 25p"); NEEDS(video_mode_crop = 1, "4K 25p");
    NEEDS(lv = 0, "Live View"); NEEDS(lv_paused = 1, "Live View"); NEEDS(lv_dispsize = 5, "magnified"); NEEDS(recording = 1, "recording"); NEEDS(custom = 1, "recording");
    NEEDS(lens_info.raw_iso = 0, "fixed ISO"); NEEDS(lens_info.raw_shutter = 0, "shutter time"); NEEDS(continuous_af_movie = 1, "Servo"); NEEDS(pic_quality = 1, "quality to RAW");
    NEEDS(overlays = 1, "overlays"); NEEDS(lens_info.job_state = 1, "last photo"); NEEDS(electronic_restart = 1, "restart"); NEEDS(half = 1, "let go");
    NEEDS(hdrplus_shots = 1, "2-100"); NEEDS(hdrplus_shots = 101, "2-100"); NEEDS(card_ok = 0, "room for 0"); NEEDS(no_task = 1, "no task");
    NEEDS(card_free = (64ull << 20) + 8ull * 54780416 - 1, "room for 7"); NEEDS(card_free = 1000, "room for 0");
    good(); hdrplus_running = 1; assert(strstr(electronic_begin(), "merge is running"));
    good(); card_free = (64ull << 20) + 8ull * 54780416; st.kept = 8; strcpy(st.name, "B:/DCIM/100EOS5D/NSGT0004.MLV"); menu = 1; run(); assert(ran == 1 && logs == 1 && st.wanted == 8 && !strcmp(box, "Night Sight: 8 of 8 saved for the PC\nNSGT0004.MLV"));
    assert(strstr(logged, " steps pieces 0,0,0,0,0,0 "));
    good(); steps_made = 3; run(); assert(strstr(logged, " steps A0 B400 C800 pieces "));
    good(); steps_made = 200; hdrplus_shots = st.kept = 100;
    memset(st.bins, 255, sizeof(st.bins)); memset(st.frame_ms, 255, sizeof(st.frame_ms));
    st.piece_ms = st.piece_no = st.header_ms = st.create_ms = st.close_ms = st.align_min = st.align_max = ~0u;
    run(); steps_made = 0;
    const char *l = strstr(logged, " steps A0"), *end = strstr(logged, " pieces ");
    assert(l && end && end-l < 640 && end-l > 600 && strstr(l, " A31200 "));
    assert(strlen(end) < NIGHT_TAIL && strstr(end, " piece_ms 4294967295 piece_no 4294967295 "));
    const char *times = strstr(end, " frames_ms ");
    assert(times && strlen(times+11) == 24*11 && times[strlen(times)-1] == '\n');
    printf("100 shots, oversized steps and counters: %zu bytes, tail %zu\n", strlen(logged), strlen(end));
    good(); during = press; run(); assert(strstr(box, "3 of 8"));
    good(); during = rec; run(); good(); during = hold; run(); good(); during = menu_cancel; run(); good(); during = off; run(); assert(!box[0]);
    good(); st.error = 64; st.reason = 1; run(); assert(strstr(box, "cancelled"));
    good(); st.error = 54; st.kept = 5; strcpy(st.name, "B:/DCIM/100EOS5D/NSGT0004.MLV"); run(); assert(strstr(box, "5 of 8 saved, card full"));
    good(); st.error = 65; st.pinned = 1; run(); assert(strstr(box, "Restart the camera")); { const char *w = electronic_begin(); assert(w && strstr(w, "restart")); }
    good(); assert(!electronic_begin()); lv_dispsize = 5; task(task_arg); assert(!ran && strstr(box, "magnified") && !hdrplus_running);   /* changed in the second before the start */
    good(); assert(hdrplus_key(100) == 1 && hdrplus_key(102) == 1);   /* no series: every key is Canon's */
    /* Both cards present, Canon's photo card is A */
    good(); run(); assert(!strcmp(given, "A:/DCIM/100EOS5D/NSGT0001.MLV") && made[0] == 1 && !made[1] && !strstr(logged, "card check"));
    /* only the SD card is in, Canon's photo card still says A, and its free space is an old number */
    good(); there[0] = 0; run(); assert(!strcmp(given, "B:/DCIM/101EOS5D/NSGT0001.MLV") && !made[0] && made[1] == 1 && strstr(logged, "A:/ card check: no card, errno 2"));
    good(); shooting = &cards[1]; there[1] = 0; run(); assert(given[0] == 'A'); good(); shooting = 0; run(); assert(given[0] == 'A');
    good(); fail_make[0] = 1; run(); assert(given[0] == 'B' && strstr(logged, "NSGT0001.MLV card check: file cannot be made, errno 13"));
    good(); fail_write[0] = 1; run(); assert(given[0] == 'B' && !made_name[0] && strstr(logged, "write failed, errno 28"));
    good(); spoilt[0] = 1; run(); assert(given[0] == 'B' && !made_name[0] && strstr(logged, "came back wrong, 4096 bytes, word 1000") && strstr(logged, "NSGT0001.MLV began with 0 9e3779b1"));
    good(); short_file[0] = 1; run(); assert(given[0] == 'B' && !made_name[0] && strstr(logged, "wrong size 0"));
    NEEDS(no_dma = 1, "no card can be written"); assert(strstr(logged, "no memory"));
    NEEDS(there[0] = there[1] = 0, "no card can be written"); NEEDS(fail_make[0] = fail_make[1] = 1, "no card can be written");
    good(); strcpy(have, "A:/DCIM/100EOS5D/NSGT0001.MLV A:/DCIM/100EOS5D/NSGT0002.M00"); run(); assert(!strcmp(given, "A:/DCIM/100EOS5D/NSGT0003.MLV"));
    puts("menu side: all as expected"); return 0;
}
