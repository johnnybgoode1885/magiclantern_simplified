/* Run the actual Night Sight controller with simulated menu, shutter, card,
 * decoder and property events. No camera connection or card files needed. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { METHOD_QUICK, DRIVE_SINGLE = 0, SHOOTMODE_M = 3, GUISTATE_PLAYMENU = 1,
       PICQ_RAW = 0x4060000, AF_DONT_CHANGE = -1,
       HQ_SHOTS = 100, O_WRONLY = 1 };
enum fault {
    PASS, MENU_STUCK, BUSY, FULL, DNG_EXISTS, CR2_EXISTS, READ_ERROR, NO_SLOT,
    REJECT, NO_START, COUNTER_TIMEOUT, COUNTER_JUMP, NO_FILE, DUPLICATE, BAD_PREFIX,
    GROWING, BAD_SIZE, BAD_RAW, BAD_EOI, BAD_EXPOSURE, CHANGE_PREFIX,
    CHANGE_CARD, CHANGE_DIR, CHANGE_ISO, SWITCH_LV, OPEN_MENU, CANCEL,
    CANCEL_START, INCOMPLETE, BUFFER_STUCK, FAILURE_COUNT
};
static enum fault fault;
static struct { int raw_iso, raw_shutter, raw_aperture, job_state, focus_dist; } lens_info;
static int lv, shooting_mode, drive_mode, pic_quality, battery_level_bars;
static int sensor_cleaning, gui_state, ml_taking_pic, icu_uilock, burst_count;
static int hdrplus_running, hdrplus_cancelled, hdrplus_shots, hdrplus_later, night_active;
static int bulb, mf, mlu, half, interval, bracket, stopped, menu, posts, releases, ticks;
static int slots, saved, half_after, waited, clock_ms;
static char list[8192];
struct card_info { int file_number; };
static struct card_info card;
struct cr2_photo { int iso; };
struct photo_strip { unsigned at, bytes; };
struct photo_job {
    int method, last, tv, av, iso;
    unsigned most, count, shot;
    int when[HQ_SHOTS], later, start, up[HQ_SHOTS], enough;
    struct card_info *card;
    char dir[24], prefix[5], final[64];
    struct { struct { unsigned size; } input; unsigned start, end; } image;
    struct cr2_photo first;
    struct photo_strip strip[HQ_SHOTS];
};
struct fio_file { unsigned index; };
struct fio_dirent { unsigned reserved; };
struct file_info { int mode; char name[32]; };
static struct fio_dirent mock_dir;
static struct photo_job job;

#define MENU_SELECT_FUNC(name) void name(void *priv, int delta)
#define NotifyBox(...) ((void)0)
#define is_camera(a,b) 1
#define raw2shutter_ms(tv) 250
static int photo_stopped(void);
#define is_bulb_mode() bulb
#define is_manual_focus() mf
#define get_mlu() mlu
#define is_intervalometer_running() interval
#define is_hdr_bracketing_enabled() bracket
#define get_halfshutter_pressed() (half || (half_after && releases >= half_after && waited < 400))
#define gui_menu_shown() menu
#define display_idle() (!menu && !gui_state && fault != BUSY)
#define get_ms_clock() clock_ms
#define fio_malloc malloc
#define fio_free free
#define FIO_CloseFile(f) ((void)0)
#define FIO_RemoveFile(f) assert(0)
#include "canon_name.h"
#define FIO_CreateFile(f) (assert(canon_name(f)), stdout)
#define FIO_WriteFile(f,text,n) (memcpy(list, text, n), list[n] = 0, n)
#define job_state_ready_to_take_pic() (lens_info.job_state < 11)
#define get_shooting_card() ((fault == CHANGE_CARD && releases) ? NULL : &card)
#define get_dcim_dir() ((fault == CHANGE_DIR && releases) ? "B:/DCIM/101" : "B:/DCIM/100")
#define is_file(path) (fault == DNG_EXISTS)
#define alloc_fio_file() calloc(1, sizeof(struct fio_file))
#define FIO_FindFirstEx(path,file) (fault == READ_ERROR ? NULL : &mock_dir)
/* The folder holds the last old photo, then all saved ones. */
#define FIO_FindNextEx(d,f) (++(f)->index < (unsigned)saved + 1 + (fault == DUPLICATE && releases) + (fault == CR2_EXISTS) ? 0 : 1)
#define FIO_FindClose(d) ((void)0)
#define photo_prefix_valid(p) ((p)[0] != '/')
#define photo_close(j) ((void)0)
#define cr2_photo_info(raw,frame) ((frame)->iso = fault == BAD_EXPOSURE ? (int)(raw)->start : 100, 1)
#define photo_supported(j,p) (fault != BAD_RAW)
#define cr2_same_exposure(a,b) ((a)->iso == (b)->iso)
#define cr2_read_at(input,off,end,n) ((end)[0] = 0xff, (end)[1] = fault == BAD_EOI ? 0 : 0xd9, 1)
static int hdrplus_claim(void) { return !hdrplus_running && (hdrplus_running = 1); }
static int photo_start(int method, unsigned shots, int capture)
{
    assert(method == METHOD_QUICK && capture && shots == job.most);
    if (fault == NO_SLOT) return 0;
    posts++;
    return 1;
}
static void gui_stop_menu(void)
{
    if (fault != MENU_STUCK) menu = gui_state = 0;
    if (fault == CANCEL_START) hdrplus_cancelled = 1;
}
static int get_card_free_bytes(struct card_info *c, uint64_t *bytes)
{
    *bytes = fault == FULL ? 1 : 16ull << 30;
    return 1;
}
static struct file_info convert_fio_file_info(struct fio_file *f)
{
    struct file_info info = {0};
    const int n = f->index > (unsigned)saved && fault == DUPLICATE ? 30 + saved : 30 + (int)f->index;
    const char *prefix = fault == BAD_PREFIX && n > 30 ? "/BAD" :
        (fault == CHANGE_PREFIX && f->index > 1) || (fault == DUPLICATE && f->index > (unsigned)saved) ? "NEXT" : "ABCD";
    if (fault != NO_FILE) snprintf(info.name, sizeof(info.name), "%s%04d.CR2", prefix, n);
    return info;
}
/* A buffer of 17 shots. Three ticks of exposure, ten to save one. */
static int lens_take_picture(int wait, int af)
{
    assert(!wait && af == AF_DONT_CHANGE && !menu && !gui_state && lens_info.job_state < 11 && burst_count > 0);
    if (fault == REJECT) return -1;
    releases++;
    burst_count = 17 - (releases - saved);
    lens_info.job_state = fault == NO_START ? 0 : 11;
    ticks = 0;
    return 0;
}
static void msleep(int ms)
{
    clock_ms += ms;
    ticks++;
    if (get_halfshutter_pressed()) waited++;
    if (!releases) return;
    if (ticks == 3 && fault != INCOMPLETE) lens_info.job_state = 8;
    if (saved < releases && ++slots >= 10 && fault != COUNTER_TIMEOUT && fault != BUFFER_STUCK)
    {
        slots = 0;
        saved++;
        card.file_number += fault == COUNTER_JUMP ? 2 : 1;
        burst_count = 17 - (releases - saved);
        if (saved == releases && ticks >= 3 && fault != INCOMPLETE) lens_info.job_state = 0;
    }
    if (fault == BUFFER_STUCK) burst_count = 0;
    if (fault == CANCEL) half = 1;
    if (fault == CHANGE_ISO) lens_info.raw_iso++;
    if (fault == SWITCH_LV) lv = 1;
    if (fault == OPEN_MENU) menu = 1;
}
static int FIO_GetFileSize(const char *path, uint32_t *size)
{
    *size = fault == GROWING ? clock_ms : 500;
    return fault == BAD_SIZE;
}
static int photo_open(struct photo_job *j, int n)
{
    assert(saved == releases && n > 30 && n <= card.file_number);
    j->image.start = 10 + n;
    j->image.end = j->image.input.size = 500;
    return 1;
}

