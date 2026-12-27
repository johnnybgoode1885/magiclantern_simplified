#include "../../src/rom_guard_5d4.h"
#ifndef MCP_HOST
#include "mcp_priv.h"
#include "dryos.h"
#include "module.h"
#include "menu.h"
#include "ptp.h"
#include "propvalues.h"
#include "property.h"
#include "shoot.h"
#include "lens.h"
#include "config.h"
#include "fio-ml.h"
#include "mem.h"
#include "timer.h"
#include "version.h"
#include "focus.h"
#include "powersave.h"
#include "vram.h"
#include "raw.h"
#include "picstyle.h"
#include "ml-cbr.h"

extern int lv_paused;
extern volatile int video_mode_fps_x1000;

static int writes_unlocked;
static int profile;
static int display_enabled = 1;

int plat_now_ms(void) { return get_ms_clock(); }

/* Matches CONFIG_TASK_ATTR_STRUCT_V4 in platform/5D4.133/internals.h. */
struct mcp_task_attr {
    uint32_t state;
    uint32_t pri;
    uint32_t unknown_0b;
    uint32_t entry;
    uint32_t args;
    uint32_t wait_id;
    uint32_t flags;
    uint32_t stack;
    uint32_t size;
    uint32_t used;
    uint32_t unknown_01;
    uint32_t unknown_02;
    void *context;
    char *name;
};
extern int get_task_info_by_id(int, int, void *);
extern unsigned int task_max;

/* rawusb.mo is optional: a weak import is 0 when that module is not loaded. */
#include "../rawusb/rawusb.h"
extern unsigned rawusb_assert_count(void) __attribute__((weak));
extern uint32_t rawusb_crc32(const uint8_t *data, unsigned int size) __attribute__((weak));
extern int rawusb_apply(const uint8_t *data, unsigned size, uint32_t page) __attribute__((weak));
static struct {
    char tag[8];
    unsigned (*volatile asserts)(void);
    uint32_t (*volatile crc)(const uint8_t *, unsigned int);
    int (*volatile apply)(const uint8_t *, unsigned, uint32_t);
} rawusb = { "RAWUSB", rawusb_assert_count, rawusb_crc32, rawusb_apply };
int plat_rawusb_ready(void) { return rawusb.crc && rawusb.apply; }
uint32_t plat_rawusb_crc(const uint8_t *data, uint32_t len) { return rawusb.crc(data, len); }
int plat_rawusb_apply(const uint8_t *data, uint32_t len, uint32_t page) { return rawusb.apply(data, len, page); }
char plat_ml_drive(void)
{
    struct card_info *card = get_ml_card();
    return card && card->drive_letter ? card->drive_letter[0] : 0;
}
extern volatile uint32_t ml_5d4_crash_count;
void plat_fault_counts(int *canon, int *ml)
{
    unsigned (*asserts)(void) = rawusb.asserts;
    *canon = asserts ? (int)asserts() : -1;
    *ml = (int)ml_5d4_crash_count;
}

int plat_task_max(void)
{
    if (task_max < 1 || task_max > 512) return -1;
    return (int)task_max;
}

int plat_aperture_range(int *min, int *max)
{
    if (!lens_info.raw_aperture_min || lens_info.raw_aperture_max < lens_info.raw_aperture_min) return -1;
    *min = lens_info.raw_aperture_min;
    *max = lens_info.raw_aperture_max;
    return 0;
}

/* 0xf57ff06f is ISB, which this compiler target does not name.
 * Main CPU load. Canon's idle loop sleeps with WFI, which stops the cycle counter, so the cycles counted
 * between two calls are the busy time. The clock is 266 MHz (measured). The counter wraps after 16 s. */
#define CPU_MHZ 266u
static uint32_t cpu_cycles(void)
{
    uint32_t v;
    __asm__ volatile(".word 0xf57ff06f\n mrc p15, 0, %0, c9, c13, 0" : "=r"(v));
    return v;
}
static void cpu_counter_on(void)
{
    uint32_t v;
    __asm__ volatile("mrc p15, 0, %0, c9, c12, 0" : "=r"(v));
    v = (v | 1u) & ~8u;             /* on, every cycle */
    __asm__ volatile("mcr p15, 0, %0, c9, c12, 0\n mcr p15, 0, %1, c9, c12, 1\n .word 0xf57ff06f"
                     : : "r"(v), "r"(0x80000000u));
}
int plat_cpu_percent(int *percent)
{
    static uint32_t cycles, us;
    static int started;
    uint32_t c, t, busy, passed;
    cpu_counter_on();
    c = cpu_cycles();
    t = (uint32_t)get_us_clock();
    busy = c - cycles;
    passed = t - us;
    if (!started || passed < 100000 || passed > 15000000) {
        if (started && passed < 100000) return -1;
        started = 1; cycles = c; us = t;
        return -1;
    }
    cycles = c; us = t;
    busy /= CPU_MHZ;                /* microseconds */
    *percent = busy >= passed ? 100 : (int)(busy / (passed / 100u));
    return 0;
}

int plat_task_at(int id, char *name, int ncap, uint32_t *pri, uint32_t *state, uint32_t *wait_id)
{
    struct mcp_task_attr attr;
    int i, n = 0;
    if (id < 1 || plat_task_max() < id) return -1;
    memset(&attr, 0, sizeof(attr));
    if (get_task_info_by_id(1, id, &attr) != 0 || !name || ncap < 2) return -1;
    name[0] = 0;
    if (attr.name) {
        for (i = 0; n + 1 < ncap && i < 31; i++) {
            unsigned char c = (unsigned char)attr.name[i];
            if (c == 0) break;
            if (c < 32 || c > 126) break;
            name[n++] = (char)c;
        }
    }
    name[n] = 0;
    if (!name[0]) {
        name[0] = '?';
        name[1] = 0;
    }
    if (pri) *pri = attr.pri;
    if (state) *state = attr.state;
    if (wait_id) *wait_id = attr.wait_id;
    return 0;
}

static uint32_t media_bump;

void mcp_media_bump(void) { media_bump++; }

uint32_t plat_unix_time(void)
{
    struct tm now;
    int year, month, day, y, m;
    uint32_t days = 0;
    static const int mdays[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
    LoadCalendarFromRTC(&now);
    year = now.tm_year + 1900;
    month = now.tm_mon;
    day = now.tm_mday;
    if (year < 2020 || month < 0 || month > 11 || day < 1) return 0;
    for (y = 1970; y < year; y++) {
        days += 365;
        if ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0) days++;
    }
    for (m = 0; m < month; m++) {
        days += (uint32_t)mdays[m];
        if (m == 1 && ((year % 4 == 0 && year % 100 != 0) || year % 400 == 0)) days++;
    }
    days += (uint32_t)(day - 1);
    return days * 86400u + (uint32_t)now.tm_hour * 3600u + (uint32_t)now.tm_min * 60u + (uint32_t)now.tm_sec;
}

void plat_identity(char *model, int mcap, char *serial, int scap, char *fw, int fcap,
                   char *mlver, int mlcap, char *build, int bcap, char *boot, int bootcap)
{
    static char boot_once[32];
    mcp_out o;
    strncpy(model, camera_model[0] ? camera_model : "5D4", (size_t)mcap - 1);
    model[mcap-1] = 0;
    strncpy(serial, camera_serial, (size_t)scap - 1);
    serial[scap-1] = 0;
    strncpy(fw, firmware_version[0] ? firmware_version : "1.3.3", (size_t)fcap - 1);
    fw[fcap-1] = 0;
    strncpy(mlver, build_version, (size_t)mlcap - 1);
    mlver[mlcap-1] = 0;
    strncpy(build, build_id, (size_t)bcap - 1);
    build[bcap-1] = 0;
    if (!boot_once[0]) {
        mcp_out_init(&o, boot_once, sizeof(boot_once));
        mcp_puts(&o, "boot-");
        mcp_put_i32(&o, get_seconds_clock());
        mcp_putc(&o, '-');
        mcp_put_u32(&o, (uint32_t)get_ms_clock() ^ 0x5d4u);
    }
    strncpy(boot, boot_once, (size_t)bootcap - 1);
    boot[bootcap - 1] = 0;
}

void plat_state(char *conn, char *mode, char *lvst, char *activity, char *power, int *revision, int *sample_ms)
{
    strcpy(conn, mcp_lease_active ? "ml_ready" : "ptp_ready");
    strcpy(mode, is_movie_mode() ? "video" : "photo");
    strcpy(lvst, lv ? "on" : "off");
    strcpy(activity, RECORDING ? "recording" : "idle");
    strcpy(power, "unknown");
    *revision = mcp_state_revision;
    *sample_ms = get_ms_clock();
}

int plat_is_recording(void) { return RECORDING; }
int plat_raw_standby_ending(void)
{
    int busy = 0;
    ml_notify_cbr("raw_standby_end", &busy);    /* mlv_lite answers; nobody does in older builds */
    return busy;
}
int plat_lv_on(void) { return lv; }
/* The property is a code, not a level. Canon turns it into its battery picture at FE451800:
 * 2 full (70 % and up), 4 from 50 %, 1 from 20 %, 0 and 5 low, 3 and 6 empty. */
int plat_battery_bars(int *bars)
{
    static const char level[] = {1, 2, 4, 0, 3, 1, 0};
    if ((unsigned)battery_level_bars >= sizeof(level)) return -1;
    *bars = level[battery_level_bars];
    return 0;
}
int plat_photo_job(void) { return (int)lens_info.job_state; }
int plat_battery_percent(int *pct) { (void)pct; return -1; }
int plat_efic_temp(int *raw) { *raw = efic_temp; return 0; }
int plat_efic_temp_c(int *celsius)
{
    /* 5D4.133 has no validated EFIC_CELSIUS conversion in consts.h. */
    (void)celsius;
    return -1;
}
extern int ml_5d4_recovery_request(void);
int plat_restart(void)
{
    if (RECORDING) return -2;
    return ml_5d4_recovery_request() ? 0 : -1;
}
int plat_shutter_lines(int sw1, int sw2, int hold_ms)
{
    if (hold_ms < 0) hold_ms = 0;
    if (hold_ms > 5000) hold_ms = 5000;
    if (sw1) SW1(1, 0); else SW1(0, 0);
    if (sw2) SW2(1, 0); else SW2(0, 0);
    if (hold_ms) msleep(hold_ms);
    /* Pulse semantics: always release after hold (or immediately if hold_ms==0). */
    SW2(0, 0);
    SW1(0, 0);
    return 0;
}
int plat_lens_focal_mm(int *mm)
{
    if (!mm || !lens_info.focal_len || lens_info.focal_len > 1000) return -1;
    *mm = (int)lens_info.focal_len;
    return 0;
}
int plat_lens_focus_cm(int *cm)
{
    if (!cm || !lens_info.focus_dist) return -1;
    *cm = (int)lens_info.focus_dist;
    return 0;
}
int plat_shutter_count(int *count)
{
    if (!count) return -1;
    *count = shutter_count;
    return 0;
}
/* On the 5D4 the second PROP_SHUTTER_COUNTER word is below the first, so it
 * is not "shutter plus Live View actuations". */
int plat_shutter_count_lv(int *count)
{
    (void)count;
    return -1;
}
/* On the 5D4 Canon republishes PROP_SHUTTER_COUNTER late (unchanged across a
 * shot and minutes after it, then behind the shots taken), so the counter
 * cannot confirm one capture. */
int plat_shutter_count_per_shot(void) { return 0; }
int plat_remaining_shots(int *count)
{
    if (!count || avail_shot < 0) return -1;
    *count = avail_shot;
    return 0;
}
int plat_shooting_free(uint64_t *bytes)
{
    struct card_info *card = get_shooting_card();
    if (!card || !bytes || !get_card_free_bytes(card, bytes)) return -1;
    return 0;
}
int plat_free_mem(void) { return GetFreeMemForMalloc(); }

/* Same window lj_shoot_available reads (fhd_lj.h). Context word at 0x5160,
 * busy at ctx+0x264, manager at ctx+0x80, free bytes at manager+16. */
#define SHOOT_CTX_PTR 0x00005160u

static int shoot_ptr_ok(uint32_t a, uint32_t size)
{
    uint32_t p = a & 0x3fffffffu;
    return (a & 0x80000003u) == 0 && p >= 0x10000u && p <= 0x40000000u - size;
}

