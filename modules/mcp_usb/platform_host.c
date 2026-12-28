#ifdef MCP_HOST
#include "mcp_priv.h"
#include "../rawusb/rawusb.h"
#include <time.h>

#define MCP_FS_FILES 64
#ifndef MCP_FS_DATA
#define MCP_FS_DATA 1048576
#endif

typedef struct {
    int used;
    char volume[4];
    char path[176];
    int is_dir;
    uint32_t size;
    uint32_t mtime;
    int oversize;
    uint8_t data[MCP_FS_DATA];
} fake_file;

static fake_file files[MCP_FS_FILES];
static int writes_unlocked = 1;
static int profile = 4;
static int fake_lv;
int fake_recording;
static int fake_clip_n;
static char fake_clip[40];
char plat_host_clip_drive = 'B';
static char fake_mode[8] = "photo";
static char fake_exposure[8] = "M";
static int fake_iso = 100;
static int fake_ae;
static int fake_aperture = 400;
static int fake_shutter = 100;
static int fake_actuations = 1000;
static int fake_remaining = 250;
static int fake_kelvin = 5200;
static int fake_drive;
static int fake_af_mode;
static int fake_metering = 3;
static int fake_audio = 2; /* Canon sound mode: 1 off, 2 auto, 3 manual */
static int fake_expsim;
/* Set clock, held fixed so the readback is exact; 0 reads the host's local time. */
static int fake_rtc_set;
static struct tm fake_rtc;
/* Picture styles in src/picstyle.c order for 5D4 (NUM_PICSTYLES 11). */
#define FAKE_STYLES 11
static const char *const fake_style_names[FAKE_STYLES] = {
    "Auto", "Standard", "Portrait", "Landscape", "Fine Detail", "Neutral", "Faithful",
    "Monochrome", "UserDef1", "UserDef2", "UserDef3"
};
#define FAKE_STYLE_MONO 7
static int fake_style = 1;
static int fake_ps_contrast[FAKE_STYLES];
static int fake_ps_sharpness[FAKE_STYLES] = {3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3};
static int fake_ps_saturation[FAKE_STYLES];
static int fake_ps_color_tone[FAKE_STYLES];
static char fake_wb_mode[16] = "auto";
static int fake_wb_gm;
static int fake_wb_ba;
static int fake_autosleep_s = 30;
static int fake_shot = 1;
static int fake_display = 1;
#define ML_KEYS 6
/* Mirrors ml_allow in platform_ml.c; MCP policy keys are never host-settable. */
static int ml_vals[ML_KEYS];
static const char *ml_keys[ML_KEYS] = {
    "module.autoload", "module.console", "battery.drain.rate.rev", "card.test",
    "cf.workaround", "movie.card"
};
static int ml_defs[ML_KEYS] = {0, 0, 108, 1, 0, 0};
static int modules_en[4] = {1, 1, 0, 1};
static const char *module_names[4] = {"mcpusb", "rawusb", "lua", "mlv_lite"};
static uint32_t media_gen = 1;
static int clock_ms = 1000;
static uint64_t fake_free_override = ~(uint64_t)0;
/* 0 normal, 1 busy, 2 invalid, 3 unsupported model. */
static int shoot_mode;
static uint32_t shoot_bytes = 48u * 1024u * 1024u;
static int shoot_quality = 0x3010000;

static fake_file *find_file(const char *native)
{
    int i;
    char vol[4];
    const char *path;
    if (!native || !native[0]) return NULL;
    vol[0] = native[0] == 'A' ? 'c' : 's';
    vol[1] = native[0] == 'A' ? 'f' : 'd';
    vol[2] = 0;
    path = native + 2;
    if (path[0] == 0) path = "/";
    for (i = 0; i < MCP_FS_FILES; i++) {
        if (files[i].used && strcmp(files[i].volume, vol) == 0 && strcmp(files[i].path, path) == 0)
            return &files[i];
    }
    return NULL;
}

static fake_file *alloc_file(void)
{
    int i;
    for (i = 0; i < MCP_FS_FILES; i++)
        if (!files[i].used) return &files[i];
    return NULL;
}

static void seed_fs(void)
{
    fake_file *f;
    memset(files, 0, sizeof(files));
    f = alloc_file();
    f->used = 1; strcpy(f->volume, "sd"); strcpy(f->path, "/"); f->is_dir = 1;
    f = alloc_file();
    f->used = 1; strcpy(f->volume, "cf"); strcpy(f->path, "/"); f->is_dir = 1;
    f = alloc_file();
    f->used = 1; strcpy(f->volume, "sd"); strcpy(f->path, "/DCIM"); f->is_dir = 1;
    f = alloc_file();
    f->used = 1; strcpy(f->volume, "sd"); strcpy(f->path, "/DCIM/README.TXT");
    memcpy(f->data, "5D4 MCP fake volume\n", 20); f->size = 20; f->mtime = 1;
    f = alloc_file();
    f->used = 1; strcpy(f->volume, "cf"); strcpy(f->path, "/DCIM"); f->is_dir = 1;
    memcpy(ml_vals, ml_defs, sizeof(ml_vals));
}

static int seeded;
static void ensure_seed(void)
{
    if (!seeded) { seed_fs(); seeded = 1; }
}

int plat_now_ms(void) { return clock_ms++; }
int plat_task_max(void) { return 2; }
int plat_cpu_percent(int *percent) { *percent = 37; return 0; }
int plat_aperture_range(int *min, int *max) { *min = 200; *max = 2200; return 0; }
int fake_asserts = -1, fake_crashes;
void plat_fault_counts(int *canon, int *ml) { *canon = fake_asserts; *ml = fake_crashes; }
/* rawusb.mo stand-in: 0 not loaded, 1 works, 2 busy, 3 stops after the first
 * file of a core update, 4 the loaded probe is still in use. */