#include "hdrplus_button.h"
static int photo_stopped(void)
{
    if (night_active && (lv || (night_active == 1 && night_pressed()))) hdrplus_cancelled = 1;
    return stopped || hdrplus_cancelled;
}
enum { SHUTTER_ELECTRONIC, SHUTTER_MECHANICAL };
static int hdrplus_shutter = SHUTTER_MECHANICAL, electronic;
static const char *electronic_begin(void) { electronic++; return "Night Sight: switch to movie mode"; }
#define night_space(path, bytes) get_card_free_bytes(job->card, bytes)
#define night_written(path, bytes) ((void)0)
#include "hdrplus_capture.h"

static void reset(enum fault f)
{
    fault = f;
    card.file_number = 30;
    job = (struct photo_job){.last = 30, .most = 4, .card = &card, .dir = "B:/DCIM/100",
                             .tv = 72, .av = 32, .iso = 80};
    lens_info.raw_shutter = 72;
    lens_info.raw_aperture = 32;
    lens_info.raw_iso = 80;
    hdrplus_shots = 4;
    pic_quality = PICQ_RAW;
    shooting_mode = SHOOTMODE_M;
    mf = menu = battery_level_bars = 1;
    burst_count = 17;
    lens_info.job_state = drive_mode = sensor_cleaning = 0;
    gui_state = lv = posts = releases = ticks = 0;
    hdrplus_running = hdrplus_cancelled = night_active = hdrplus_later = 0;
    slots = saved = half_after = waited = clock_ms = 0;
    list[0] = 0;
    ml_taking_pic = icu_uilock = half = interval = bracket = bulb = mlu = stopped = 0;
}