static uint32_t shoot_word(uint32_t a)
{
    return *(volatile uint32_t *)(uintptr_t)a;
}

void plat_shoot_pool(uint32_t *free_bytes, const char **reason, int *quality)
{
    uint32_t ctx, mgr, bytes;
    if (quality) *quality = pic_quality;
    if (reason) *reason = "unsupported model";
    if (!is_camera("5D4", "1.3.3")) return;
    ctx = shoot_word(SHOOT_CTX_PTR);
    if (!(shoot_ptr_ok(ctx, 0x268u) && ctx < 0x04000000u)) {
        if (reason) *reason = "invalid";
        return;
    }
    if (shoot_word(ctx + 0x264u)) {
        if (reason) *reason = "busy";
        return;
    }
    mgr = shoot_word(ctx + 0x80u);
    if (mgr >= 0x04000000u || !shoot_ptr_ok(mgr, 20u)) {
        if (reason) *reason = "invalid";
        return;
    }
    bytes = shoot_word(mgr + 16u);
    if (bytes > 0x40000000u) {
        if (reason) *reason = "invalid";
        return;
    }
    if (free_bytes) *free_bytes = bytes;
    if (reason) *reason = NULL;
}

int plat_writes_unlocked(void) { return writes_unlocked; }
void plat_set_writes_unlocked(int on) { writes_unlocked = on; }
int plat_profile(void) { return profile; }
void plat_set_profile(int p) { profile = p; }
int plat_read_grant_key(uint8_t *dst)
{
    char path[] = "B:" MCP_GRANT_KEY_PATH;
    path[0] = plat_drive_letter("sd");
    FILE *file = FIO_OpenFile(path, O_RDONLY | O_SYNC);
    if (!file) return -1;
    /* One open and one read. An extra byte distinguishes oversized files. */
    uint8_t *buf = fio_malloc(MCP_GRANT_KEY_SIZE + 1);
    int n = -1;
    if (buf) {
        n = FIO_ReadFile(file, buf, MCP_GRANT_KEY_SIZE + 1);
        if (n == MCP_GRANT_KEY_SIZE) memcpy(dst, buf, MCP_GRANT_KEY_SIZE);
        volatile uint8_t *wipe = buf;
        for (unsigned i = 0; i <= MCP_GRANT_KEY_SIZE; i++) wipe[i] = 0;
        fio_free(buf);
    }
    FIO_CloseFile(file);
    return n;
}

static const char *drive_of(const char *volume)
{
    struct card_info *c;
    if (strcmp(volume, "cf") == 0) c = get_card(0);
    else c = get_card(1);
    if (c && c->drive_letter) return c->drive_letter;
    return strcmp(volume, "cf") == 0 ? "A" : "B";
}

int plat_fs_present(const char *volume)
{
    char root[8];
    const char *d = drive_of(volume);
    root[0] = d[0]; root[1] = ':'; root[2] = '/'; root[3] = 0;
    return is_dir(root);
}

char plat_drive_letter(const char *volume)
{
    const char *d = drive_of(volume);
    return d && d[0] ? d[0] : (strcmp(volume, "cf") == 0 ? 'A' : 'B');
}

int plat_fs_space(const char *volume, uint64_t *free_bytes, uint64_t *total_bytes, int *writable, uint32_t *generation)
{
    struct card_info *c = strcmp(volume, "cf") == 0 ? get_card(0) : get_card(1);
    uint64_t bytes = 0;
    static int last_cf = -1, last_sd = -1;
    static uint32_t gen_cf = 1, gen_sd = 1;
    int present = plat_fs_present(volume);
    *total_bytes = 0;
    *writable = present ? -1 : 0;
    if (strcmp(volume, "cf") == 0) {
        if (last_cf != present) { gen_cf++; last_cf = present; }
        *generation = gen_cf + media_bump;
    } else {
        if (last_sd != present) { gen_sd++; last_sd = present; }
        *generation = gen_sd + media_bump;
    }
    if (c && get_card_free_bytes(c, &bytes)) *free_bytes = bytes;
    else *free_bytes = ~(uint64_t)0;
    return 0;
}

static int file_size32(const char *native, uint32_t *size)
{
    uint64_t sz64 = 0;
    if (!native || !size) return -1;
    if (FIO_GetFileSize64(native, &sz64) != 0) return -1;
    if (sz64 > 0xffffffffULL) return -2;
    *size = (uint32_t)sz64;
    return 0;
}

/* The 5D4 fio_file timestamp offset is unverified (that word holds the file
 * size), so modification times are reported as unknown. */
int plat_fs_stat(const char *native, int *isdir, uint32_t *size, uint32_t *mtime, uint32_t *attr)
{
    uint32_t sz = 0;
    int src;
    if (is_dir(native)) {
        *isdir = 1; *size = 0; *mtime = 0; *attr = 0x10;
        return 0;
    }
    src = file_size32(native, &sz);
    if (src == -2) return -2;
    if (src < 0 && !is_file(native)) return -1;
    if (src < 0 && file_size32(native, &sz) == -2) return -2;
    *isdir = 0;
    *size = sz;
    *mtime = 0;
    *attr = 0x20;
    return 0;
}

int plat_fs_walk(const char *native, int start, int limit, int ncap, int budget,
                 mcp_entry_fn visit, void *ctx, int *has_more, int *walked)
{
    struct fio_file *file;
    struct fio_dirent *dir;
    int seen = 0, filled = 0;
    if (has_more) *has_more = 0;
    if (walked) *walked = 0;
    if (start < 0 || limit < 1 || !visit || ncap < 2) return -1;
    file = alloc_fio_file();
    if (!file) return -1;
    dir = FIO_FindFirstEx(native, file);
    if (!dir || IS_ERROR(dir)) {
        plat_free(file);
        return 0;
    }
    do {
        struct file_info info = convert_fio_file_info(file);
        int di;
        uint32_t sz, mt;
        /* An empty directory yields one entry with an empty name. */
        if (!info.name[0] ||
            (info.name[0] == '.' && (info.name[1] == 0 || (info.name[1] == '.' && info.name[2] == 0))))
            continue;
        if (seen < start) {
            seen++;
            continue;
        }
        if (filled >= limit || (budget && seen - start >= budget)) {
            if (has_more) *has_more = 1;
            break;
        }
        if ((int)strlen(info.name) >= ncap) {
            /* Skip overlong names. walked still counts them so the next page advances. */
            seen++;
            continue;
        }
        di = (info.mode & 0x10) ? 1 : 0;
        sz = info.size;
        mt = 0;
        if (!di) {
            char child[128];
            uint32_t fsz = 0;
            int n = 0, k = 0;
            while (native[n] && n + 1 < (int)sizeof(child)) { child[n] = native[n]; n++; }
            if (n > 0 && child[n - 1] != '/' && n + 1 < (int)sizeof(child)) child[n++] = '/';
            while (info.name[k] && n + 1 < (int)sizeof(child)) child[n++] = info.name[k++];
            child[n] = 0;
            if (n < 127) {
                int src = file_size32(child, &fsz);
                if (src == 0) sz = fsz;
            }
        }
        visit(ctx, info.name, di, sz, mt);
        filled++;
        seen++;
    } while (FIO_FindNextEx(dir, file) == 0);
    FIO_FindClose(dir);
    plat_free(file);
    if (walked) *walked = seen > start ? seen - start : 0;
    return filled;
}

int plat_fs_list(const char *native, int index, char *name, int ncap, int *isdir, uint32_t *size, uint32_t *mtime)
{
    int di = 0;
    uint32_t sz = 0, mt = 0;
    int more = 0, walked = 0;
    int n = plat_fs_list_page(native, index, 1, name, ncap, &di, &sz, &mt, &more, &walked);
    (void)more;
    if (n < 0) return -1;
    /* An overlong name at this index must not return the next entry. */
    if (walked != 1 || n != 1) return n == 0 && walked == 0 ? 0 : -1;
    if (n == 0) return 0;
    if (isdir) *isdir = di;
    if (size) *size = sz;
    if (mtime) *mtime = mt;
    return 1;
}

int plat_fs_mkdir(const char *native) { return FIO_CreateDirectory(native) < 0 ? -1 : 0; }

int plat_fs_create(const char *native, int exclusive)
{
    FILE *f;
    if (exclusive && plat_fs_exists(native)) return -1;
    f = FIO_CreateFile(native);
    if (!f) return -1;
    FIO_CloseFile(f);
    return 0;
}

int plat_fs_read(const char *native, uint32_t offset, uint8_t *buf, uint32_t len, uint32_t *got)
{
    FILE *f = FIO_OpenFile(native, O_RDONLY | O_SYNC);
    uint32_t done = 0, step = 4096;
    uint8_t *dma = NULL;
    if (!f) return -1;
    if (offset && FIO_SeekSkipFile(f, (int64_t)offset, SEEK_SET) < 0) {
        FIO_CloseFile(f);
        return -1;
    }
    /* Callers pass cacheable stack/heap/static buffers. FIO_ReadFile() then
     * allocates a DMA bounce, prints a "fixme" line and frees it again for
     * every chunk; do that once per call here instead, with larger reads. */
    if (len && buf == CACHEABLE(buf)) {
        step = len < 16384 ? len : 16384;
        dma = fio_malloc(step);
        if (!dma) step = 4096;
    }
    while (done < len) {
        uint32_t chunk = len - done;
        int n;
        if (chunk > step) chunk = step;
        n = FIO_ReadFile(f, dma ? dma : buf + done, chunk);
        if (n < 0) {
            if (dma) fio_free(dma);
            FIO_CloseFile(f);
            return -1;
        }
        if (n > (int)chunk) n = (int)chunk;
        if (dma) memcpy(buf + done, dma, (size_t)n);
        done += (uint32_t)n;
        if ((uint32_t)n < chunk) break;
    }
    if (dma) fio_free(dma);
    FIO_CloseFile(f);
    *got = done;
    return 0;
}

int plat_fs_write_chunk(const char *native, uint32_t offset, const uint8_t *buf, uint32_t len)
{
    FILE *f;
    int n;
    if (!plat_fs_exists(native)) {
        f = FIO_CreateFile(native);
        if (!f) return -1;
        FIO_CloseFile(f);
    }
    f = FIO_OpenFile(native, O_RDWR | O_SYNC);
    if (!f) return -1;
    if (offset && FIO_SeekSkipFile(f, (int64_t)offset, SEEK_SET) < 0) {
        FIO_CloseFile(f);
        return -1;
    }
    n = FIO_WriteFile(f, buf, len);
    FIO_CloseFile(f);
    return n == (int)len ? 0 : -1;
}

int plat_fs_write_all(const char *native, const uint8_t *buf, uint32_t len)
{
    FILE *f = FIO_CreateFile(native);
    int n;
    if (!f) return -1;
    n = FIO_WriteFile(f, buf, len);
    FIO_CloseFile(f);
    return n == (int)len ? 0 : -1;
}

/* Empty-directory remove at FE4946A3, same entry usbstor verifies (usbclean v2). */
static int remove_empty_directory(const char *native)
{
    if (!native || !native[0]) return -1;
    if (*(volatile uint16_t *)0xfe4946a2 != 0xb5f8 ||
        *(volatile uint16_t *)0xfe4946a4 != 0x4604)
        return -1;
    {
        int (*remove_empty)(const char *) = (void *)0xfe4946a3;
        return remove_empty(native) == 0 ? 0 : -1;
    }
}

int plat_fs_remove(const char *native)
{
    if (is_dir(native)) return remove_empty_directory(native);
    return FIO_RemoveFile(native) < 0 ? -1 : 0;
}
int plat_fs_rename(const char *src, const char *dst)
{
    if (FIO_RenameFile(src, dst) < 0) return -1;
    if (!plat_fs_exists(dst)) return -1;
    if (plat_fs_exists(src) && strcmp(src, dst) != 0) return -1;
    return 0;
}
int plat_fs_probe(const char *native, int *isdir, uint32_t *size)
{
    uint32_t sz = 0;
    int src;
    if (!native || !isdir || !size) return -1;
    if (is_dir(native)) {
        *isdir = 1;
        *size = 0;
        return 0;
    }
    src = file_size32(native, &sz);
    if (src == -2) return -2;
    if (src < 0) return -1;
    *isdir = 0;
    *size = sz;
    return 0;
}