int fake_rawusb = 1, fake_probe_loads;
char plat_ml_drive(void) { return 0; }
int plat_rawusb_ready(void) { return fake_rawusb != 0; }
uint32_t plat_rawusb_crc(const uint8_t *data, uint32_t len)
{
    uint32_t crc = ~0u;
    int bit;
    while (len--)
        for (crc ^= *data++, bit = 0; bit < 8; bit++) crc = (crc >> 1) ^ (0xedb88320u & -(crc & 1));
    return ~crc;
}
int plat_rawusb_apply(const uint8_t *data, uint32_t len, uint32_t page)
{
    int files_done = 0;
    if (fake_rawusb != 1 && fake_rawusb != 3 && !(fake_rawusb == 4 && page != RAWUSB_RELOAD_PROBE)) return 0;
    while (len) {
        char name[10] = {0}, target[40], backup[40];
        uint32_t rec = len, crc, i;
        if (page == RAWUSB_UPDATE) {
            memcpy(&rec, data, 4);
            data += 4;
            len -= 4;
        }
        if (rec <= 13 || rec > len) return 0;
        memcpy(name, data, 9);
        memcpy(&crc, data + 9, 4);
        if (plat_rawusb_crc(data + 13, rec - 13) != crc) return 0;
        if (page == RAWUSB_RELOAD_PROBE) {
            if (strcmp(name, "rawprobe") != 0) return 0;
            fake_probe_loads++;
            return 1;
        }
        if (strcmp(name, "@boot") == 0) strcpy(target, "B:/AUTOEXEC.BIN");
        else if (strcmp(name, "@symbols") == 0) strcpy(target, "B:/ML/MODULES/5D4_133.SYM");
        else {
            for (i = 0; name[i]; i++) if (name[i] >= 'a' && name[i] <= 'z') name[i] = (char)(name[i] - 32);
            snprintf(target, sizeof(target), "B:/ML/MODULES/%s.MO", name);
        }
        strcpy(backup, target);
        strcpy(strrchr(backup, '.'), ".BAK");
        if (plat_fs_exists(target)) {
            if (plat_fs_exists(backup)) plat_fs_remove(backup);
            if (plat_fs_rename(target, backup) < 0) return 0;
        }
        if (plat_fs_write_all(target, data + 13, rec - 13) < 0) return 0;
        if (fake_rawusb == 3 && ++files_done == 1) return 0;
        data += rec;
        len -= rec;
    }
    return 1;
}
int plat_task_at(int id, char *name, int ncap, uint32_t *pri, uint32_t *state, uint32_t *wait_id)
{
    const char *src = id == 1 ? "idle" : id == 2 ? "mcpusb" : NULL;
    int i;
    if (!src || !name || ncap < 2) return -1;
    for (i = 0; src[i] && i + 1 < ncap; i++) name[i] = src[i];
    name[i] = 0;
    if (pri) *pri = id == 1 ? 0 : 16;
    if (state) *state = 0;
    if (wait_id) *wait_id = id == 1 ? 0 : 1;
    return 0;
}
uint32_t plat_unix_time(void) { return (uint32_t)time(NULL); }
void mcp_media_bump(void) { media_gen++; }
void plat_identity(char *model, int mcap, char *serial, int scap, char *fw, int fcap,
                   char *mlver, int mlcap, char *build, int bcap, char *boot, int bootcap)
{
    strncpy(model, "5D4", (size_t)mcap - 1);
    strncpy(serial, "FAKE5D4", (size_t)scap - 1);
    strncpy(fw, "1.3.3", (size_t)fcap - 1);
    strncpy(mlver, "mcp-sim", (size_t)mlcap - 1);
    strncpy(build, "host-sim", (size_t)bcap - 1);
    strncpy(boot, "boot-sim-1", (size_t)bootcap - 1);
    model[mcap-1]=serial[scap-1]=fw[fcap-1]=mlver[mlcap-1]=build[bcap-1]=boot[bootcap-1]=0;
}
void plat_state(char *conn, char *mode, char *lv, char *activity, char *power, int *revision, int *sample_ms)
{
    strcpy(conn, mcp_lease_active ? "ml_ready" : "ptp_ready");
    strcpy(mode, fake_mode);
    strcpy(lv, fake_lv ? "on" : "off");
    strcpy(activity, fake_recording ? "recording" : "idle");
    strcpy(power, "awake");
    *revision = mcp_state_revision;
    *sample_ms = plat_now_ms();
}
int plat_is_recording(void) { return fake_recording; }
int plat_raw_standby_ending(void)
{
    /* Failpoints 40 and 41: a RAW standby that needs two more calls to end. */
    if (mcp_host_failpoint != 40 && mcp_host_failpoint != 41) return 0;
    mcp_host_failpoint = mcp_host_failpoint == 40 ? 41 : 0;
    return 1;
}
int plat_lv_on(void) { return fake_lv; }
int plat_battery_bars(int *bars) { *bars = 3; return 0; }
int plat_photo_job(void) { return 0; }

/* A pretend menu: MENU opens it, the dials change tab and row, a tap picks a row. */
static struct mcp_ui_state fake_ui = {0, 0, 1, 0, 1};
static int fake_row;
void plat_ui_state(struct mcp_ui_state *s) { *s = fake_ui; }
const char *plat_ui_refused(void) { return fake_recording ? "the camera is recording" : 0; }
int plat_ui_recent(void) { return 0; }
int plat_ui_button(int press, int release)
{
    (void)release;
    if (press == 0x06) {
        fake_ui.menu = !fake_ui.menu;
        fake_ui.gui_mode = fake_ui.menu ? 2 : 0;
    }
    if (!fake_ui.menu) return 0;
    if (press == 0x03 || press == 0x32) fake_ui.tab = fake_ui.tab % 28 + 1;
    if (press == 0x02 || press == 0x33) fake_ui.tab = (fake_ui.tab + 26) % 28 + 1;
    if (press == 0x01 || press == 0x36) fake_row = (fake_row + 1) % 6;
    if (press == 0x00 || press == 0x2F) fake_row = (fake_row + 5) % 6;
    return 0;
}
int plat_ui_tap(int x, int y)
{
    static const int first[] = {0, 0x0b, 0x10, 0x13, 0x18, 0x20, 0x12, 0x12, 0x12, 0x12};    /* by icon */
    if (fake_ui.menu && y < 50) fake_ui.tab = first[x / 72];
    if (fake_ui.menu && y >= 120) fake_row = (y - 120) / 52;
    return 0;
}
int plat_ui_screen(uint32_t *out, int cap, uint32_t *hash)
{
    int n = 0;
    uint32_t h = 2166136261u;
    for (int y = 0; y < MCP_UI_H; y++)
        for (int x = 0; x < MCP_UI_W; ) {
            int run = MCP_UI_W - x > 256 ? 256 : MCP_UI_W - x;
            uint32_t p = !fake_ui.menu ? 0 : y >= 120 && (y - 120) / 52 == fake_row ? 0x20A0F0 : 0x202020u + (uint32_t)fake_ui.tab;
            uint32_t word = p | (uint32_t)(run - 1) << 24;
            if (out && n < cap) out[n] = word;
            n++;
            x += run;
            h = (h ^ word) * 16777619u;
        }
    if (hash) *hash = h;
    return n;
}
int plat_battery_percent(int *pct) { *pct = 80; return 0; }
int plat_efic_temp(int *raw) { *raw = 42; return 0; }
int plat_efic_temp_c(int *celsius)
{
    if (!celsius) return -1;
    *celsius = 28; /* host-only fake; not a camera conversion */
    return 0;
}
int plat_restart(void) { return 0; }
int plat_shutter_lines(int sw1, int sw2, int hold_ms)
{
    (void)sw1;
    (void)sw2;
    (void)hold_ms;
    return 0;
}
int plat_lens_focal_mm(int *mm) { if (!mm) return -1; *mm = 50; return 0; }
int plat_lens_focus_cm(int *cm) { if (!cm) return -1; *cm = 150; return 0; }
int mcp_host_no_shutter_count;
int mcp_host_corrupt_publish;
int plat_shutter_count(int *count)
{
    if (!count) return -1;
    *count = fake_actuations;
    return 0;
}
int plat_shutter_count_per_shot(void) { return !mcp_host_no_shutter_count; }
int plat_shutter_count_lv(int *count) { if (!count) return -1; *count = 1200; return 0; }
int plat_remaining_shots(int *count) { if (!count) return -1; *count = fake_remaining; return 0; }
static uint64_t host_used(const char *volume)
{
    uint64_t n = 0;
    int i;
    ensure_seed();
    for (i = 0; i < MCP_FS_FILES; i++) {
        if (files[i].used && !files[i].is_dir && strcmp(files[i].volume, volume) == 0)
            n += files[i].size;
    }
    return n;
}
static uint64_t host_free(const char *volume)
{
    uint64_t base = 64ull * 1024ull * 1024ull;
    uint64_t used;
    if (fake_free_override != ~(uint64_t)0) return fake_free_override;
    used = host_used(volume ? volume : "sd");
    if (used >= base) return 0;
    return base - used;
}
int plat_shooting_free(uint64_t *bytes)
{
    if (!bytes) return -1;
    *bytes = host_free("sd");
    return 0;
}
int plat_free_mem(void) { return 1024 * 1024; }
int plat_writes_unlocked(void) { return writes_unlocked; }
void plat_set_writes_unlocked(int on) { writes_unlocked = on; }
int plat_profile(void) { return profile; }
void plat_set_profile(int p) { profile = p; }
int plat_read_grant_key(uint8_t *dst)
{
    const char *hex = getenv("CAMERA_MCP_SIM_KEY");
    if (!hex || strlen(hex) != 2 * MCP_GRANT_KEY_SIZE) return -1;
    for (unsigned i = 0; i < 2 * MCP_GRANT_KEY_SIZE; i++) {
        int c = hex[i];
        if (c >= '0' && c <= '9') c -= '0';
        else if (c >= 'a' && c <= 'f') c = c - 'a' + 10;
        else return -1;
        if ((i & 1) == 0) dst[i / 2] = (uint8_t)(c << 4);
        else dst[i / 2] |= (uint8_t)c;
    }
    return MCP_GRANT_KEY_SIZE;
}