int main(void)
{
    reset(PASS);
    night_help(NULL, 1);
    night_start(NULL, -1);
    assert(!posts);
    night_start(NULL, 1);
    night_start(NULL, 1);
    assert(posts == 1 && !releases && hdrplus_cancelled);
    assert(night_capture(&job) && !releases);
    /* The electronic shutter never ends in the mechanical one, also when it refuses. */
    assert(!electronic);
    reset(PASS);
    hdrplus_shutter = SHUTTER_ELECTRONIC;
    night_start(NULL, 1);
    assert(electronic == 1 && !posts && !releases && !hdrplus_running);
    hdrplus_shutter = SHUTTER_MECHANICAL;
#define DENY(setting) do { reset(PASS); setting; night_start(NULL, 1); assert(!posts && !releases); } while (0)
    DENY(menu = 0);
    DENY(lv = 1);
    DENY(mf = 0);
    DENY(bulb = 1);
    DENY(mlu = 1);
    DENY(drive_mode = 1);
    DENY(shooting_mode = 0);
    DENY(pic_quality = 0);
    DENY(lens_info.raw_iso = 0);
    DENY(lens_info.raw_shutter = 0);
    DENY(battery_level_bars = 0);
    DENY(interval = 1);
    DENY(bracket = 1);
    DENY(stopped = 1);
    DENY(sensor_cleaning = 1);
    DENY(half = 1);
    DENY(hdrplus_shots = 1);
    DENY(hdrplus_shots = 101);
    DENY(hdrplus_running = 1);
    reset(PASS);
    job.last = card.file_number = 9998;
    assert(night_capture(&job) && !releases);
    for (int f = 1; f < FAILURE_COUNT; f++)
    {
        reset(f);
        night_start(NULL, 1);
        if (f == NO_SLOT) assert(!posts && !hdrplus_running && !night_active);
        else { assert(posts == 1); const char *why = night_capture(&job); assert(why); if (getenv("WHY")) printf("%d %s\n", f, why); }
        /* What shows while shooting stops it. The rest shows in the files. */
        int expected = f <= REJECT || f == CANCEL_START ? 0 :
                       f == NO_FILE || f == DUPLICATE || f == BAD_PREFIX || f == GROWING || f == BAD_SIZE ||
                       f == BAD_RAW || f == BAD_EOI || f == BAD_EXPOSURE || f == CHANGE_PREFIX ||
                       f == COUNTER_TIMEOUT || f == COUNTER_JUMP ? 4 : 1;
        if (releases != expected) { printf("fault %d: %d releases\n", f, releases); return 1; }
    }
    for (int later = 0; later < 2; later++)
        for (int n = 2; n <= NIGHT_MAX; n++)
        {
            reset(PASS);
            menu = 0;
            gui_state = GUISTATE_PLAYMENU;
            hdrplus_shots = job.most = n;
            hdrplus_later = job.later = later;
            night_start(NULL, 1);
            assert(posts == 1 && !night_capture(&job));
            assert(releases == n && job.count == (unsigned)n && job.last == 30 + n);
            assert(!strcmp(job.final, later ? "B:/DCIM/100/HDR_0031.TXT" : "B:/DCIM/100/HDR_0031.DNG"));
            assert(!strcmp(job.prefix, "ABCD") && !list[0] == !later);
            for (int i = 0; i < n; i++) assert(job.strip[i].at == (unsigned)(40 + n - i));
        }
    /* A half-press keeps what there is. */
    reset(PASS);
    hdrplus_shots = job.most = 50;
    hdrplus_later = job.later = 1;
    half_after = 5;
    night_start(NULL, 1);
    assert(!night_capture(&job) && releases == 5 && job.count == 5 && job.last == 35);
    assert(!strncmp(list, "HDRPLUS 1\nshots 5\nfocus_cm 0\nshot ABCD0031.CR2 0 ", 49) && strstr(list, "\nshot ABCD0035.CR2 ") && !strstr(list, "ABCD0036"));
    /* Without the menu only on request. */
    reset(PASS);
    menu = 0;
    assert(!night_begin(1) && posts == 1 && !night_capture(&job) && releases == 4);
    puts("Night Sight menu, release gates, failure handling, 2 to 100 shots and the list for the PC passed");
    return 0;
}