int plat_fs_copy(const char *src, const char *dst)
{
    uint32_t sz = 0;
    int srcsz;
    if (src && is_dir(src)) return -1;
    srcsz = file_size32(src, &sz);
    if (srcsz == -2) return -2;
    if (srcsz == 0 && sz == 0) {
        if (plat_fs_exists(dst)) return -1;
        return plat_fs_create(dst, 1);
    }
    return FIO_CopyFile(src, dst) < 0 ? -1 : 0;
}
int plat_fs_exists(const char *native)
{
    uint32_t sz = 0;
    int src;
    if (!native) return 0;
    src = file_size32(native, &sz);
    if (src == 0 || src == -2) return 1;
    return is_dir(native);
}

void *plat_alloc(uint32_t n) { return __mem_malloc(n, 0, "mcp", 0); }
void plat_free(void *p) { __mem_free(p); }

static const char *const setting_keys[] = {
    "iso", "aperture", "shutter", "exposure_compensation", "wb_kelvin", "drive", "af_mode", "metering",
    "picture_style", "picture_style_contrast", "picture_style_sharpness", "picture_style_saturation", "picture_style_color_tone",
    "wb_mode", "wb_shift_gm", "wb_shift_ba",
    "image_quality", "movie_audio", "file_destination", "exposure_simulation", "clock", "movie_format",
    "high_frame_rate", "movie_servo_af"
};
int plat_setting_count(void) { return sizeof(setting_keys) / sizeof(setting_keys[0]); }
int plat_setting_desc(int i, char *key, int kcap, char *group, int gcap, char *type, int tcap, int *writable)
{
    static const char *groups[] = {
        "exposure", "exposure", "exposure", "exposure", "wb", "drive", "af", "exposure",
        "picture", "picture", "picture", "picture", "picture",
        "wb", "wb", "wb",
        "image", "audio", "card", "exposure", "clock", "movie", "movie", "af"
    };
    static const char *types[] = {
        "integer", "integer", "integer", "integer", "integer", "integer", "integer", "integer",
        "string", "integer", "integer", "integer", "integer",
        "string", "integer", "integer",
        "string", "string", "string", "integer", "string", "string", "string", "string"
    };
    _Static_assert(sizeof(groups) == sizeof(setting_keys) && sizeof(types) == sizeof(setting_keys),
                   "inconsistent Canon setting descriptors");
    if (i < 0 || i >= plat_setting_count()) return -1;
    strncpy(key, setting_keys[i], (size_t)kcap - 1);
    strncpy(group, groups[i], (size_t)gcap - 1);
    strncpy(type, types[i], (size_t)tcap - 1);
    key[kcap - 1] = group[gcap - 1] = type[tcap - 1] = 0;
    *writable = 1;
    return 0;
}

static int wb_code(const char *name)
{
    if (strcmp(name, "auto") == 0) return WB_AUTO;
    if (strcmp(name, "sunny") == 0) return WB_SUNNY;
    if (strcmp(name, "cloudy") == 0) return WB_CLOUDY;
    if (strcmp(name, "tungsten") == 0) return WB_TUNGSTEN;
    if (strcmp(name, "fluorescent") == 0) return WB_FLUORESCENT;
    if (strcmp(name, "flash") == 0) return WB_FLASH;
    if (strcmp(name, "custom") == 0) return WB_CUSTOM;
    if (strcmp(name, "shade") == 0) return WB_SHADE;
    if (strcmp(name, "kelvin") == 0) return WB_KELVIN;
    return -1;
}

static const char *wb_name(unsigned code)
{
    if (code == WB_AUTO) return "auto";
    if (code == WB_SUNNY) return "sunny";
    if (code == WB_CLOUDY) return "cloudy";
    if (code == WB_TUNGSTEN) return "tungsten";
    if (code == WB_FLUORESCENT) return "fluorescent";
    if (code == WB_FLASH) return "flash";
    if (code == WB_CUSTOM) return "custom";
    if (code == WB_SHADE) return "shade";
    if (code == WB_KELVIN) return "kelvin";
    return NULL;
}

static const char *image_quality_name(unsigned q)
{
    if (q == PICQ_RAW) return "raw";
    if (q == PICQ_MRAW) return "mraw";
    if (q == PICQ_SRAW) return "sraw";
    if (q == PICQ_RAW_JPG_LARGE_FINE) return "raw+large-fine";
    if (q == PICQ_LARGE_FINE) return "large-fine";
    if (q == PICQ_LARGE_COARSE) return "large-coarse";
    if (q == PICQ_MED_FINE) return "medium-fine";
    if (q == PICQ_MED_COARSE) return "medium-coarse";
    if (q == PICQ_SMALL_FINE) return "small-fine";
    if (q == PICQ_SMALL_COARSE) return "small-coarse";
    return NULL;
}

static void put_raw_quality(char *value, int vcap, unsigned q)
{
    static const char hex[] = "0123456789abcdef";
    int i;
    if (vcap < 13) {
        if (vcap > 0) value[0] = 0;
        return;
    }
    value[0] = 'r';
    value[1] = 'a';
    value[2] = 'w';
    value[3] = '-';
    for (i = 0; i < 8; i++) value[4 + i] = hex[(q >> (28 - 4 * i)) & 0xF];
    value[12] = 0;
}

/* 5D4 1.3.3 movie format. The recorder copy changes only after Canon delivers
 * PROP_VIDEO_MODE; Canon's setter cache changes when the request is sent. */
#define MOVIE_DELIVERED ((const volatile uint32_t *)0x364B4)
#define MOVIE_CANON_SET 0xFE4B1458
#define MOVIE_CANON_GET 0xFE4B147A
#define MOVIE_LITERALS 0xFE4B1748
#define CANON_GUI_MODE 0xFE4A8F92
#define CANON_VIDEO_SYSTEM 0xFE4AEC8E
/* Canon's HDR movie setter caches PROP 0x8002002E here; word 0 is on/off. */
#define MOVIE_HDR_SET 0xFE4B09E2
#define MOVIE_HDR_LITERALS 0xFE4B0C40
#define MOVIE_HDR_CACHE ((const volatile uint32_t *)0x44804)

/* Check each entry and literal pool against its 1.3.3 window. */
static int movie_rom_ok(void)
{
    return ML5D4_CHECK(MOVIE_CANON_SET, 0x67c47f44u) &&
           ML5D4_CHECK(MOVIE_CANON_GET, 0x6f2f3e7cu) &&
           ML5D4_CHECK(MOVIE_LITERALS, 0x1b8beb16u) &&
           ML5D4_CHECK(CANON_GUI_MODE, 0xabf5f4c9u) &&
           ML5D4_CHECK(CANON_VIDEO_SYSTEM, 0xd43b2498u) &&
           ML5D4_CHECK(MOVIE_HDR_SET, 0x64960cb3u) &&
           ML5D4_CHECK(MOVIE_HDR_LITERALS, 0x777a5f4cu);
}

static int movie_same(const uint32_t *a, const uint32_t *b)
{
    int i;
    for (i = 0; i < MCP_MOVIE_WORDS; i++) if (a[i] != b[i]) return 0;
    return 1;
}

/* Needs two equal reads and the core's view of the same delivery. */
static int movie_delivered(uint32_t *b)
{
    uint32_t again[MCP_MOVIE_WORDS];
    int i, tries;
    for (tries = 0; tries < 3; tries++) {
        for (i = 0; i < MCP_MOVIE_WORDS; i++) b[i] = MOVIE_DELIVERED[i];
        msleep(1);
        for (i = 0; i < MCP_MOVIE_WORDS; i++) again[i] = MOVIE_DELIVERED[i];
        if (movie_same(b, again)) break;
    }
    if (tries == 3) return -1;
    if (b[1] != (uint32_t)video_mode_resolution || b[2] * 10 != (uint32_t)video_mode_fps_x1000) return -1;
    return 0;
}

static int movie_settled(const uint32_t *cur)
{
    void (*const canon_get)(uint32_t *) = (void *)(MOVIE_CANON_GET | 1);
    unsigned (*const canon_gui_mode)(void) = (void *)(CANON_GUI_MODE | 1);
    uint32_t canon[MCP_MOVIE_WORDS];
    /* Movie mode with Live View running, or stills mode with Live View off.
     * Stills Live View runs a pipeline whose response to the change is unknown. */
    int idle = is_movie_mode() ? lv && !lv_paused : !lv;
    if (!idle || RECORDING || ml_shutdown_requested ||
        gui_menu_shown() || canon_gui_mode() > 1 || MOVIE_HDR_CACHE[0] != 0) return -1;
    canon_get(canon);
    return movie_same(canon, cur) ? 0 : MCP_SETTING_BUSY;
}

static int movie_format_set(const char *value)
{
    void (*const canon_set)(const uint32_t *) = (void *)(MOVIE_CANON_SET | 1);
    unsigned (*const canon_video_system)(unsigned) = (void *)(CANON_VIDEO_SYSTEM | 1);
    uint32_t cur[MCP_MOVIE_WORDS], now[MCP_MOVIE_WORDS], next[MCP_MOVIE_WORDS];
    int pal = video_system_pal, rc, i, t0;
    if (!movie_rom_ok()) return -1;
    if ((pal != 0 && pal != 1) || canon_video_system(5) != (unsigned)pal) return -1;
    if (movie_delivered(cur) < 0) return -1;
    if (mcp_movie_format_apply(value, cur, pal, next) < 0) return -1;
    /* The ML menu hosts the core HDR switch, which changes two properties.
     * Its HDR property is not visible here, so the state must hold still. */
    for (i = 0; i < 10; i++) {
        if ((rc = movie_settled(cur)) != 0) return rc;
        if (movie_delivered(now) < 0 || !movie_same(now, cur)) return MCP_SETTING_BUSY;
        msleep(20);
    }
    if (movie_same(next, cur)) return 0;
    if ((rc = movie_settled(cur)) != 0) return rc;
    canon_set(next);
    t0 = get_ms_clock();
    while (get_ms_clock() - t0 < 2000) {
        msleep(20);
        if (movie_delivered(now) == 0 && movie_same(now, next)) return 0;
    }
    return MCP_SETTING_UNKNOWN;
}

/* Canon's "High Frame Rate" movie option. Its menu dialog (FE541534) makes this
 * one call on OK: store the cache word B0B0, then request PROP 0x80040070.
 * The cache changes at once, so only the delivered movie block confirms it. */
#define HFR_CANON_SET 0xFE4B14AA
#define HFR_CANON_GET 0xFE4B14BA
#define HFR_CACHE_LITERAL 0xFE4B1738
#define HFR_PROP_LITERAL 0xFE4B1740

static int hfr_rom_ok(void)
{
    return ML5D4_CHECK(HFR_CANON_SET, 0xcfd31fd5u) &&
           ML5D4_CHECK(HFR_CANON_GET, 0xfd88e788u) &&
           ML5D4_CHECK(HFR_CACHE_LITERAL, 0xfd24ba4cu) &&
           ML5D4_CHECK(HFR_PROP_LITERAL, 0xd02c43e8u);
}

/* 0 or 1, else -1. */
static int hfr_state(void)
{
    unsigned (*const canon_get)(void) = (void *)(HFR_CANON_GET | 1);
    unsigned v;
    if (!hfr_rom_ok()) return -1;
    v = canon_get();
    return v < 2 ? (int)v : -1;
}

static int hfr_set(const char *value)
{
    void (*const canon_set)(unsigned) = (void *)(HFR_CANON_SET | 1);
    uint32_t cur[MCP_MOVIE_WORDS], now[MCP_MOVIE_WORDS];
    int want = mcp_on_off(value), have = hfr_state(), i, rc, t0;
    if (want < 0 || have < 0 || !movie_rom_ok()) return -1;
    /* Movie mode with Live View only: that is where Canon's menu offers it. */
    if (!is_movie_mode() || !lv || movie_delivered(cur) < 0) return -1;
    for (i = 0; i < 10; i++) {
        if ((rc = movie_settled(cur)) != 0) return rc;
        if (movie_delivered(now) < 0 || !movie_same(now, cur) || hfr_state() != have) return MCP_SETTING_BUSY;
        msleep(20);
    }
    if (have == want) return mcp_movie_is_hfr(cur) == want ? 0 : MCP_SETTING_BUSY;
    canon_set((unsigned)want);
    t0 = get_ms_clock();
    while (get_ms_clock() - t0 < 4000) {
        msleep(20);
        if (movie_delivered(now) == 0 && mcp_movie_is_hfr(now) == want && hfr_state() == want) return 0;
    }
    return MCP_SETTING_UNKNOWN;
}