char plat_drive_letter(const char *volume)
{
    return strcmp(volume, "cf") == 0 ? 'A' : 'B';
}

int plat_fs_present(const char *volume)
{
    ensure_seed();
    return strcmp(volume, "sd") == 0 || strcmp(volume, "cf") == 0;
}
void plat_test_set_free(uint64_t bytes) { fake_free_override = bytes; }
void plat_test_set_shoot_pool(int mode, uint32_t bytes, int quality)
{
    shoot_mode = mode;
    shoot_bytes = bytes;
    shoot_quality = quality;
}
void plat_shoot_pool(uint32_t *free_bytes, const char **reason, int *quality)
{
    if (quality) *quality = shoot_quality;
    if (shoot_mode == 3) {
        if (reason) *reason = "unsupported model";
        return;
    }
    if (shoot_mode == 1) {
        if (reason) *reason = "busy";
        return;
    }
    if (shoot_mode == 2) {
        if (reason) *reason = "invalid";
        return;
    }
    if (free_bytes) *free_bytes = shoot_bytes;
    if (reason) *reason = NULL;
}
int plat_fs_space(const char *volume, uint64_t *free_bytes, uint64_t *total_bytes, int *writable, uint32_t *generation)
{
    (void)volume;
    *free_bytes = host_free(volume);
    *total_bytes = 128ull * 1024 * 1024;
    *writable = 1;
    *generation = media_gen;
    return 0;
}
int plat_fs_stat(const char *native, int *is_dir, uint32_t *size, uint32_t *mtime, uint32_t *attr)
{
    fake_file *f;
    ensure_seed();
    f = find_file(native);
    if (!f) return -1;
    if (f->oversize) return -2;
    *is_dir = f->is_dir;
    *size = f->size;
    *mtime = f->mtime;
    *attr = f->is_dir ? 0x10 : 0x20;
    return 0;
}
int plat_host_dir_walks;
int plat_fs_walk(const char *native, int start, int limit, int ncap, int budget,
                 mcp_entry_fn visit, void *ctx, int *has_more, int *walked)
{
    int i, seen = 0, filled = 0;
    fake_file *dir;
    char prefix[MCP_PATH_MAX];
    const char *path;
    char vol[4];
    if (has_more) *has_more = 0;
    if (walked) *walked = 0;
    if (start < 0 || limit < 1 || !visit || ncap < 2) return -1;
    plat_host_dir_walks++;
    ensure_seed();
    dir = find_file(native);
    if (!dir || !dir->is_dir) return -1;
    vol[0] = native[0] == 'A' ? 'c' : 's';
    vol[1] = native[0] == 'A' ? 'f' : 'd';
    vol[2] = 0;
    path = native + 2;
    strncpy(prefix, path[0] ? path : "/", MCP_PATH_MAX - 1);
    prefix[MCP_PATH_MAX - 1] = 0;
    for (i = 0; i < MCP_FS_FILES; i++) {
        const char *rest;
        if (!files[i].used || strcmp(files[i].volume, vol) != 0) continue;
        if (strcmp(files[i].path, prefix) == 0) continue;
        if (strcmp(prefix, "/") == 0) {
            if (files[i].path[0] != '/') continue;
            rest = files[i].path + 1;
            if (strchr(rest, '/')) continue;
        } else {
            size_t plen = strlen(prefix);
            if (strncmp(files[i].path, prefix, plen) != 0 || files[i].path[plen] != '/') continue;
            rest = files[i].path + plen + 1;
            if (strchr(rest, '/')) continue;
        }
        if (seen < start) {
            seen++;
            continue;
        }
        if (filled >= limit || (budget && seen - start >= budget)) {
            if (has_more) *has_more = 1;
            break;
        }
        if ((int)strlen(rest) >= ncap) {
            seen++;
            continue;
        }
        visit(ctx, rest, files[i].is_dir, files[i].size, files[i].mtime);
        filled++;
        seen++;
    }
    if (walked) *walked = seen > start ? seen - start : 0;
    return filled;
}

int plat_fs_list(const char *native, int index, char *name, int ncap, int *is_dir, uint32_t *size, uint32_t *mtime)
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
    if (is_dir) *is_dir = di;
    if (size) *size = sz;
    if (mtime) *mtime = mt;
    return 1;
}
int plat_fs_mkdir(const char *native)
{
    fake_file *f;
    ensure_seed();
    if (find_file(native)) return 0;
    f = alloc_file();
    if (!f) return -1;
    memset(f, 0, sizeof(*f));
    f->used = 1;
    f->is_dir = 1;
    f->volume[0] = native[0] == 'A' ? 'c' : 's';
    f->volume[1] = native[0] == 'A' ? 'f' : 'd';
    strncpy(f->path, native + 2, MCP_PATH_MAX - 1);
    f->mtime = (uint32_t)plat_now_ms();
    media_gen++;
    return 0;
}
int plat_fs_create(const char *native, int exclusive)
{
    fake_file *f = find_file(native);
    ensure_seed();
    if (f && exclusive) return -1;
    if (!f) {
        f = alloc_file();
        if (!f) return -1;
        memset(f, 0, sizeof(*f));
        f->used = 1;
        f->volume[0] = native[0] == 'A' ? 'c' : 's';
        f->volume[1] = native[0] == 'A' ? 'f' : 'd';
        strncpy(f->path, native + 2, MCP_PATH_MAX - 1);
    }
    f->size = 0;
    f->mtime = (uint32_t)plat_now_ms();
    media_gen++;
    return 0;
}
int plat_fs_read(const char *native, uint32_t offset, uint8_t *buf, uint32_t len, uint32_t *got)
{
    fake_file *f = find_file(native);
    uint32_t n;
    if (!f || f->is_dir) return -1;
    if (offset > f->size) return -1;
    n = f->size - offset;
    if (n > len) n = len;
    /* plat_host_set_size() can claim more than is stored: read short past it. */
    if (offset >= MCP_FS_DATA) n = 0;
    else if (n > MCP_FS_DATA - offset) n = MCP_FS_DATA - offset;
    memcpy(buf, f->data + offset, n);
    *got = n;
    return 0;
}
static int short_write(const char *native)
{
    return mcp_host_failpoint == 6 && native && strstr(native, "/MCPSTG/");
}
int plat_fs_write_chunk(const char *native, uint32_t offset, const uint8_t *buf, uint32_t len)
{
    fake_file *f;
    ensure_seed();
    if (offset + len > MCP_FS_DATA) return -1;
    f = find_file(native);
    if (!f) {
        if (plat_fs_create(native, 0) < 0) return -1;
        f = find_file(native);
    }
    if (!f || f->is_dir) return -1;
    if (short_write(native)) {
        uint32_t n = len / 2u;
        mcp_host_failpoint = 0;
        if (n) {
            memcpy(f->data + offset, buf, n);
            if (offset + n > f->size) f->size = offset + n;
            f->mtime = (uint32_t)plat_now_ms();
            media_gen++;
        }
        return -1;
    }
    memcpy(f->data + offset, buf, len);
    if (offset + len > f->size) f->size = offset + len;
    f->mtime = (uint32_t)plat_now_ms();
    media_gen++;
    return 0;
}

int plat_fs_write_all(const char *native, const uint8_t *buf, uint32_t len)
{
    fake_file *f;
    ensure_seed();
    if (len > MCP_FS_DATA) return -1;
    f = find_file(native);
    if (!f) {
        if (plat_fs_create(native, 0) < 0) return -1;
        f = find_file(native);
    }
    if (!f) return -1;
    if (short_write(native)) {
        uint32_t n = len / 2u;
        mcp_host_failpoint = 0;
        if (n) {
            memcpy(f->data, buf, n);
            f->size = n;
            f->mtime = (uint32_t)plat_now_ms();
            media_gen++;
        }
        return -1;
    }
    memcpy(f->data, buf, len);
    f->size = len;
    f->mtime = (uint32_t)plat_now_ms();
    media_gen++;
    return 0;
}
int plat_fs_remove(const char *native)
{
    fake_file *f = find_file(native);
    if (!f) return -1;
    memset(f, 0, sizeof(*f));
    media_gen++;
    return 0;
}
int plat_fs_rename(const char *src, const char *dst)
{
    fake_file *f = find_file(src);
    if (!f) return -1;
    if (find_file(dst)) return -1;
    strncpy(f->path, dst + 2, MCP_PATH_MAX - 1);
    f->volume[0] = dst[0] == 'A' ? 'c' : 's';
    f->volume[1] = dst[0] == 'A' ? 'f' : 'd';
    media_gen++;
    return 0;
}
int plat_fs_copy(const char *src, const char *dst)
{
    fake_file *f = find_file(src);
    if (!f || f->is_dir) return -1;
    if (f->oversize) return -2;
    if (plat_fs_write_all(dst, f->data, f->size) < 0) return -1;
    return 0;
}
int plat_fs_probe(const char *native, int *isdir, uint32_t *size)
{
    fake_file *f;
    ensure_seed();
    f = find_file(native);
    if (!f || !isdir || !size) return -1;
    if (f->oversize) return -2;
    *isdir = f->is_dir;
    *size = f->size;
    return 0;
}
void plat_host_mark_oversize(const char *native)
{
    fake_file *f;
    ensure_seed();
    f = find_file(native);
    if (f && !f->is_dir) f->oversize = 1;
}
/* Host only: give a file a reported size past what the simulator stores,
 * such as a clip near 4 GiB. Reads beyond the stored bytes come back short. */
void plat_host_set_size(const char *native, uint32_t size)
{
    fake_file *f;
    ensure_seed();
    f = find_file(native);
    if (f && !f->is_dir) f->size = size;
}
int plat_fs_exists(const char *native) { return find_file(native) != NULL; }

static int host_live_allocs;

void *plat_alloc(uint32_t n)
{
    if (mcp_host_failpoint == 7) {
        if (mcp_host_fail_skip > 0) mcp_host_fail_skip--;
        else {
            mcp_host_failpoint = 0;
            return NULL;
        }
    }
    {
        void *p = malloc(n ? n : 1);
        if (p) host_live_allocs++;
        return p;
    }
}
void plat_free(void *p)
{
    if (p) host_live_allocs--;
    free(p);
}
int plat_host_live_allocs(void) { return host_live_allocs; }