/* Canon's "Movie Servo AF". Its menu dialog makes this one call on OK (FE51F348):
 * store the cache word B0C4 + 54, then request PROP_MOVIE_SERVO_AF 0x80000042.
 * ML's copy follows the delivered property, so that is the confirmation. */
#define SERVO_CANON_SET 0xFE4B18C4
#define SERVO_CACHE_LITERAL 0xFE4B1BCC
#define SERVO_PROP_LITERAL 0xFE4B1BD4

static int servo_set(const char *value)
{
    void (*const canon_set)(unsigned) = (void *)(SERVO_CANON_SET | 1);
    int want = mcp_on_off(value), t0;
    if (want < 0 || !ML5D4_CHECK(SERVO_CANON_SET, 0x42cb817du) ||
        !ML5D4_CHECK(SERVO_CACHE_LITERAL, 0x01f447c2u) ||
        !ML5D4_CHECK(SERVO_PROP_LITERAL, 0xf842a597u)) return -1;
    /* Movie mode with Live View only: that is where Canon's menu offers it. */
    if (!is_movie_mode() || !lv) return -1;
    if (RECORDING || ml_shutdown_requested || lv_paused || gui_menu_shown() ||
        get_halfshutter_pressed() || lens_info.job_state) return MCP_SETTING_BUSY;
    if (continuous_af_movie == want) return 0;
    if (continuous_af_movie != 0 && continuous_af_movie != 1) return -1;
    canon_set((unsigned)want);
    t0 = get_ms_clock();
    while (get_ms_clock() - t0 < 2000) {
        msleep(20);
        if (continuous_af_movie == want) return 0;
    }
    return MCP_SETTING_UNKNOWN;
}

static int put_bounded(char *value, int vcap, int v, int lo, int hi)
{
    mcp_out o;
    if (v < lo || v > hi) return -1;
    mcp_out_init(&o, value, vcap);
    mcp_put_i32(&o, v);
    return 0;
}

extern int ml_5d4_control_write(unsigned, const void *, unsigned);
extern int ml_5d4_expsim_raw(void);
extern int ml_5d4_style_edit(int, int);
static int canon_style_edit(int field, int v)
{
    return RECORDING ? -1 : ml_5d4_style_edit(field,v);
}

static int canon_scalar(unsigned prop, int32_t v)
{
    if (RECORDING) return -1;
    return ml_5d4_control_write(prop, &v, prop == PROP_AF_MODE ? 2 : 4);
}

/* Canon's local-time menu path at FE6816FC..FE681716 and FE682714.
 * Preserve the current zone and DST, without changing either property. */
static int canon_set_rtc(struct tm *t)
{
    _Static_assert(sizeof(*t)==40, "Canon calendar ABI");
    if (RECORDING || !ML5D4_CHECK(0xfe5f3d80, 0x2475f3b5u) ||
        !ML5D4_CHECK(0xfe4b160e, 0x507cf7e6u) ||
        !ML5D4_CHECK(0xfe4b1628, 0x80d73a37u) ||
        !ML5D4_CHECK(0xfe5f4522, 0x29702fd4u)) return -1;
    int zone = ((int (*)(void))0xfe4b160f)();
    int dst = ((int (*)(void))0xfe4b1629)();
    if (dst != 0 && dst != 1) return -1;
    int offset = ((int (*)(int))0xfe5f4523)(zone);
    int rc = ((int (*)(struct tm *,int,int,int))0xfe5f3d81)(t,zone,offset,dst);
    return rc ? MCP_SETTING_UNKNOWN : 0;
}

#include "canon_extra.h"

int plat_setting_get(const char *key, char *value, int vcap)
{
    mcp_out o;
    mcp_out_init(&o, value, vcap);
    if (strcmp(key, "iso") == 0) { mcp_put_i32(&o, (int32_t)lens_info.raw_iso); return 0; }
    if (strcmp(key, "aperture") == 0) { mcp_put_i32(&o, (int32_t)lens_info.raw_aperture); return 0; }
    if (strcmp(key, "shutter") == 0) { mcp_put_i32(&o, (int32_t)lens_info.raw_shutter); return 0; }
    if (strcmp(key, "exposure_compensation") == 0) { mcp_put_i32(&o, lens_info.ae); return 0; }
    if (strcmp(key, "wb_kelvin") == 0) { mcp_put_i32(&o, (int32_t)lens_info.kelvin); return 0; }
    if (strcmp(key, "wb_mode") == 0) {
        const char *nm = wb_name(lens_info.wb_mode);
        if (!nm) return -1;
        strncpy(value, nm, (size_t)vcap - 1);
        value[vcap - 1] = 0;
        return 0;
    }
    if (strcmp(key, "wb_shift_gm") == 0) return put_bounded(value, vcap, lens_info.wbs_gm, -9, 9);
    if (strcmp(key, "wb_shift_ba") == 0) return put_bounded(value, vcap, lens_info.wbs_ba, -9, 9);
    if (strcmp(key, "image_quality") == 0) {
        const char *nm = image_quality_name((unsigned)pic_quality);
        if (nm) {
            strncpy(value, nm, (size_t)vcap - 1);
            value[vcap - 1] = 0;
        } else put_raw_quality(value, vcap, (unsigned)pic_quality);
        return value[0] ? 0 : -1;
    }
    if (strcmp(key, "movie_audio") == 0) {
        const char *nm = sound_recording_mode == 1 ? "off" : (sound_recording_mode == 2 || sound_recording_mode == 3) ? "on" : NULL;
        if (!nm) return put_bounded(value, vcap, sound_recording_mode, -999999, 999999);
        strncpy(value, nm, (size_t)vcap - 1);
        value[vcap - 1] = 0;
        return 0;
    }
    if (strcmp(key, "file_destination") == 0) {
        struct card_info *card = get_shooting_card();
        if (!card || !card->drive_letter || !card->drive_letter[0]) return -1;
        if (card->drive_letter[0] == 'A') strncpy(value, "cf", (size_t)vcap - 1);
        else if (card->drive_letter[0] == 'B') strncpy(value, "sd", (size_t)vcap - 1);
        else return -1;
        value[vcap - 1] = 0;
        return 0;
    }
    if (strcmp(key, "exposure_simulation") == 0) return put_bounded(value, vcap, ml_5d4_expsim_raw(), 0, 3);
    if (strcmp(key, "movie_format") == 0) {
        uint32_t block[MCP_MOVIE_WORDS];
        if (movie_delivered(block) < 0) return -1;
        return mcp_movie_format_name(block, value, vcap);
    }
    if (strcmp(key, "movie_servo_af") == 0) {
        if (continuous_af_movie != 0 && continuous_af_movie != 1) return -1;
        strncpy(value, continuous_af_movie ? "on" : "off", (size_t)vcap - 1);
        value[vcap - 1] = 0;
        return 0;
    }
    if (strcmp(key, "high_frame_rate") == 0) {
        int on = hfr_state();
        if (on < 0) return -1;
        mcp_puts(&o, on ? "on" : "off");
        return 0;
    }
    if (strcmp(key, "clock") == 0) {
        struct tm now;
        LoadCalendarFromRTC(&now);
        if (now.tm_year + 1900 < 2020 || now.tm_mon < 0 || now.tm_mon > 11 || now.tm_mday < 1 || now.tm_mday > 31) return -1;
        if (now.tm_hour < 0 || now.tm_hour > 23 || now.tm_min < 0 || now.tm_min > 59 || now.tm_sec < 0 || now.tm_sec > 60) return -1;
        mcp_out_init(&o, value, vcap);
        mcp_put_i32(&o, now.tm_year + 1900);
        mcp_putc(&o, '-');
        if (now.tm_mon + 1 < 10) mcp_putc(&o, '0');
        mcp_put_i32(&o, now.tm_mon + 1);
        mcp_putc(&o, '-');
        if (now.tm_mday < 10) mcp_putc(&o, '0');
        mcp_put_i32(&o, now.tm_mday);
        mcp_putc(&o, 'T');
        if (now.tm_hour < 10) mcp_putc(&o, '0');
        mcp_put_i32(&o, now.tm_hour);
        mcp_putc(&o, ':');
        if (now.tm_min < 10) mcp_putc(&o, '0');
        mcp_put_i32(&o, now.tm_min);
        mcp_putc(&o, ':');
        if (now.tm_sec < 10) mcp_putc(&o, '0');
        mcp_put_i32(&o, now.tm_sec);
        return value[0] ? 0 : -1;
    }
    if (strcmp(key, "drive") == 0) { mcp_put_i32(&o, drive_mode); return 0; }
    if (strcmp(key, "af_mode") == 0) { mcp_put_i32(&o, (af_mode >> 8) & 255); return 0; }
    if (strcmp(key, "metering") == 0) { mcp_put_i32(&o, metering_mode); return 0; }
    if (strcmp(key, "picture_style") == 0) {
        const char *nm = canon_style_name(lens_info.raw_picstyle);
        if (!nm || !nm[0]) return -1;
        strncpy(value, nm, (size_t)vcap - 1);
        value[vcap - 1] = 0;
        return 0;
    }
    if (strcmp(key, "picture_style_contrast") == 0) return put_bounded(value, vcap, picstyle_get_current_contrast(), -4, 4);
    if (strcmp(key, "picture_style_sharpness") == 0) return put_bounded(value, vcap, picstyle_get_current_sharpness(), -1, 7);
    if (strcmp(key, "picture_style_saturation") == 0) return put_bounded(value, vcap, picstyle_get_current_saturation(), -4, 4);
    if (strcmp(key, "picture_style_color_tone") == 0) return put_bounded(value, vcap, picstyle_get_current_color_tone(), -4, 4);
    return -1;
}

#ifndef FASTEST_SHUTTER_SPEED_RAW
#define FASTEST_SHUTTER_SPEED_RAW 160 /* 5D4 1/8000 s; platform consts.h is not visible to modules */
#endif

static int image_quality_set(const char *value);
static int card_set(const char *value);
int plat_setting_set(const char *key, const char *value)
{
    int32_t v = 0;
    int extra = canon_extra_set(key, value);
    if (extra != 1) return extra;
    if (strcmp(key, "movie_format") == 0) return movie_format_set(value);
    if (strcmp(key, "high_frame_rate") == 0) return hfr_set(value);
    if (strcmp(key, "movie_servo_af") == 0) return servo_set(value);
    if (strcmp(key, "image_quality") == 0) return image_quality_set(value);
    if (strcmp(key, "file_destination") == 0) return card_set(value);
    if (strcmp(key, "wb_mode") != 0 && mcp_parse_i32(value, &v) < 0) return -1;
    /* ML's raw setters coerce into range and would apply a value other than the request. */
    if (strcmp(key, "iso") == 0) {
        if (v != 0 && (v < MIN_ISO || v > MAX_ISO)) return -1;
        return lens_set_rawiso(v) ? 0 : -1;
    }
    if (strcmp(key, "aperture") == 0) {
        if (!lens_info.raw_aperture_min || v < lens_info.raw_aperture_min || v > lens_info.raw_aperture_max) return -1;
        return lens_set_rawaperture(v) ? 0 : -1;
    }
    if (strcmp(key, "shutter") == 0) {
        if (v < 16 || v > FASTEST_SHUTTER_SPEED_RAW) return -1;
        return lens_set_rawshutter(v) ? 0 : -1;
    }
    if (strcmp(key, "wb_kelvin") == 0) {
        if (v < 1500 || v > 15000) return -1;
        lens_set_kelvin(v);
        /* the mode may have changed even when the value did not */
        return (int)lens_info.kelvin == v ? 0 : MCP_SETTING_UNKNOWN;
    }
    if (strcmp(key, "wb_mode") == 0) {
        int mode = wb_code(value);
        uint32_t raw;
        if (mode < 0) return -1;
        raw = (uint32_t)mode;
        /* sent, but not confirmed in time: it may still be applied */
        if (!prop_request_change_wait(PROP_WB_MODE_LV, &raw, 4, 500)) return MCP_SETTING_UNKNOWN;
        if (!prop_request_change_wait(PROP_WB_MODE_PH, &raw, 4, 500)) return MCP_SETTING_UNKNOWN;
        return lens_info.wb_mode == (unsigned)mode ? 0 : MCP_SETTING_UNKNOWN;
    }
    if (strcmp(key, "wb_shift_gm") == 0 || strcmp(key, "wb_shift_ba") == 0) {
        unsigned prop = strcmp(key, "wb_shift_gm") == 0 ? PROP_WBS_GM : PROP_WBS_BA;
        if (v < -9 || v > 9) return -1;
        if (!prop_request_change_wait(prop, &v, 4, 500)) return MCP_SETTING_UNKNOWN;
        if (prop == PROP_WBS_GM) return lens_info.wbs_gm == (int8_t)v ? 0 : MCP_SETTING_UNKNOWN;
        return lens_info.wbs_ba == (int8_t)v ? 0 : MCP_SETTING_UNKNOWN;
    }
    return -1;
}