/* 4K 25p MJPEG, PAL. Tests may replace the block and the video system. */
uint32_t fake_movie_block[MCP_MOVIE_WORDS] = {0, 3, 2500, 1, 0, 4, 0, 0};
int fake_movie_pal = 1;
int fake_movie_confirm = 1;
/* Set after an unconfirmed change; later changes are busy until a test clears it. */
int fake_movie_pending = 0;
int fake_movie_hdr = 0;
int fake_hfr = 0;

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
    static const int wr[] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
    _Static_assert(sizeof(groups) == sizeof(setting_keys) && sizeof(types) == sizeof(setting_keys) &&
                   sizeof(wr) / sizeof(wr[0]) == sizeof(setting_keys) / sizeof(setting_keys[0]),
                   "inconsistent Canon setting descriptors");
    if (i < 0 || i >= plat_setting_count()) return -1;
    strncpy(key, setting_keys[i], (size_t)kcap - 1);
    strncpy(group, groups[i], (size_t)gcap - 1);
    strncpy(type, types[i], (size_t)tcap - 1);
    key[kcap - 1] = group[gcap - 1] = type[tcap - 1] = 0;
    *writable = wr[i];
    return 0;
}
int fake_servo = 1;
int fake_card_cf, fake_no_cf;
int fake_quality_jpeg;
int plat_setting_get(const char *key, char *value, int vcap)
{
    mcp_out o;
    mcp_out_init(&o, value, vcap);
    if (strcmp(key, "iso") == 0) { mcp_put_i32(&o, fake_iso); return 0; }
    if (strcmp(key, "aperture") == 0) { mcp_put_i32(&o, fake_aperture); return 0; }
    if (strcmp(key, "shutter") == 0) { mcp_put_i32(&o, fake_shutter); return 0; }
    if (strcmp(key, "exposure_compensation") == 0) { mcp_put_i32(&o, fake_ae); return 0; }
    if (strcmp(key, "wb_kelvin") == 0) { mcp_put_i32(&o, fake_kelvin); return 0; }
    if (strcmp(key, "drive") == 0) { mcp_put_i32(&o, fake_drive); return 0; }
    if (strcmp(key, "af_mode") == 0) { mcp_put_i32(&o, fake_af_mode); return 0; }
    if (strcmp(key, "metering") == 0) { mcp_put_i32(&o, fake_metering); return 0; }
    if (strcmp(key, "picture_style") == 0) { strncpy(value, fake_style_names[fake_style], (size_t)vcap - 1); value[vcap - 1] = 0; return 0; }
    if (strcmp(key, "picture_style_contrast") == 0) { mcp_put_i32(&o, fake_ps_contrast[fake_style]); return 0; }
    if (strcmp(key, "picture_style_sharpness") == 0) { mcp_put_i32(&o, fake_ps_sharpness[fake_style]); return 0; }
    /* Monochrome has filter and toning effects instead; ML shows these as N/A. */
    if (strcmp(key, "picture_style_saturation") == 0) {
        if (fake_style == FAKE_STYLE_MONO) return -1;
        mcp_put_i32(&o, fake_ps_saturation[fake_style]);
        return 0;
    }
    if (strcmp(key, "picture_style_color_tone") == 0) {
        if (fake_style == FAKE_STYLE_MONO) return -1;
        mcp_put_i32(&o, fake_ps_color_tone[fake_style]);
        return 0;
    }
    if (strcmp(key, "wb_mode") == 0) { strncpy(value, fake_wb_mode, (size_t)vcap - 1); value[vcap - 1] = 0; return 0; }
    if (strcmp(key, "wb_shift_gm") == 0) { mcp_put_i32(&o, fake_wb_gm); return 0; }
    if (strcmp(key, "wb_shift_ba") == 0) { mcp_put_i32(&o, fake_wb_ba); return 0; }
    if (strcmp(key, "image_quality") == 0) { strncpy(value, fake_quality_jpeg ? "raw+large-fine" : "raw", (size_t)vcap - 1); value[vcap - 1] = 0; return 0; }
    if (strcmp(key, "movie_audio") == 0) { strncpy(value, fake_audio == 1 ? "off" : "on", (size_t)vcap - 1); value[vcap - 1] = 0; return 0; }
    if (strcmp(key, "file_destination") == 0) { strncpy(value, fake_card_cf ? "cf" : "sd", (size_t)vcap - 1); value[vcap - 1] = 0; return 0; }
    if (strcmp(key, "exposure_simulation") == 0) { mcp_put_i32(&o, fake_expsim); return 0; }
    if (strcmp(key, "movie_format") == 0) return mcp_movie_format_name(fake_movie_block, value, vcap);
    if (strcmp(key, "high_frame_rate") == 0) { mcp_puts(&o, fake_hfr ? "on" : "off"); return 0; }
    if (strcmp(key, "movie_servo_af") == 0) { mcp_puts(&o, fake_servo ? "on" : "off"); return 0; }
    if (strcmp(key, "clock") == 0) {
        time_t t = time(NULL);
        struct tm *now = fake_rtc_set ? &fake_rtc : localtime(&t);
        if (!now || now->tm_year + 1900 < 2020) return -1;
        mcp_out_init(&o, value, vcap);
        mcp_put_i32(&o, now->tm_year + 1900);
        mcp_putc(&o, '-');
        if (now->tm_mon + 1 < 10) mcp_putc(&o, '0');
        mcp_put_i32(&o, now->tm_mon + 1);
        mcp_putc(&o, '-');
        if (now->tm_mday < 10) mcp_putc(&o, '0');
        mcp_put_i32(&o, now->tm_mday);
        mcp_putc(&o, 'T');
        if (now->tm_hour < 10) mcp_putc(&o, '0');
        mcp_put_i32(&o, now->tm_hour);
        mcp_putc(&o, ':');
        if (now->tm_min < 10) mcp_putc(&o, '0');
        mcp_put_i32(&o, now->tm_min);
        mcp_putc(&o, ':');
        if (now->tm_sec < 10) mcp_putc(&o, '0');
        mcp_put_i32(&o, now->tm_sec);
        return value[0] ? 0 : -1;
    }
    return -1;
}
int plat_setting_set(const char *key, const char *value)
{
    int32_t v = 0;
    if (strcmp(key, "movie_format") == 0) {
        uint32_t next[MCP_MOVIE_WORDS];
        int movie = strcmp(fake_mode, "video") == 0;
        if (plat_is_recording() || (movie ? !fake_lv : fake_lv) || fake_movie_hdr) return -1;
        if (mcp_movie_format_apply(value, fake_movie_block, fake_movie_pal, next) < 0) return -1;
        if (fake_movie_pending) return MCP_SETTING_BUSY;
        if (!memcmp(next, fake_movie_block, sizeof(next))) return 0;
        if (!fake_movie_confirm) {
            fake_movie_pending = 1;
            return MCP_SETTING_UNKNOWN;
        }
        memcpy(fake_movie_block, next, sizeof(next));
        return 0;
    }
    if (strcmp(key, "high_frame_rate") == 0) {
        static const uint32_t hd100[MCP_MOVIE_WORDS] = {0, 1, 10000, 1, 0, 1, 0, 0};
        static const uint32_t uhd25[MCP_MOVIE_WORDS] = {0, 3, 2500, 1, 0, 4, 0, 0};
        int want = mcp_on_off(value);
        if (want < 0 || plat_is_recording() || strcmp(fake_mode, "video") != 0 || !fake_lv || fake_movie_hdr) return -1;
        if (fake_movie_pending) return MCP_SETTING_BUSY;
        if (want == fake_hfr) return 0;
        fake_hfr = want; /* Canon's cache changes at once */
        if (!fake_movie_confirm) { fake_movie_pending = 1; return MCP_SETTING_UNKNOWN; }
        memcpy(fake_movie_block, want ? hd100 : uhd25, sizeof(fake_movie_block));
        return 0;
    }
    if (strcmp(key, "image_quality") == 0) {
        int want = strcmp(value, "raw") == 0 ? 0 : strcmp(value, "raw+large-fine") == 0 ? 1 : -1;
        if (want < 0) return -1;
        if (fake_lv || plat_is_recording()) return MCP_SETTING_BUSY;
        fake_quality_jpeg = want;
        return 0;
    }
    if (strcmp(key, "file_destination") == 0) {
        int want = strcmp(value, "cf") == 0 ? 1 : strcmp(value, "sd") == 0 ? 0 : -1;
        if (want < 0 || (want && fake_no_cf)) return -1;
        if (want == fake_card_cf) return 0;
        if (fake_lv || plat_is_recording()) return MCP_SETTING_BUSY;
        fake_card_cf = want;
        return 0;
    }
    if (strcmp(key, "movie_servo_af") == 0) {
        int want = mcp_on_off(value);
        if (want < 0 || strcmp(fake_mode, "video") != 0 || !fake_lv) return -1;
        if (plat_is_recording()) return MCP_SETTING_BUSY;
        fake_servo = want;
        return 0;
    }
    /* Mirrors canon_extra.h: no Canon control write while recording. */
    if (plat_is_recording() &&
        (strcmp(key, "movie_audio") == 0 || strcmp(key, "picture_style") == 0 || strcmp(key, "clock") == 0 ||
         strcmp(key, "exposure_compensation") == 0 || strcmp(key, "drive") == 0 || strcmp(key, "af_mode") == 0 ||
         strcmp(key, "metering") == 0 || strcmp(key, "exposure_simulation") == 0 ||
         strncmp(key, "picture_style_", 14) == 0)) return -1;
    if (strcmp(key, "movie_audio") == 0) {
        /* Movie mode only. Canon's sound mode: 1 off, 2 auto, 3 manual; "on" keeps manual. */
        int want = mcp_on_off(value);
        if (want < 0 || strcmp(fake_mode, "video") != 0) return -1;
        fake_audio = !want ? 1 : fake_audio == 3 ? 3 : 2;
        return 0;
    }
    if (strcmp(key, "picture_style") == 0) {
        int i;
        for (i = 0; i < FAKE_STYLES; i++)
            if (strcmp(value, fake_style_names[i]) == 0) break;
        if (i == FAKE_STYLES) return -1;
        fake_style = i;
        return 0;
    }
    if (strcmp(key, "clock") == 0) {
        /* Exactly YYYY-MM-DDTHH:MM:SS, local time, 2020..2099. */
        static const char shape[] = "dddd-dd-ddTdd:dd:dd";
        static const int mdays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
        struct tm t;
        int i, y, mo, d, h, mi, s, dim;
        for (i = 0; shape[i]; i++) {
            if (shape[i] == 'd' ? (value[i] < '0' || value[i] > '9') : value[i] != shape[i]) return -1;
        }
        if (value[i]) return -1;
#define DIG2(p) ((value[p] - '0') * 10 + (value[(p) + 1] - '0'))
        y = DIG2(0) * 100 + DIG2(2);
        mo = DIG2(5); d = DIG2(8); h = DIG2(11); mi = DIG2(14); s = DIG2(17);
#undef DIG2
        if (y < 2020 || y > 2099 || mo < 1 || mo > 12 || h > 23 || mi > 59 || s > 59) return -1;
        dim = mdays[mo - 1] + (mo == 2 && y % 4 == 0); /* every 4th year is leap in 2020..2099 */
        if (d < 1 || d > dim) return -1;
        memset(&t, 0, sizeof(t));
        t.tm_year = y - 1900; t.tm_mon = mo - 1; t.tm_mday = d;
        t.tm_hour = h; t.tm_min = mi; t.tm_sec = s;
        fake_rtc = t;
        fake_rtc_set = 1;
        return 0;
    }
    if (strcmp(key, "wb_mode") != 0 && mcp_parse_i32(value, &v) < 0) return -1;
    if (strcmp(key, "iso") == 0) {
        if (v != 0 && (v < 50 || v > 102400)) return -1;
        fake_iso = v;
        return 0;
    }
    if (strcmp(key, "exposure_compensation") == 0) {
        /* Eighths of a stop on Canon's third and half stops: +/-3 EV in Live View
         * or movie mode, +/-5 EV through the viewfinder. */
        int limit = fake_lv || strcmp(fake_mode, "video") == 0 ? 24 : 40, r;
        if (v < -limit || v > limit) return -1;
        r = (v < 0 ? -v : v) % 8;
        if (r != 0 && r != 3 && r != 4 && r != 5) return -1;
        fake_ae = v;
        return 0;
    }
    if (strcmp(key, "af_mode") == 0) {
        if (v < 0 || v > 2 || strcmp(fake_mode, "video") == 0) return -1;
        fake_af_mode = v;
        return 0;
    }
    if (strcmp(key, "metering") == 0) {
        if (v != 1 && v != 3 && v != 4 && v != 5) return -1;
        fake_metering = v;
        return 0;
    }
    if (strcmp(key, "exposure_simulation") == 0) {
        if ((v != 0 && v != 1 && v != 3) || strcmp(fake_mode, "video") == 0) return -1;
        fake_expsim = v;
        return 0;
    }
    {
        /* Sliders of the active style: sharpness 0..7, the others -4..4. */
        int *slot = strcmp(key, "picture_style_sharpness") == 0 ? fake_ps_sharpness :
                    strcmp(key, "picture_style_contrast") == 0 ? fake_ps_contrast :
                    strcmp(key, "picture_style_saturation") == 0 ? fake_ps_saturation :
                    strcmp(key, "picture_style_color_tone") == 0 ? fake_ps_color_tone : NULL;
        if (slot) {
            int lo = slot == fake_ps_sharpness ? 0 : -4, hi = slot == fake_ps_sharpness ? 7 : 4;
            if (v < lo || v > hi) return -1;
            if ((slot == fake_ps_saturation || slot == fake_ps_color_tone) && fake_style == FAKE_STYLE_MONO) return -1;
            slot[fake_style] = v;
            return 0;
        }
    }
    if (strcmp(key, "aperture") == 0) {
        if (v < 100 || v > 3200) return -1;
        fake_aperture = v;
        return 0;
    }
    if (strcmp(key, "shutter") == 0) {
        if (v < 16 || v > 8000) return -1;
        fake_shutter = v;
        return 0;
    }
    if (strcmp(key, "wb_kelvin") == 0) {
        if (v < 1500 || v > 15000) return -1;
        fake_kelvin = v;
        strncpy(fake_wb_mode, "kelvin", sizeof(fake_wb_mode) - 1);
        return 0;
    }
    if (strcmp(key, "drive") == 0) {
        if (v != 0 && v != 4 && v != 5 && v != 19 && v != 20 && v != 16 && v != 17) return -1;
        fake_drive = v;
        return 0;
    }
    if (strcmp(key, "wb_mode") == 0) {
        if (strcmp(value, "auto") && strcmp(value, "sunny") && strcmp(value, "cloudy") &&
            strcmp(value, "tungsten") && strcmp(value, "fluorescent") && strcmp(value, "flash") &&
            strcmp(value, "custom") && strcmp(value, "shade") && strcmp(value, "kelvin")) return -1;
        strncpy(fake_wb_mode, value, sizeof(fake_wb_mode) - 1);
        fake_wb_mode[sizeof(fake_wb_mode) - 1] = 0;
        return 0;
    }
    if (strcmp(key, "wb_shift_gm") == 0) {
        if (v < -9 || v > 9) return -1;
        fake_wb_gm = v;
        return 0;
    }
    if (strcmp(key, "wb_shift_ba") == 0) {
        if (v < -9 || v > 9) return -1;
        fake_wb_ba = v;
        return 0;
    }
    return -1;
}
int plat_mode_get(char *photo_video, int pvc, char *exposure, int exc, char *selector, int sc)
{
    strncpy(photo_video, fake_mode, (size_t)pvc - 1);
    strncpy(exposure, fake_exposure, (size_t)exc - 1);
    strncpy(selector, fake_mode, (size_t)sc - 1);
    return 0;
}
int plat_mode_set(const char *mode)
{
    strncpy(fake_mode, mode, sizeof(fake_mode) - 1);
    return 0;
}
int plat_exposure_set(const char *mode)
{
    if (!mode) return -1;
    if (strcmp(mode, "P") && strcmp(mode, "Tv") && strcmp(mode, "Av") &&
        strcmp(mode, "M") && strcmp(mode, "B"))
        return -1;
    strncpy(fake_exposure, mode, sizeof(fake_exposure) - 1);
    fake_exposure[sizeof(fake_exposure) - 1] = 0;
    return 0;
}
static const char *fake_capture_diag = "";
const char *plat_capture_diag(void) { return fake_capture_diag; }
int plat_photo_capture(int autofocus, char *file_out, int fcap)
{
    char native[64];
    char name[32];
    mcp_out o;
    (void)autofocus;
    fake_capture_diag = "";
    if (mcp_host_failpoint == 8) {
        if (mcp_host_fail_skip > 0) mcp_host_fail_skip--;
        else {
            mcp_host_failpoint = 0;
            fake_capture_diag = "shutter refused: test failpoint";
            if (file_out && fcap > 0) file_out[0] = 0;
            return -1;
        }
    }
    mcp_out_init(&o, name, sizeof(name));
    mcp_puts(&o, "/DCIM/IMG_");
    mcp_put_i32(&o, fake_shot++);
    mcp_puts(&o, ".CR2");
    mcp_out_init(&o, native, sizeof(native));
    mcp_puts(&o, "B:");
    mcp_puts(&o, name);
    if (mcp_host_failpoint == 9) {
        mcp_host_failpoint = 0;
        strncpy(file_out, name, (size_t)fcap - 1);
        if (fcap > 0) file_out[fcap - 1] = 0;
        return 0;
    }
    if (plat_fs_write_all(native, (const uint8_t *)"FAKECR2", 7) < 0) {
        if (file_out && fcap > 0) file_out[0] = 0;
        return -1;
    }
    if (mcp_host_failpoint == 11) mcp_host_failpoint = 0;
    else {
        fake_actuations++;
        if (fake_remaining > 0) fake_remaining--;
    }
    strncpy(file_out, name, (size_t)fcap - 1);
    if (fcap > 0) file_out[fcap - 1] = 0;
    return 0;
}
/* Hold the simulated shooting task until the test explicitly completes it. */
static int fake_start_pending;
/* ML RAW switch, and which recorder a start really runs (0: the wanted one). */
int plat_host_raw_on;
int plat_host_start_as;
int plat_host_saving;
static int fake_recorder;
int plat_video_recorder(void) { return fake_recording ? fake_recorder : MOVIE_REC_NONE; }
int plat_video_saving(void) { return fake_recording && plat_host_saving; }
const char *plat_video_backend_block(int want) { return movie_backend_block(want, plat_host_raw_on, 1, 0, 0); }
static int fake_started_as(void)
{
    return plat_host_start_as ? plat_host_start_as : plat_host_raw_on ? MOVIE_REC_RAW : MOVIE_REC_CANON;
}
void plat_host_complete_start(int started)
{
    if (fake_start_pending && started) { fake_recording = fake_lv = 1; fake_recorder = fake_started_as(); }
    fake_start_pending = 0;
}
int plat_video_start_poll(void)
{
    if (fake_start_pending) return 1;
    return fake_recording ? 0 : -1;
}
int plat_video_start(void)
{
    if (mcp_host_failpoint == 38) {
        mcp_host_failpoint = 0;
        fake_start_pending = 1;
        return 1;
    }
    if (fake_recording) return -1;
    fake_recording = 1;
    fake_recorder = fake_started_as();
    fake_lv = 1;
    /* Failpoint 37: recording begins only after the start poll has given up. */
    if (mcp_host_failpoint == 37) {
        mcp_host_failpoint = 0;
        return 1;
    }
    return 0;
}
int plat_video_stop(void)
{
    char native[64];
    mcp_out o;
    int was = fake_recording;
    if (was && plat_host_saving) return -1;
    fake_recording = 0;
    if (!was) return 0;
    fake_clip[0] = 0;
    if (mcp_host_failpoint == 10) {
        mcp_host_failpoint = 0;
        return 0;
    }
    mcp_out_init(&o, fake_clip, (int)sizeof(fake_clip));
    mcp_puts(&o, "/DCIM/VID_");
    mcp_put_i32(&o, fake_clip_n++);
    mcp_puts(&o, fake_recorder == MOVIE_REC_RAW ? ".MLV" : ".MOV");
    mcp_out_init(&o, native, (int)sizeof(native));
    mcp_putc(&o, plat_host_clip_drive);
    mcp_putc(&o, ':');
    mcp_puts(&o, fake_clip);
    if (plat_fs_write_all(native, (const uint8_t *)"FAKEMOV", 7) < 0) {
        fake_clip[0] = 0;
        return 0;
    }
    return 0;
}
void plat_last_clip(char *out, int cap)
{
    if (!out || cap < 1) return;
    out[0] = 0;
    if (!fake_clip[0]) return;
    strncpy(out, fake_clip, (size_t)cap - 1);
    out[cap - 1] = 0;
}
const char *plat_clip_volume(const char *logical)
{
    if (plat_host_clip_drive == 'B' || !logical || !fake_clip[0] || strcmp(logical, fake_clip)) return 0;
    return "cf";
}
void plat_host_publish_clip(const char *logical)
{
    char native[64];
    mcp_out o;
    if (!logical || logical[0] != '/') return;
    strncpy(fake_clip, logical, sizeof(fake_clip) - 1);
    fake_clip[sizeof(fake_clip) - 1] = 0;
    mcp_out_init(&o, native, (int)sizeof(native));
    mcp_putc(&o, plat_host_clip_drive);
    mcp_putc(&o, ':');
    mcp_puts(&o, fake_clip);
    plat_fs_write_all(native, (const uint8_t *)"FAKEMOV", 7);
}
int plat_lv_enable(void) { fake_lv = 1; return 0; }
int plat_lv_disable(void) { fake_lv = 0; return 0; }
const char *plat_lv_unmapped_reason(void) { return fake_lv ? NULL : "Live View is off"; }
int plat_lv_geometry(int *w, int *h, int *pitch, char *fmt, int fcap)
{
    if (!fake_lv) return -1;
    if (w) *w = 64;
    if (h) *h = 48;
    if (pitch) *pitch = 128;
    if (fmt && fcap > 1) {
        strncpy(fmt, "yuv", (size_t)fcap - 1);
        fmt[fcap - 1] = 0;
    }
    return 0;
}
/* Same contract as the camera: UYVY rows, truncated to whole rows that fit in cap. */
int plat_lv_frame(uint8_t *buf, int cap, int *len, int *w, int *h, char *fmt, int fcap, int *truncated, int *pitch)
{
    const int width = 64, height = 48, row = width * 2;
    int rows = cap / row, x, y;
    if (!buf || cap < 2 || rows < 1) return -1;
    if (rows > height) rows = height;
    for (y = 0; y < rows; y++) {
        for (x = 0; x < width; x += 2) {
            uint8_t *p = buf + y * row + x * 2;
            p[0] = (uint8_t)(128 + x);
            p[1] = (uint8_t)(16 + y * 4);
            p[2] = (uint8_t)(128 - y);
            p[3] = (uint8_t)(16 + y * 4 + 2);
        }
    }
    *len = rows * row;
    *w = width;
    *h = rows;
    if (truncated) *truncated = rows < height;
    strncpy(fmt, "yuv", (size_t)fcap - 1);
    fmt[fcap - 1] = 0;
    if (pitch) *pitch = row;
    return 0;
}
uint8_t host_ram[256];
const uint8_t *plat_main_ram(uint32_t address, uint32_t length)
{
    if (address < 0x4000 || address - 0x4000 > sizeof(host_ram) || length > sizeof(host_ram) - (address - 0x4000)) return 0;
    return host_ram + (address - 0x4000);
}
int plat_display_set(int enabled) { fake_display = enabled; return 0; }
int plat_display_observed(void) { return fake_display ? 1 : 0; }
int plat_autosleep_timeout(int *seconds)
{
    if (!seconds) return -1;
    *seconds = fake_autosleep_s;
    return 0;
}
int plat_movie_observed(int *movie, int *resolution, int *fps)
{
    if (movie) *movie = strcmp(fake_mode, "video") == 0;
    if (resolution) *resolution = 0;
    if (fps) *fps = 25;
    return 0;
}
int mcp_host_delay_short;
void plat_delay_ms(int ms)
{
    if (ms < 0) return;
    if (ms > 10000) ms = 10000;
    clock_ms += ms > mcp_host_delay_short ? ms - mcp_host_delay_short : 0;
}
int plat_focus_af(int timeout_ms, int *confirmed, int *waited_ms, int *applied_ms)
{
    (void)timeout_ms;
    if (confirmed) *confirmed = 0;
    if (waited_ms) *waited_ms = 0;
    if (applied_ms) *applied_ms = 0;
    return 0;
}
volatile unsigned mcp_focus_done_events;
const char *plat_focus_drive_block(void) { return "focus drive needs Live View, the lens on AF, and no recording"; }
int plat_focus_drive(int near, int steps, int size, int *done, int *confirmed)
{
    if (confirmed) *confirmed = steps;
    (void)near;
    (void)size;
    if (done) *done = steps;
    return 0;
}
int plat_powersave(int prohibit)
{
    (void)prohibit;
    return 0;
}
/* Handlers reject standby/wake as UNSUPPORTED; do not pretend success here. */
int fake_playback;
int plat_raw_frame_size(void) { return 8; }
int plat_playback_active(void) { return fake_playback; }
int plat_raw_copy(uint8_t *buf, int cap, int *len, int *w, int *h, int *pitch, int *bpp, int *truncated)
{
    static const uint8_t sample[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    int n = 8;
    if (!buf || cap < 1) return -1;
    if (n > cap) n = cap;
    memcpy(buf, sample, (size_t)n);
    *len = n;
    *w = 4;
    *pitch = 4;
    *bpp = 14;
    *h = n >= 8 ? 2 : 1;
    *truncated = n < 8;
    return 0;
}
int plat_raw_meta(int *black, int *white, uint32_t *cfa, int area[4])
{
    int i;
    if (black) *black = -1;
    if (white) *white = -1;
    if (cfa) *cfa = 0;
    for (i = 0; area && i < 4; i++) area[i] = -1;
    return 0;
}
int plat_ml_setting_count(void) { return ML_KEYS; }
int plat_ml_setting_desc(int i, char *key, int kcap, int *value, int *defv)
{
    if (i < 0 || i >= ML_KEYS) return -1;
    strncpy(key, ml_keys[i], (size_t)kcap - 1);
    *value = ml_vals[i];
    *defv = ml_defs[i];
    return 0;
}
int plat_ml_setting_get(const char *key, int *value)
{
    int i;
    for (i = 0; i < ML_KEYS; i++) if (strcmp(ml_keys[i], key) == 0) { *value = ml_vals[i]; return 0; }
    return -1;
}
int plat_ml_setting_set(const char *key, int value)
{
    int i;
    for (i = 0; i < ML_KEYS; i++) if (strcmp(ml_keys[i], key) == 0) { ml_vals[i] = value; return 0; }
    return -1;
}
int plat_ml_setting_save(void) { return 0; }

static mcp_afma host_afma = { .known = 1, .mode = 2, .wide = 3, .tele = -4, .all = 1, .passes = 4 };
static const char *const menu_onoff[] = {"OFF", "ON"};
static const char *const menu_cards[] = {"OFF", "CF", "SD"};
/* A small tree with one entry of each kind; tests may change it. */
mcp_menu_item host_menu[] = {
    {.menu = "Shoot", .name = "Post Deflicker", .number = 1, .max = 1, .choices = menu_onoff},
    {.menu = "Overlay", .name = "Peak threshold", .number = 1, .value = 10, .min = 1, .max = 255},
    {.menu = "Prefs", .name = "Card settings", .handler = 1, .starts = 1, .action = 1},
    {.menu = "Card settings", .name = "Preferred card", .number = 1, .max = 2, .choices = menu_cards},
    {.menu = "Prefs", .name = "Format card", .handler = 1, .starts = 1, .action = 1, .number = 1, .max = 1},
    {.menu = "Expo", .name = "ISO", .handler = 1, .number = 1, .max = 100, .draws = 1},
    {.menu = "Expo", .name = "Marked", .handler = 1, .number = 1, .max = 9, .mark = 1},
    {.menu = "Expo", .name = "Closed", .number = 1, .max = 9, .mark = 2},
    {.menu = "Expo", .name = "Twice", .number = 1, .max = 9},
    {.menu = "Expo", .name = "Twice", .number = 1, .max = 9},
    {.menu = "Expo", .name = "Hidden", .number = 1, .max = 9, .hidden = 1},
    {.menu = "Movie", .name = "RAW video", .number = 1, .max = 1, .choices = menu_onoff},
    {.menu = "RAW video", .name = "Frame rate", .number = 1, .handler = 1, .max = 1},
    {.menu = "RAW video", .name = "1080p format", .number = 1, .handler = 1, .max = 6},
    {.menu = "RAW video", .name = "Pre-record", .number = 1, .max = 4},
    {.menu = "RAW video", .name = "4K on two cards", .number = 1, .handler = 1, .max = 1},
    {.menu = "Movie", .name = "Two-card RAW", .number = 1, .max = 1},
    {.menu = "RAW video", .name = "Sound", .number = 1, .value = 1, .max = 2},
    {.menu = "Film simulation", .name = "Stock", .number = 1, .max = 9},
    {.menu = "Debug", .name = "Task list", .action = 1, .draws = 1},
    {.menu = "Modules debug", .name = "Disable all modules", .number = 1, .max = 1, .modules = 1},
    {.menu = "Modules debug", .name = "Load modules after crash", .handler = 1, .number = 1, .max = 1, .modules = 1, .mark = 1},
    {.menu = "MCP", .name = "MCP USB writes", .number = 1, .value = 3, .max = 4, .own = 1},
    {.menu = "MCP", .name = "MCP confirm each", .number = 1, .value = 1, .max = 1, .own = 1, .mark = 1},
};
const int host_menu_n = sizeof(host_menu) / sizeof(host_menu[0]);
int host_menu_drawn;    /* text functions called */
int plat_ml_menu_next(mcp_menu_item *it)
{
    const mcp_menu_item *e = it->at_entry ? (const mcp_menu_item *)it->at_entry + 1 : host_menu;
    if (e == host_menu + host_menu_n) return 0;
    *it = *e;
    it->at_entry = e;
    return 1;
}
int plat_ml_menu_row(const char *menu, const char **in, const char **name)
{
    int i;
    for (i = 0; i < host_menu_n; i++)
        if (!menu || !strcmp(host_menu[i].menu, menu)) {
            *in = host_menu[i].menu;
            *name = host_menu[i].name;
            return 1;
        }
    return 0;
}
static mcp_menu_item *host_menu_at(const char *menu, const char *entry)
{
    int i;
    for (i = 0; i < host_menu_n; i++)
        if (!strcmp(host_menu[i].menu, menu) && !strcmp(host_menu[i].name, entry)) return &host_menu[i];
    return 0;
}
int plat_ml_menu_text(const char *menu, const char *entry, char *text, int cap)
{
    mcp_menu_item *e = host_menu_at(menu, entry);
    if (!e) return -1;
    host_menu_drawn += e->draws;
    if (e->choices) snprintf(text, (size_t)cap, "%s", e->choices[e->value - e->min]);
    else if (e->number) snprintf(text, (size_t)cap, "%d", e->value);
    else text[0] = 0;
    return 0;
}
int plat_ml_menu_write(const char *menu, const char *entry, int value)
{
    mcp_menu_item *e = host_menu_at(menu, entry);
    if (!e || value < e->min || value > e->max) return 0;
    e->value = value;
    return 1;
}
int plat_ml_menu_recording(void) { return plat_is_recording(); }
int plat_ml_config(const char *key)
{
    mcp_menu_item *e = strcmp(key, "raw.video.enabled") == 0 ? host_menu_at("Movie", "RAW video") :
                       strcmp(key, "raw4k2c.enabled") == 0 ? host_menu_at("RAW video", "4K on two cards") : 0;
    return e ? e->value : 0;
}
static int host_make;
const char *plat_ml_menu_run(int action)
{
    static int host_hdr;
    if (action == ML_RUN_HFR) return "HFR clip requires the camera";
    if (action == ML_RUN_PRECAPTURE) return "ML RAW is not recording";
    if (action == ML_RUN_HDR || action == ML_RUN_HDR_CANCEL) {
        if (host_hdr == (action == ML_RUN_HDR)) return host_hdr ? "the camera is busy or a merge is already running" : "no merge is running";
        host_hdr = !host_hdr;
        return 0;
    }
    if (host_make == (action == ML_RUN_MAKE)) return action == ML_RUN_MAKE ? "a picture is already being made" : "no picture is being made";
    host_make = action == ML_RUN_MAKE;
    return 0;
}
int plat_afma_get(mcp_afma *out) { *out = host_afma; return 0; }
int plat_afma_set(int mode, int wide, int tele, int all)
{
    if (host_afma.scan == 1) return -1;
    host_afma.mode = mode; host_afma.wide = wide; host_afma.tele = tele; host_afma.all = all;
    return 0;
}
int plat_dottune(int start)
{
    if (start && host_afma.scan == 1) return -1;
    if (!start && host_afma.scan != 1) return -7;
    host_afma.scan = start ? 1 : 3;
    return 0;
}
int plat_halfpress(int hold_ms, int *seen) { (void)hold_ms; *seen = 1; return host_afma.scan == 1 ? -1 : 0; }
int plat_module_count(void) { return 4; }
int plat_module_desc(int i, char *name, int ncap, int *enabled, int *loaded)
{
    if (i < 0 || i >= 4) return -1;
    strncpy(name, module_names[i], (size_t)ncap - 1);
    *enabled = modules_en[i];
    *loaded = modules_en[i];
    return 0;
}
int plat_module_set_enabled(const char *name, int enabled)
{
    int i;
    for (i = 0; i < 4; i++) if (strcmp(module_names[i], name) == 0) { modules_en[i] = enabled; return 0; }
    return -1;
}
const char *plat_video_block_reason(void)
{
    if (mcp_host_failpoint == 39) {
        mcp_host_failpoint = 0;
        return "movie Live View is not active";
    }
    return 0;
}
int plat_is_fake(void) { return 1; }
const char *plat_backend_name(void) { return "host"; }
const char *plat_unavailable_reason(const char *tool)
{
    return mcp_common_unavailable(tool);
}

void plat_host_reset_fs(void) { seeded = 0; ensure_seed(); }

/* Test hook: store a child name longer than the list buffer, without the create truncation. */
int plat_host_plant_name(const char *native)
{
    fake_file *f;
    ensure_seed();
    if (!native || find_file(native)) return -1;
    f = alloc_file();
    if (!f) return -1;
    memset(f, 0, sizeof(*f));
    f->used = 1;
    f->volume[0] = native[0] == 'A' ? 'c' : 's';
    f->volume[1] = native[0] == 'A' ? 'f' : 'd';
    strncpy(f->path, native + 2, sizeof(f->path) - 1);
    f->size = 1;
    f->data[0] = 'X';
    f->mtime = (uint32_t)plat_now_ms();
    media_gen++;
    return 0;
}
#endif