static const char *exposure_name(int mode)
{
    if (mode == SHOOTMODE_P) return "P";
    if (mode == SHOOTMODE_TV) return "Tv";
    if (mode == SHOOTMODE_AV) return "Av";
    if (mode == SHOOTMODE_M) return "M";
    if (mode == SHOOTMODE_BULB) return "B";
    if (mode == SHOOTMODE_C) return "C";
    if (mode == SHOOTMODE_C2) return "C2";
    if (mode == SHOOTMODE_C3) return "C3";
    if (mode == SHOOTMODE_AUTO) return "auto";
    if (mode == SHOOTMODE_MOVIE) return "movie";
    return NULL;
}

int plat_mode_get(char *photo_video, int pvc, char *exposure, int exc, char *selector, int sc)
{
    const char *ex = exposure_name(shooting_mode);
    strncpy(photo_video, is_movie_mode() ? "video" : "photo", (size_t)pvc - 1);
    if (ex) strncpy(exposure, ex, (size_t)exc - 1);
    else {
        mcp_out o;
        mcp_out_init(&o, exposure, exc);
        mcp_puts(&o, "raw-");
        mcp_put_i32(&o, shooting_mode);
    }
    strncpy(selector, "unknown", (size_t)sc - 1);
    photo_video[pvc-1] = exposure[exc-1] = selector[sc-1] = 0;
    return 0;
}

/* Canon's own remote movie switch (FE3D3BBE on, FE3D3ABC off) requests
 * PROP_FIXED_MOVIE with 1 or 0 through its property sender. The camera then
 * reports PROP_LV_MOVIE_SELECT, which is the only confirmation used here. */
#define PROP_REQUEST_CANON 0xFE4A5262
#define FIXED_MOVIE_CODE 0xFE3D3C52
#define FIXED_MOVIE_LITERAL 0xFE3D3CA4
#define CANON_PROP_FIXED_MOVIE 0x8002001A
#define LENS_DRIVE_CODE 0xFE3D28D8
#define LENS_DRIVE_LITERAL 0xFE3D2A38
#define CANON_PROP_LENS_DRIVE 0x80050013

static int prop_request_rom_ok(void)
{
    return ML5D4_CHECK(PROP_REQUEST_CANON, 0x1ac55955u);
}

static void canon_prop_request(unsigned property, uint32_t value)
{
    void (*const request)(unsigned, const void *, unsigned) = (void *)(PROP_REQUEST_CANON | 1);
    request(property, &value, sizeof(value));
}

/* Photo quality of the card Canon records to. Canon's remote setter (FE3D14C6) sends the same 4 bytes to PROP 0x8000002F for CF or
 * 0x80000030 for SD. RAW only frees about 330 MB of the photo buffer. Only these two values, so either can be put back. */
#define QUALITY_CODE 0xFE3D14E4
#define QUALITY_LITERAL 0xFE3D1728
#define CANON_PROP_QUALITY_CF 0x8000002F
static int image_quality_set(const char *value)
{
    struct card_info *card = get_shooting_card();
    uint32_t want = strcmp(value, "raw") == 0 ? PICQ_RAW : strcmp(value, "raw+large-fine") == 0 ? PICQ_RAW_JPG_LARGE_FINE : 0;
    int t0;
    if (!want || !is_camera("5D4", "1.3.3") || !prop_request_rom_ok() || !ML5D4_CHECK(QUALITY_CODE, 0xc41586ebu) ||
        !ML5D4_CHECK(QUALITY_LITERAL, 0x5cbe4183u)) return -1;
    if (!card || !card->drive_letter || (card->drive_letter[0] != 'A' && card->drive_letter[0] != 'B')) return -1;
    if ((uint32_t)pic_quality == want) return 0;
    if (pic_quality != PICQ_RAW && pic_quality != PICQ_RAW_JPG_LARGE_FINE) return -1;
    /* The photo buffer is laid out again, so nothing may be using it. */
    if (lv || RECORDING || ml_shutdown_requested || gui_menu_shown() || get_halfshutter_pressed() || lens_info.job_state) return MCP_SETTING_BUSY;
    canon_prop_request(CANON_PROP_QUALITY_CF + (card->drive_letter[0] == 'B'), want);
    t0 = get_ms_clock();
    while (get_ms_clock() - t0 < 2000) {
        msleep(20);
        if ((uint32_t)pic_quality == want) return 0;
    }
    return MCP_SETTING_UNKNOWN;
}

/* The card Canon records to: 1 CF, 2 SD. Canon's menu swaps them through the same setter (FE7A520E..FE7A5222).
 * It also clears the picture chosen in playback. Saved in the camera. Photo quality is stored per card. */
#define CARD_CANON_SET 0xFE4AECBA
#define CARD_PROP_LITERAL 0xFE4AEFC0
static int card_set(const char *value)
{
    void (*const canon_set)(unsigned) = (void *)(CARD_CANON_SET | 1);
    char now[8];
    int want = strcmp(value, "cf") == 0 ? 1 : strcmp(value, "sd") == 0 ? 2 : 0, t0;
    if (!want || !is_camera("5D4", "1.3.3") || !ML5D4_CHECK(CARD_CANON_SET, 0xa59697a6u) ||
        !ML5D4_CHECK(CARD_PROP_LITERAL, 0x8d10a963u)) return -1;
    if (!is_dir(want == 1 ? "A:/" : "B:/")) return -1;
    if (plat_setting_get("file_destination", now, sizeof(now)) < 0) return -1;
    if (strcmp(now, value) == 0) return 0;
    if (lv || RECORDING || ml_shutdown_requested || gui_menu_shown() || get_halfshutter_pressed() || lens_info.job_state) return MCP_SETTING_BUSY;
    canon_set((unsigned)want);
    t0 = get_ms_clock();
    while (get_ms_clock() - t0 < 2000) {
        msleep(20);
        if (plat_setting_get("file_destination", now, sizeof(now)) == 0 && strcmp(now, value) == 0) return 0;
    }
    return MCP_SETTING_UNKNOWN;
}

static int fixed_movie_rom_ok(void)
{
    /* ldr r0,[literal]; movs r2,#4; add r1,sp,#4; adds r0,#2 */
    return prop_request_rom_ok() && ML5D4_CHECK(FIXED_MOVIE_CODE, 0x6a9b2f12u) &&
           ML5D4_CHECK(FIXED_MOVIE_LITERAL, 0x4d4ccf5cu);
}

int plat_mode_set(const char *mode)
{
    unsigned (*const canon_gui_mode)(void) = (void *)(CANON_GUI_MODE | 1);
    int want, t0, steady = 0;
    if (!mode) return -1;
    if (strcmp(mode, "video") == 0) want = 1;
    else if (strcmp(mode, "photo") == 0) want = 0;
    else return -1;
    if (!movie_rom_ok() || !fixed_movie_rom_ok()) return -1;
    if (is_movie_mode() == want) return 0;
    if (RECORDING || ml_shutdown_requested || lv_paused || gui_menu_shown() ||
        canon_gui_mode() > 1 || get_halfshutter_pressed() || lens_info.job_state) return MCP_SETTING_BUSY;
    canon_prop_request(CANON_PROP_FIXED_MOVIE, (uint32_t)want);
    t0 = get_ms_clock();
    while (get_ms_clock() - t0 < 6000) {
        msleep(50);
        /* Movie mode is ready once its Live View has run for half a second. */
        if (is_movie_mode() == want && (!want || (lv && !lv_paused))) {
            if (++steady >= 10) return 0;
        } else steady = 0;
    }
    return MCP_SETTING_UNKNOWN;
}

int plat_exposure_set(const char *mode)
{
    int m = -1;
    if (strcmp(mode, "P") == 0) m = 0;
    else if (strcmp(mode, "Tv") == 0) m = 1;
    else if (strcmp(mode, "Av") == 0) m = 2;
    else if (strcmp(mode, "M") == 0) m = 3;
    else if (strcmp(mode, "B") == 0) m = 4;
    if (m < 0) return -1;
    set_shooting_mode(m);
    return shooting_mode == m ? 0 : -1;
}

/* Build /DCIM/... logical path for PREFIX_####EXT if the native file exists.
 * Prefer newest mtime; on a tie (including always-zero mtime) keep the earlier
 * extension so RAW (.CR2/.CR3) wins over JPEG when both exist. */
static int dcim_logical_file(const char *dcim, const char *prefix, int number, const char *const *exts,
                             char *out, int cap)
{
    int e, found = 0, best_rank = 0;
    uint32_t best_mt = 0;
    char best[96];
    if (!out || cap < 2 || !prefix || !exts || number < 1 || !dcim || !dcim[0]) return -1;
    out[0] = 0;
    best[0] = 0;
    for (e = 0; exts[e]; e++) {
        char native[128];
        const char *slash;
        int n = 0, is_dir = 0;
        uint32_t size = 0, mt = 0, at = 0;
        const char *p = dcim;
        while (*p && n + 1 < (int)sizeof(native)) native[n++] = *p++;
        if (n + 1 < (int)sizeof(native)) native[n++] = '/';
        p = prefix;
        while (*p && n + 1 < (int)sizeof(native)) native[n++] = *p++;
        {
            char num[8];
            int v = number % 10000;
            num[0] = (char)('0' + (v / 1000) % 10);
            num[1] = (char)('0' + (v / 100) % 10);
            num[2] = (char)('0' + (v / 10) % 10);
            num[3] = (char)('0' + (v % 10));
            num[4] = 0;
            p = num;
            while (*p && n + 1 < (int)sizeof(native)) native[n++] = *p++;
        }
        p = exts[e];
        while (*p && n + 1 < (int)sizeof(native)) native[n++] = *p++;
        native[n] = 0;
        if (!is_file(native)) continue;
        if (plat_fs_stat(native, &is_dir, &size, &mt, &at) < 0) mt = 0;
        slash = strchr(native, ':');
        if (!slash || slash[1] != '/') continue;
        slash++;
        n = 0;
        while (slash[n] && n + 1 < (int)sizeof(best)) {
            best[n] = slash[n];
            n++;
        }
        best[n] = 0;
        if (best[0] != '/') continue;
        if (!found || mt > best_mt || (mt == best_mt && e < best_rank)) {
            found = 1;
            best_mt = mt;
            best_rank = e;
            n = 0;
            while (best[n] && n + 1 < cap) {
                out[n] = best[n];
                n++;
            }
            out[n] = 0;
        }
    }
    return found ? 0 : -1;
}

/* Find XXXX####.EXT in the DCIM folder for any four-character prefix: user-set
 * file names (e.g. IMGL) and Adobe RGB (_MG_) replace IMG_. Earlier extensions win. */
static int dcim_numbered_file(const char *dcim, int number, const char *const *exts, char *out, int cap)
{
    const char *drive_end;
    struct fio_file *file;
    struct fio_dirent *dir;
    char name[32];
    int best_rank = -1, n = 0, k;
    char num[5];
    int v = number % 10000;
    if (!out || cap < 2 || !exts || number < 1 || !dcim || !dcim[0]) return -1;
    out[0] = 0;
    name[0] = 0;
    num[0] = (char)('0' + (v / 1000) % 10);
    num[1] = (char)('0' + (v / 100) % 10);
    num[2] = (char)('0' + (v / 10) % 10);
    num[3] = (char)('0' + (v % 10));
    num[4] = 0;
    file = alloc_fio_file();
    if (!file) return -1;
    dir = FIO_FindFirstEx(dcim, file);
    if (!dir || IS_ERROR(dir)) {
        plat_free(file);
        return -1;
    }
    do {
        struct file_info info = convert_fio_file_info(file);
        const char *dot = strrchr(info.name, '.');
        int e;
        if ((info.mode & 0x10) || !dot || dot - info.name != 8 || strncmp(info.name + 4, num, 4) != 0)
            continue;
        for (e = 0; exts[e]; e++) {
            if (strcmp(dot, exts[e]) != 0) continue;
            if (best_rank < 0 || e < best_rank) {
                best_rank = e;
                strncpy(name, info.name, sizeof(name) - 1);
                name[sizeof(name) - 1] = 0;
            }
            break;
        }
    } while (FIO_FindNextEx(dir, file) == 0);
    FIO_FindClose(dir);
    plat_free(file);
    if (best_rank < 0) return -1;
    drive_end = strchr(dcim, ':');
    drive_end = drive_end ? drive_end + 1 : dcim;
    if (*drive_end != '/') return -1;
    while (drive_end[n] && n + 1 < cap) { out[n] = drive_end[n]; n++; }
    if (n > 0 && out[n - 1] != '/' && n + 1 < cap) out[n++] = '/';
    for (k = 0; name[k] && n + 1 < cap; k++) out[n++] = name[k];
    out[n] = 0;
    if (name[k]) {
        out[0] = 0;
        return -1;
    }
    return 0;
}

static char capture_diag[128];
const char *plat_capture_diag(void) { return capture_diag; }

int plat_photo_capture(int autofocus, char *file_out, int fcap)
{
    struct card_info *card = get_shooting_card();
    int before = card ? card->file_number : -1;
    int waited = 0;
    int rc;
    static const char *exts[] = { ".CR2", ".CR3", ".JPG", ".JPEG", 0 };
    capture_diag[0] = 0;
    if (file_out && fcap > 0) file_out[0] = 0;
    rc = take_a_pic(autofocus);
    if (rc) {
        snprintf(capture_diag, sizeof(capture_diag), "shutter refused: take_a_pic returned %d", rc);
        return -1;
    }
    while (card && before >= 0 && card->file_number == before && waited < 5000) {
        msleep(50);
        waited += 50;
    }
    if (!card || before < 0 || card->file_number == before) {    /* 9999 is followed by 1 */
        snprintf(capture_diag, sizeof(capture_diag), "file counter did not advance: card %s, before %d, after %d",
                 card && card->drive_letter ? card->drive_letter : "?", before, card ? card->file_number : -1);
        return 0;
    }
    if (!file_out || fcap <= 24) return 0;
    /* Only bind a DCIM path when the file counter advanced for this shot. Canon
     * advances the counter before the file is written, so wait for the file to
     * appear and for its size to stop changing. */
    {
        int number = card->file_number;
        uint32_t last = 0;
        int found = 0;
        waited = 0;
        while (waited <= 10000) {
            if (dcim_logical_file(get_dcim_dir(), "IMG_", number, exts, file_out, fcap) == 0 ||
                dcim_numbered_file(get_dcim_dir(), number, exts, file_out, fcap) == 0) {
                char native[128];
                uint32_t size = 0;
                found = 1;
                snprintf(native, sizeof(native), "%s:%s", card->drive_letter, file_out);
                if (file_size32(native, &size) == 0 && size > 0 && size == last) return 0;
                last = size;
            }
            msleep(250);
            waited += 250;
        }
        if (found)
            snprintf(capture_diag, sizeof(capture_diag), "file %s size did not settle", file_out);
        else
            snprintf(capture_diag, sizeof(capture_diag), "no file numbered %04d in %s", number % 10000, get_dcim_dir());
        file_out[0] = 0;
    }
    return 0;
}

/* Canon's own movies can go to the card that is not Canon's (menu version 13),
 * so both file counters count. Canon publishes both after every new file. */
static int video_file_before[2] = { -1, -1 };
static char video_last_clip[96];
static const char *video_clip_volume;       /* 0: not known, take Canon's card */

static int movie_counter_moved(int id)
{
    struct card_info *card = get_card(id);
    return card && video_file_before[id] >= 0 && card->file_number != video_file_before[id]; /* 9999 is followed by 1 */
}
/* Record button posted for a start that is not confirmed yet. */
static int movie_awaiting_start;
static int movie_posts;
static uint32_t movie_post_ms;
static uint32_t movie_confirm_ms;

/* gui.h is not included in module builds. BGMT_REC and BGMT_LV are both
 * 0x1E on this port. gui_massive_event_loop posts dialog event 0x1000000F
 * for that button. LiveViewApp subtracts 0x841, lands on
 * PRESS_LV_MOVIE_START_BUTTON, and calls PressMovieStartAction. That
 * helper starts or stops. Do not call BeginMovieRecSequence here. */
enum { MCP_BGMT_REC = 0x1E };

static int movie_ui_locked(void)
{
    return (icu_uilock & (0xFFFF & ~UILOCK_SHUTTER)) ? 1 : 0;
}

const char *plat_video_block_reason(void)
{
    return movie_start_block(is_movie_mode() ? 1 : 0, lv ? 1 : 0, lv_paused ? 1 : 0,
                             gui_menu_shown() ? 1 : 0, get_halfshutter_pressed() ? 1 : 0,
                             movie_ui_locked());
}

static int movie_since(uint32_t then)
{
    if (!then) return 0;
    return (int)((uint32_t)plat_now_ms() - then);
}

int plat_video_recorder(void)
{
    if (RECORDING_H264) return MOVIE_REC_CANON;
    if (RECORDING_RAW) return MOVIE_REC_RAW;
    return MOVIE_REC_NONE;
}

/* raw4k2c publishes its CF filename only after closing the two card files.
 * The weak function pointer is zero when that optional module is absent. */
extern unsigned raw4k2c_last_clip(char *, unsigned) __attribute__((weak));
static unsigned (*volatile split_receipt)(char *, unsigned) = raw4k2c_last_clip;
static int split_requested;
static unsigned split_before, split_started;

const char *plat_video_backend_block(int want)
{
    int raw_on = get_config_var("raw.video.enabled");
    if (get_config_var("raw4k2c.enabled")) {
        if (raw_on) return "choose either RAW video or two-card RAW";
        if (!split_receipt) return "two-card RAW needs a matching recorder module";
        if (video_mode_resolution != 3 || video_mode_fps != 25)
            return "two-card RAW needs the 4K 25p movie size";
        return want == MOVIE_REC_RAW ? 0 :
               "two-card RAW would take the record button; turn it off or use backend ml_raw";
    }
    if (raw_on && video_mode_resolution == 0 && video_mode_fps == 25 &&
        get_config_var("raw.5d4.lossless") == 0 &&
        menu_get_value_from_script("RAW video", "Canon video") == 1)
        return want == MOVIE_REC_CANON ? 0 : "16-bit plus Canon uses the Canon backend";
    return movie_backend_block(want, raw_on,
                               video_mode_resolution == 0 && video_mode_fps == 25,
                               video_mode_resolution == 3 && video_mode_fps == 25,
                               /* mlv_lite index 0 requests the other slot, 1 follows Canon. */
                               get_config_var("raw.5d4.card") == 0);
}

/* mlv_lite's status query (modules/usbplus/remote.h). It changes nothing.
 * pending is the recorder's own "keep recording" request. */
/* The button was pressed for this clip; the next press would end it. */
static int precapture_saved;
static int movie_raw_wanted(void)
{
    struct { unsigned action, accepted, enabled, format, verify, sound, pending, busy; } r;
    memset(&r, 0, sizeof(r));
    if (split_requested) return 0; /* Never repeat a stop on the other recorder. */
    r.action = 32; /* REMOTE_STATUS */
    ml_notify_cbr("5d4_raw_test", &r);
    return r.accepted && r.pending;
}

int plat_video_saving(void)
{
    return RECORDING_RAW && movie_posts > 0 && !movie_raw_wanted();
}

/* mlv_lite names a clip after the second it opens the file, and takes the
 * first free suffix. Note that suffix for the next seconds before pressing
 * Record: the clip is the noted name that exists afterwards. The start gives
 * up after 8 s. */
#define MOVIE_RAW_SECONDS 12
static signed char movie_raw_free[MOVIE_RAW_SECONDS];
static int movie_raw_second = -1;

static int movie_raw_path(char *native, int cap, int i, int number)
{
    char name[16];
    int n;
    if (movie_raw_name(name, sizeof(name), movie_raw_second + i, number) < 0) return -1;
    n = snprintf(native, (size_t)cap, "%s/%s", get_dcim_dir(), name);
    return n > 0 && n < cap ? 0 : -1;
}

static int movie_raw_exists(const char *native)
{
    uint32_t size = 0;
    return file_size32(native, &size) != -1;
}

static void movie_raw_note(void)
{
    struct tm now;
    char native[96];
    int i, number;
    LoadCalendarFromRTC(&now);
    movie_raw_second = now.tm_hour * 3600 + now.tm_min * 60 + now.tm_sec;
    for (i = 0; i < MOVIE_RAW_SECONDS; i++) {
        movie_raw_free[i] = -1;
        for (number = 0; number <= 26; number++) {
            if (movie_raw_path(native, sizeof(native), i, number) < 0) break;
            if (movie_raw_exists(native)) continue;
            movie_raw_free[i] = (signed char)number;
            break;
        }
    }
}

static void movie_find_clip(void)
{
    static const char *exts[] = { ".MOV", ".MP4", 0 };
    static const char *prefixes[] = { "MVI_", "IMG_", 0 };
    int i, id;
    video_last_clip[0] = 0;
    video_clip_volume = 0;
    if (split_requested) {
        char native[32] = {0};
        if (RECORDING || !split_started || !split_receipt ||
            split_receipt(native, sizeof(native)) != split_started ||
            strncmp(native, "A:", 2) || !movie_split_clip(native + 2) || !movie_raw_exists(native))
            return;
        strcpy(video_last_clip, native + 2);
        video_clip_volume = "cf";
        return;
    }
    if (movie_raw_second >= 0) {
        for (i = 0; i < MOVIE_RAW_SECONDS; i++) {
            char native[96];
            const char *path;
            if (movie_raw_free[i] < 0 || movie_raw_path(native, sizeof(native), i, movie_raw_free[i]) < 0 ||
                !movie_raw_exists(native))
                continue;
            path = strchr(native, ':');
            if (!path || path[1] != '/') continue;
            strncpy(video_last_clip, path + 1, sizeof(video_last_clip) - 1);
            return;
        }
        return;
    }
    /* Require the card's file counter to change; do not bind an older clip number. */
    for (id = 0; id < 2; id++) {
        struct card_info *card = get_card(id);
        char dcim[32];
        int found = 0;
        if (!movie_counter_moved(id)) continue;
        snprintf(dcim, sizeof(dcim), "%s:/DCIM/%03d%s", card->drive_letter, card->folder_number, get_dcim_dir_suffix());
        for (i = 0; prefixes[i] && !found; i++)
            found = dcim_logical_file(dcim, prefixes[i], card->file_number, exts,
                                      video_last_clip, (int)sizeof(video_last_clip)) == 0;
        if (!found)
            found = dcim_numbered_file(dcim, card->file_number, exts, video_last_clip, (int)sizeof(video_last_clip)) == 0;
        if (found) {
            video_clip_volume = id ? "sd" : "cf";
            return;
        }
        video_last_clip[0] = 0;
    }
}

const char *plat_clip_volume(const char *logical)
{
    return logical && video_last_clip[0] && !strcmp(logical, video_last_clip) ? video_clip_volume : 0;
}

int plat_video_start(void)
{
    int waited = 0, id;
    const char *block = plat_video_block_reason();
    if (block && block[0]) return -1;
    if (RECORDING) return -1;
    movie_raw_second = -1;
    split_requested = get_config_var("raw4k2c.enabled") != 0;
    split_started = 0;
    if (split_requested) {
        char unused[32];
        if (plat_video_backend_block(MOVIE_REC_RAW)) return -1;
        split_before = split_receipt(unused, sizeof(unused));
    } else if (get_config_var("raw.video.enabled")) movie_raw_note();
    for (id = 0; id < 2; id++) {
        struct card_info *card = get_card(id);
        video_file_before[id] = card ? card->file_number : -1;
    }
    video_last_clip[0] = 0;
    movie_posts = 0;
    movie_confirm_ms = 0;
    movie_post_ms = (uint32_t)plat_now_ms();
    movie_awaiting_start = 1;
    precapture_saved = 0;
    fake_simple_button(MCP_BGMT_REC);
    while (!RECORDING && waited < 2000) {
        msleep(50);
        waited += 50;
    }
    return plat_video_start_poll();
}
int plat_video_start_poll(void)
{
    if (RECORDING) {
        movie_awaiting_start = 0;
        if (!movie_confirm_ms) movie_confirm_ms = (uint32_t)plat_now_ms();
        /* Canon's recorder ran after all: its clip follows the file counter. */
        if (RECORDING_H264) {
            movie_raw_second = -1;
            split_requested = 0;
        } else if (split_requested && split_receipt && !split_started) {
            char unused[32];
            unsigned current = split_receipt(unused, sizeof(unused));
            unsigned next = split_before + 1u;
            if (current == (next ? next : 1u)) split_started = current;
        }
        return 0;
    }
    if (!movie_awaiting_start) return -1;
    if (movie_start_result(0, movie_since(movie_post_ms)) < 0) {
        movie_awaiting_start = 0;
        return -1;
    }
    return 1;
}
void plat_last_clip(char *out, int cap)
{
    if (!out || cap < 1) return;
    out[0] = 0;
    if (!video_last_clip[0]) movie_find_clip();
    if (!video_last_clip[0]) return;
    strncpy(out, video_last_clip, (size_t)cap - 1);
    out[cap - 1] = 0;
}
int plat_video_stop(void)
{
    int waited = 0;
    if (RECORDING && !movie_confirm_ms) movie_confirm_ms = (uint32_t)plat_now_ms();
    /* The PC gives up after 8 s without an answer. ML RAW can save for longer
     * on a slow card: answer at once while it saves, ask again later. */
    if (plat_video_saving()) return -1;
    while (RECORDING && waited < 5000) {
        const char *block = plat_video_block_reason();
        int raw = plat_video_recorder() == MOVIE_REC_RAW;
        int wanted = raw && movie_posts ? movie_raw_wanted() : 1;
        int since = movie_posts ? movie_since(movie_post_ms) : 0;
        int act;
        act = raw ? movie_raw_stop_action(1, movie_since(movie_confirm_ms), movie_posts, since, wanted)
                  : movie_stop_action(1, movie_since(movie_confirm_ms), movie_posts, since);
        if (act == MOVIE_STOP_POST) {
            /* A blocked button is not a press. Leave and let the worker retry.
             * While waiting it does not matter: Canon locks its UI as it stops. */
            if (block && block[0]) break;
            fake_simple_button(MCP_BGMT_REC);
            if (movie_posts < 2) movie_posts++;
            movie_post_ms = (uint32_t)plat_now_ms();
        }
        if (wanted && movie_posts >= 2 && movie_since(movie_post_ms) > 500) break;
        msleep(50);
        waited += 50;
    }
    if (RECORDING) return -1;
    movie_posts = 0;
    movie_awaiting_start = 0;
    movie_confirm_ms = 0;
    waited = 0;
    while (!split_requested && movie_raw_second < 0 && !movie_counter_moved(0) && !movie_counter_moved(1) &&
           waited < 3000) {
        msleep(50);
        waited += 50;
    }
    movie_find_clip();
    return 0;
}
/* Mirrors imac_preview() in src/vram.c: the 5D4 port maps completed Imac
 * frames only in movie-mode Live View at 25 fps with nothing drawn over it. */
const char *plat_lv_unmapped_reason(void)
{
    if (lv_paused) return "Live View is paused";
    if (!lv) return "Live View is off";
    if (!is_movie_mode()) return "Live View frames are only mapped in movie mode on this port";
    if (video_mode_fps != 25) return "Live View frames are only mapped at 25 fps on this port";
    if (RECORDING) return "Live View frames are not mapped while recording";
    if (ext_monitor_hdmi) return "Live View frames are not mapped with an external monitor";
    if (gui_state != 0 || gui_menu_shown()) return "Live View frames are not mapped while a menu is open";
    return NULL;
}
int plat_lv_enable(void)
{
    int waited = 0;
    if (get_halfshutter_pressed()) return -1;
    force_liveview();
    /* Frames are mapped some time after the LV flag rises. */
    while (waited < 3000 && (!lv || (!plat_lv_unmapped_reason() && plat_lv_geometry(0, 0, 0, 0, 0) < 0))) {
        msleep(50);
        waited += 50;
    }
    return 0;
}
int plat_lv_disable(void) { close_liveview(); return 0; }
int plat_lv_geometry(int *w, int *h, int *pitch, char *fmt, int fcap)
{
    struct vram_info *v = get_yuv422_vram();
    int row;
    if (!v || !v->vram || v->width < 2 || v->width > 4096 || v->height < 1 || v->height > 4096) return -1;
    row = v->pitch > 0 ? v->pitch : v->width * 2;
    if (row < v->width * 2 || row > 16384) return -1;
    if (w) *w = v->width;
    if (h) *h = v->height;
    if (pitch) *pitch = row;
    if (fmt && fcap > 1) {
        strncpy(fmt, "yuv", (size_t)fcap - 1);
        fmt[fcap - 1] = 0;
    }
    return 0;
}
int plat_lv_frame(uint8_t *buf, int cap, int *len, int *w, int *h, char *fmt, int fcap, int *truncated, int *pitch_out)
{
    struct vram_info *v = get_yuv422_vram();
    int pitch, rows, nbytes, full_h;
    if (!v || !v->vram || !buf || cap < 2) return -1;
    if (v->width < 2 || v->width > 4096 || v->height < 1 || v->height > 4096) return -1;
    pitch = v->pitch > 0 ? v->pitch : v->width * 2;
    if (pitch < v->width * 2 || pitch > 16384) return -1;
    full_h = v->height;
    rows = cap / pitch;
    if (rows > full_h) rows = full_h;
    if (rows < 1) return -1;
    nbytes = rows * pitch;
    memcpy(buf, v->vram, (size_t)nbytes);
    *len = nbytes;
    *w = v->width;
    *h = rows;
    if (truncated) *truncated = rows < full_h;
    strncpy(fmt, "yuv", (size_t)fcap - 1);
    fmt[fcap - 1] = 0;
    if (pitch_out) *pitch_out = pitch;
    return 0;
}
/* 1 GB of RAM. The first 16 KB are the CPU's own memory. Registers and ROM lie elsewhere. */
const uint8_t *plat_main_ram(uint32_t address, uint32_t length)
{
    if (address < 0x4000 || address >= 0x40000000u || length > 0x40000000u - address) return 0;
    return (const uint8_t *)address;
}
int plat_display_set(int enabled)
{
    /* ML's display_on() and display_off() are empty on this camera. These are Canon's
     * GUILock_TurnOnDisplay and GUILock_TurnOffDisplay, which queue the change for Canon's display task. */
    if (!ML5D4_CHECK(0xfe495f14, 0x294338f1u) ||
        !ML5D4_CHECK(0xfe496278, 0x877a6d7fu)) return -1;
    if (display_is_on() != !!enabled) ((void (*)(void))(enabled ? 0xfe495f15 : 0xfe496279))();
    for (int i = 0; i < 20 && display_is_on() != !!enabled; i++) msleep(50);
    display_enabled = enabled ? 1 : 0;
    return 0;
}
int plat_display_observed(void)
{
    (void)display_enabled;
    return display_is_on() ? 1 : 0;
}
int plat_autosleep_timeout(int *seconds)
{
    if (!seconds) return -1;
    *seconds = auto_power_off_time;
    return 0;
}
int plat_movie_observed(int *movie, int *resolution, int *fps)
{
    if (movie) *movie = is_movie_mode() ? 1 : 0;
    if (resolution) *resolution = video_mode_resolution;
    if (fps) *fps = video_mode_fps;
    return 0;
}
void plat_delay_ms(int ms)
{
    if (ms < 0) return;
    if (ms > 10000) ms = 10000;
    if (ms) msleep(ms);
}
int plat_focus_af(int timeout_ms, int *confirmed, int *waited_ms, int *applied_ms)
{
    int waited = 0;
    if (timeout_ms < 100) timeout_ms = 100;
    if (timeout_ms > 10000) timeout_ms = 10000;
    if (confirmed) *confirmed = 0;
    if (applied_ms) *applied_ms = timeout_ms;
    SW1(1, 50);
    while (waited < timeout_ms) {
        if (get_focus_confirmation()) {
            if (confirmed) *confirmed = 1;
            break;
        }
        msleep(50);
        waited += 50;
    }
    SW1(0, 0);
    if (waited_ms) *waited_ms = waited;
    return 0;
}
const char *plat_focus_drive_block(void)
{
    if (lv && !is_manual_focus() && is_continuous_af())
        return is_movie_mode() ? "Canon's Movie Servo AF is on and moves the lens itself; use photo mode or set movie_servo_af off"
                               : "Canon's continuous AF is on and moves the lens itself; turn it off on the body";
    return "focus drive needs Live View, the lens on AF, and no Canon recording";
}
static int focus_drive_ready(void)
{
    return lv && !lv_paused && !is_manual_focus() && !is_continuous_af() && !RECORDING_H264 &&
           !ml_shutdown_requested && !get_halfshutter_pressed() && lens_info.job_state == 0;
}

/* Same request as Canon's remote lens drive (FE3D28A6): 1..3 near, 0x8001..0x8003
 * far. ML's own queue refuses the property on this body. One step at a time,
 * because more than a few queued requests crash some cameras. */
/* This body moves the lens but was never seen to send PROP_LV_FOCUS_DONE, so a
 * step without it gets a fixed quarter second. The whole call stays well under
 * the 8 s the PC waits for an answer. */
int plat_focus_drive(int near, int steps, int size, int *done, int *confirmed)
{
    int i, begin = get_ms_clock();
    if (done) *done = 0;
    if (confirmed) *confirmed = 0;
    if (steps < 1 || steps > 100 || size < 1 || size > 3) return -1;
    if (!prop_request_rom_ok() || !ML5D4_CHECK(LENS_DRIVE_CODE, 0x685c15e6u) ||
        !ML5D4_CHECK(LENS_DRIVE_LITERAL, 0x55def1b3u)) return -1;
    for (i = 0; i < steps; i++) {
        unsigned seen = mcp_focus_done_events;
        int t0;
        if (!focus_drive_ready()) return i ? -2 : -1;
        if (get_ms_clock() - begin > 5000) return -3;
        canon_prop_request(CANON_PROP_LENS_DRIVE, (near ? 0u : 0x8000u) + (unsigned)size);
        t0 = get_ms_clock();
        while (mcp_focus_done_events == seen) {
            if (get_ms_clock() - t0 > 250) break;
            msleep(10);
        }
        if (mcp_focus_done_events != seen && confirmed) *confirmed += 1;
        if (done) *done = i + 1;
    }
    return 0;
}
int plat_powersave(int prohibit)
{
    if (prohibit) powersave_prohibit();
    else powersave_permit();
    return 0;
}
/* raw_info is stale until raw_update_params() succeeds. Copying frame_size
 * bytes from an old pointer can run past the current mapping. */
static int raw_mapped(void)
{
    if (!lv || !raw_lv_is_enabled()) return 0;
    if (!raw_update_params()) return 0;
    if (!raw_info.buffer || raw_info.frame_size <= 0) return 0;
    if (raw_info.width < 1 || raw_info.width > 8192 || raw_info.height < 1 || raw_info.height > 8192) return 0;
    if (raw_info.pitch < 1) return 0;
    if ((uint64_t)raw_info.pitch * (uint64_t)raw_info.height > (uint64_t)raw_info.frame_size) return 0;
    return 1;
}
int plat_raw_frame_size(void)
{
    return raw_mapped() ? raw_info.frame_size : 0;
}
int plat_playback_active(void) { return is_play_or_qr_mode(); }
int plat_raw_copy(uint8_t *buf, int cap, int *len, int *w, int *h, int *pitch, int *bpp, int *truncated)
{
    int n;
    void *src;
    if (!buf || cap < 1 || !raw_mapped()) return -1;
    n = raw_info.frame_size;
    src = raw_info.buffer;
    *truncated = 0;
    if (n > cap) {
        n = cap;
        *truncated = 1;
    }
    /* Refuse if the mapping moved or shrank between the check and the copy. */
    if (!src || raw_info.buffer != src || raw_info.frame_size < n) return -1;
    memcpy(buf, src, (size_t)n);
    *len = n;
    *w = raw_info.width;
    *pitch = raw_info.pitch;
    *bpp = raw_info.bits_per_pixel;
    *h = raw_info.height;
    if (*truncated && *pitch > 0) {
        int rows = n / *pitch;
        if (rows < 1) rows = 1;
        if (rows < *h) *h = rows;
    }
    return 0;
}
int plat_raw_meta(int *black, int *white, uint32_t *cfa, int area[4])
{
    int i;
    if (black) *black = raw_info.black_level > 0 ? raw_info.black_level : -1;
    if (white) *white = (raw_info.white_level > 0 && raw_info.white_level > raw_info.black_level) ? raw_info.white_level : -1;
    if (cfa) *cfa = raw_info.cfa_pattern > 0 ? (uint32_t)raw_info.cfa_pattern : 0;
    for (i = 0; area && i < 4; i++) area[i] = -1;
    if (area &&
        raw_info.active_area.x1 >= 0 && raw_info.active_area.y1 >= 0 &&
        raw_info.active_area.x2 > raw_info.active_area.x1 &&
        raw_info.active_area.y2 > raw_info.active_area.y1 &&
        raw_info.active_area.x2 < 20000 && raw_info.active_area.y2 < 20000) {
        area[0] = raw_info.active_area.y1;
        area[1] = raw_info.active_area.x1;
        area[2] = raw_info.active_area.y2;
        area[3] = raw_info.active_area.x2;
    }
    return 0;
}
static const char *ml_allow[] = {
    "module.autoload", "module.console", "battery.drain.rate.rev", "card.test",
    "cf.workaround", "movie.card"
};
#define ML_KEYS 6

static int ml_allowed(const char *key)
{
    int i;
    for (i = 0; i < ML_KEYS; i++) if (strcmp(ml_allow[i], key) == 0) return 1;
    return 0;
}

int plat_ml_setting_count(void) { return ML_KEYS; }
int plat_ml_setting_desc(int i, char *key, int kcap, int *value, int *defv)
{
    if (i < 0 || i >= ML_KEYS) return -1;
    strncpy(key, ml_allow[i], (size_t)kcap - 1);
    key[kcap-1] = 0;
    *value = get_config_var(ml_allow[i]);
    *defv = 0;
    return 0;
}
int plat_ml_setting_get(const char *key, int *value)
{
    if (!ml_allowed(key)) return -1;
    *value = get_config_var(key);
    return 0;
}
int plat_ml_setting_set(const char *key, int value)
{
    if (!ml_allowed(key)) return -1;
    /* Canon's movies: 0 Canon's card, 1 CF, 2 SD, 3 USB. It must not change during a clip. */
    if (strcmp(key, "movie.card") == 0 && (value < 0 || value > 3 || RECORDING)) return -1;
    return set_config_var(key, value) ? 0 : -1;
}
int plat_ml_setting_save(void) { config_save(); return 0; }

extern struct menu *menu_get_root(void);
static int menu_in(const struct menu *m, const char *name)
{
    int up;
    for (up = 0; m && up < 8; up++, m = m->parent_menu)
        if (strcmp(m->name, name) == 0) return 1;
    return 0;
}

static const struct menu *menu_named(const struct menu *m)
{
    while (m && m->no_name_lookup) m = m->next;
    return m;
}

/* The same entries that ML's own look-up by name finds. The tree only changes while modules load. */
int plat_ml_menu_next(mcp_menu_item *it)
{
    const struct menu *m = it->at_menu;
    const struct menu_entry *e = it->at_entry;
    if (m) e = e->next;
    else if ((m = menu_named(menu_get_root()))) e = m->children;
    for (;;) {
        while (e && e->placeholder) e = e->next;
        if (e || !m) break;
        if ((m = menu_named(m->next))) e = m->children;
    }
    if (!e) return 0;
    it->at_menu = m;
    it->at_entry = e;
    it->menu = m->name;
    it->name = e->name;
    it->choices = (const char *const *)e->choices;
    it->number = IS_ML_PTR(e->priv) && !((uintptr_t)e->priv & 3);
    it->value = it->number ? *(int *)e->priv : 0;
    it->min = e->min;
    it->max = e->max;
    it->handler = e->select != 0;
    it->starts = e->select == run_in_separate_task || e->select == (menu_select_func)menu_open_submenu;
    it->action = e->icon_type == IT_ACTION || e->icon_type == IT_SUBMENU;
    it->hidden = e->shidden;
    it->draws = e->update != 0;
    it->own = menu_in(m, "MCP") || mcp_menu_own(e->priv);
    it->modules = menu_in(m, "Modules") || menu_in(m, "Modules debug");
    it->mark = e->script_set;
    return 1;
}

/* The row that has the focus in a menu, or on the open ML page when menu is 0. ML's page in
 * Canon's menu keeps these marks up to date twice a second. */
int plat_ml_menu_row(const char *menu, const char **in, const char **name)
{
    const struct menu *m;
    const struct menu_entry *e;
    for (m = menu_named(menu_get_root()); m; m = menu_named(m->next)) {
        if (menu ? strcmp(m->name, menu) != 0 : !m->selected) continue;
        for (e = m->children; e; e = e->next)
            if (e->selected && !e->placeholder) {
                *in = m->name;
                *name = e->name;
                return 1;
            }
    }
    return 0;
}

int plat_ml_menu_text(const char *menu, const char *entry, char *text, int cap)
{
    struct menu_display_info info;
    char *shown;
    memset(&info, 0, sizeof(info));
    shown = menu_get_str_value_from_script(menu, entry, &info);
    if (!shown) return -1;
    strncpy(text, shown, (size_t)cap - 1);
    text[cap - 1] = 0;
    return 0;
}

int plat_ml_menu_write(const char *menu, const char *entry, int value)
{
    return menu_set_value_from_script(menu, entry, value) == 1;
}

int plat_ml_menu_recording(void) { return RECORDING; }
int plat_ml_config(const char *key) { return get_config_var(key); }

/* longexp.mo is optional too. longexp_run(1) starts, longexp_run(0) stops. 1 = done, 0 = refused. */
extern int longexp_run(int) __attribute__((weak));
static struct { char tag[8]; int (*volatile run)(int); } creative = { "LONGEXP", longexp_run };
/* silent.mo: hdrplus_run(1) merges the last burst, hdrplus_run(0) cancels. 1 = done, 0 = refused. */
extern int hdrplus_run(int) __attribute__((weak));
static struct { char tag[8]; int (*volatile run)(int); } hdrplus = { "HDRPLUS", hdrplus_run };
extern int hfr_clip_run(void) __attribute__((weak));
static int (*volatile hfr_start)(void) = hfr_clip_run;
const char *plat_ml_menu_run(int action)
{
    if (action == ML_RUN_HFR) {
        if (!hfr_start) return "load hfr_clip first";
        if (RECORDING || get_config_var("raw.video.enabled") || get_config_var("raw4k2c.enabled") ||
            !hfr_start()) return "use idle HFR movie Live View with both RAW switches off";
        return 0;
    }
    if (action == ML_RUN_HDR || action == ML_RUN_HDR_CANCEL) {
        int (*run)(int) = hdrplus.run;
        if (!run) return "the HDR+ module with a merge command is not loaded";
        if (action == ML_RUN_HDR && (RECORDING || lv)) return "leave Live View and stop recording first";
        if (run(action == ML_RUN_HDR)) return 0;
        return action == ML_RUN_HDR ? "the camera is busy or a merge is already running" : "no merge is running";
    }
    if (action != ML_RUN_PRECAPTURE) {
        int (*run)(int) = creative.run;
        if (!run) return "the creative modes module is not loaded";
        if (action == ML_RUN_MAKE && RECORDING) return "a recording is active";
        if (run(action == ML_RUN_MAKE)) return 0;
        return action == ML_RUN_MAKE ? "a picture is already being made" : "no picture is being made";
    }
    if (plat_video_recorder() != MOVIE_REC_RAW) return "ML RAW is not recording";
    if (menu_get_value_from_script("RAW video", "Pre-record") <= 0) return "pre-record is off";
    if (menu_get_value_from_script("RAW video", "Pre trigger") != 0) return "the pre-capture trigger is not the REC button";
    if (movie_posts || precapture_saved || !movie_raw_wanted()) return "the clip is already saved or stopping";
    const char *block = plat_video_block_reason();
    if (block && block[0]) return block;
    precapture_saved = 1;
    fake_simple_button(MCP_BGMT_REC);
    return 0;
}

/* dot_tune.mo is optional: a weak import is 0 when that module is not loaded.
 * module_get_symbol() cannot do this, ML drops its symbols after loading. */
extern int dot_tune_report(int *, int8_t *) __attribute__((weak));
extern int dot_tune_start(void) __attribute__((weak));
extern int dot_tune_cancel(void) __attribute__((weak));
extern int dot_tune_halfpress(int) __attribute__((weak));
extern int dot_tune_set(int, int, int, int) __attribute__((weak));
static struct {
    char tag[8];
    int (*volatile report)(int *, int8_t *);
    int (*volatile start)(void);
    int (*volatile cancel)(void);
    int (*volatile halfpress)(int);
    int (*volatile set)(int, int, int, int);
} dottune = { "DOTTUNE", dot_tune_report, dot_tune_start, dot_tune_cancel, dot_tune_halfpress, dot_tune_set };

int plat_afma_get(mcp_afma *out)
{
    int v[9];
    int (*report)(int *, int8_t *) = dottune.report;
    if (!report) return -10;
    report(v, out->score);
    out->known = v[0]; out->mode = v[1]; out->wide = v[2]; out->tele = v[3];
    out->all = v[4]; out->scan = v[5]; out->result = v[6]; out->passes = v[7];
    return 0;
}

int plat_afma_set(int mode, int wide, int tele, int all)
{
    int (*set)(int, int, int, int) = dottune.set;
    int r;
    if (!set) return -10;
    r = set(mode, wide, tele, all);
    return r < 0 ? r : 0;
}

int plat_dottune(int start)
{
    int (*run)(void) = start ? dottune.start : dottune.cancel;
    int r;
    if (!run) return -10;
    r = run();
    return r == 0 ? -7 : r < 0 ? r : 0;
}

int plat_halfpress(int hold_ms, int *seen)
{
    int (*press)(int) = dottune.halfpress;
    int t, r;
    *seen = 0;
    if (!press) return -10;
    r = press(1);
    if (r < 0) return r;
    for (t = 0; t < hold_ms; t += 20) {
        if (get_halfshutter_pressed()) *seen = 1;
        msleep(20);
    }
    press(0);
    return 0;
}
static void module_flag_path(const char *name, char *path, int cap)
{
    const char *dir = get_config_dir();
    int i = 0;
    int j = 0;
    if (!dir) dir = "";
    while (dir[j] && i < cap - 8) path[i++] = dir[j++];
    j = 0;
    while (name[j] && i < cap - 4) path[i++] = name[j++];
    path[i++] = '.';
    path[i++] = 'e';
    path[i++] = 'n';
    path[i] = 0;
}

int plat_module_count(void)
{
    int i, n = 0;
    for (i = 0; i < 64; i++) {
        const char *nm = module_get_name(i);
        if (nm && nm[0]) n++;
    }
    return n;
}
int plat_module_desc(int i, char *name, int ncap, int *enabled, int *loaded)
{
    int slot, seen = 0;
    for (slot = 0; slot < 64; slot++) {
        const char *nm = module_get_name(slot);
        if (!nm || !nm[0]) continue;
        if (seen++ != i) continue;
        strncpy(name, nm, (size_t)ncap - 1);
        name[ncap-1] = 0;
        {
            char path[160];
            module_flag_path(nm, path, (int)sizeof(path));
            *enabled = is_file(path) ? 1 : 0;
        }
        *loaded = -1;
        return 0;
    }
    return -1;
}
int plat_module_set_enabled(const char *name, int enabled)
{
    char path[160];
    int n;
    int on;
    if (!name || !name[0]) return -1;
    n = module_get_number(name);
    if (n < 0) return -1;
    module_flag_path(name, path, (int)sizeof(path));
    on = is_file(path) ? 1 : 0;
    if (on == (enabled ? 1 : 0)) return 0;
    toggle_module_enabled(n);
    return 0;
}
int plat_is_fake(void) { return 0; }
const char *plat_backend_name(void) { return "ml"; }
const char *plat_unavailable_reason(const char *tool)
{
    const char *common = mcp_common_unavailable(tool);
    if (common) return common;
    if (strcmp(tool, "photo_bracket") == 0)
        return "exposure compensation has no validated Canon setter on this port";
    return NULL;
}
#endif
