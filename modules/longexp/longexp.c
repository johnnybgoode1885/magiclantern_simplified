/* Creative pictures from recorded RAW clips: virtual ND, light trails, graduated ND, time
 * sweep, slit-scan, clean plate, lightning, double exposure and focus stack. Reads the clip, writes one
 * new DNG beside it. Touches no hardware and no recording path. */
#include "dryos.h"
#include "module.h"
#include "menu.h"
#include "propvalues.h"
#include "tasks.h"
#include "mem.h"
#include "fio-ml.h"
#include "bmp.h"
#include "lens.h"
#include "powersave.h"
#include "config.h"
#include "timer.h"

extern int task_create_optional(const char *, uint32_t, uint32_t, void (*)(void *), void *);
static volatile int busy, cancel;
static int lx_stop(void) { return cancel || ml_shutdown_requested || RECORDING; }
#include "clip.h"

static CONFIG_INT("longexp.look", mode, LX_SMOOTH);
static CONFIG_INT("longexp.start", start_s, 0);
static CONFIG_INT("longexp.length", length_s, 0);
static CONFIG_INT("longexp.dir", dir, 0);
static CONFIG_INT("longexp.slit", slit, 0);
static CONFIG_INT("longexp.slitpos", slit_at, 50);
static CONFIG_INT("longexp.stops", stops, 2);
static CONFIG_INT("longexp.horizon", horizon, 50);
static CONFIG_INT("longexp.edge", hard, 0);
static CONFIG_INT("longexp.blend", blend, LX_ADD);
static struct lx_job job, first_job;
static char clip_path[48], first_path[48], out_path[48], status[40] = "Ready";
static unsigned took_ms;

/* Cached memory for the arithmetic. fio_malloc is uncached, which made one frame take about 8 s. */
static void *take(unsigned n) { return tmp_malloc(n); }
static void drop(void *p) { free(p); }

static int is_clip(const char *n)
{
    unsigned len = 0;
    while (len < 13 && n[len]) len++;
    return len >= 5 && len <= 12 && !memcmp(n + len - 4, ".MLV", 4);
}
/* 5D4 1.3.3 directory entry, read back from the camera: mode at 0, size at 8, date at 16, name at 24.
 * convert_fio_file_info() returns the size as the date here, so take the date directly. */
static uint32_t file_date(const struct fio_file *file) { return ((const uint32_t *)file)[4]; }

/* Newest .MLV in the folders the RAW recorder writes to, and the one before it. */
static int newest(char *path, char *before, unsigned size)
{
    const char *dirs[] = {get_dcim_dir(), "A:/RAW4K", "B:/RAW4K"};
    uint32_t best = 0, second = 0;
    struct fio_file *file = alloc_fio_file();
    path[0] = before[0] = 0;
    if (!file) return 0;
    for (unsigned i = 0; i < 3; i++)
    {
        if (!dirs[i] || strlen(dirs[i]) + 14 > size) continue;
        struct fio_dirent *dir = FIO_FindFirstEx(dirs[i], file);
        if (!dir || ((uintptr_t)dir & 1)) continue;
        unsigned seen = 0;
        do {
            struct file_info info = convert_fio_file_info(file);
            if ((info.mode & 0x10) || !is_clip(info.name)) continue;
            const uint32_t date = file_date(file);
            if (date >= best)
            {
                memcpy(before, path, size); second = best;
                best = date;
                snprintf(path, size, "%s/%s", dirs[i], info.name);
            }
            else if (date >= second)
            {
                second = date;
                snprintf(before, size, "%s/%s", dirs[i], info.name);
            }
        } while (++seen < 10000 && !lx_stop() && !FIO_FindNextEx(dir, file));
        FIO_FindClose(dir);
    }
    free(file);
    return best != 0;
}
/* A new name beside the clip. Existing files are never replaced. */
static int new_name(int look)
{
    const char tail[] = "0123456789";
    const unsigned stem = strlen(clip_path) - 4;
    unsigned slash = stem;
    uint32_t size;
    while (slash && clip_path[slash - 1] != '/') slash--;
    const unsigned keep = stem - slash > 7 ? slash + 7 : stem;
    for (unsigned i = 0; i < 11; i++)
    {
        memcpy(out_path, clip_path, keep);
        out_path[keep] = i ? tail[i - 1] : "STGWCPFDK"[look];
        memcpy(out_path + keep + 1, ".DNG", 5);
        if (FIO_GetFileSize(out_path, &size)) return 1;
    }
    return 0;
}
static void work(void *arg)
{
    (void)arg;
    const int from = get_ms_clock();
    powersave_prohibit();
    const int look = mode, two = look == LX_DOUBLE;     /* the menu may change meanwhile */
    if (!newest(clip_path, first_path, sizeof(clip_path))) { snprintf(status, sizeof(status), "%s", cancel ? "Cancelled" : "No RAW clip found"); goto done; }
    if (two && !first_path[0]) { snprintf(status, sizeof(status), "Needs two clips"); goto done; }
    if (!new_name(look)) { snprintf(status, sizeof(status), "Too many pictures of it"); goto done; }
    job = (struct lx_job){ .path = clip_path, .out = out_path, .mode = look, .start_ms = start_s * 1000, .length_ms = length_s * 1000,
                           .dir = dir, .slit = slit * 2, .at = slit_at, .stops = stops, .horizon = horizon, .soft = !hard };
    first_job = job; first_job.path = first_path;
    snprintf(status, sizeof(status), "Reading");
    lx_io = fio_malloc(LX_IO);
    int ok = lx_io && lx_read(&job, take, drop);
    if (ok && two && !(ok = lx_read(&first_job, take, drop))) job.error = first_job.error;
    if (!lx_io) job.error = "Not enough memory";
    if (ok)
    {
        snprintf(status, sizeof(status), "Writing");
        ok = lx_write(&job, two ? &first_job : NULL, blend, take, drop);
    }
    snprintf(status, sizeof(status), "%s", ok ? "Saved" : job.error);
    if (ok && look == LX_FLASH) snprintf(status, sizeof(status), "Saved, flash in %u frames", job.m.tile.found);
    if (ok && job.missing) snprintf(status, sizeof(status), "Saved, %u frames missing", job.missing);
    /* The counters are shown after the buffers are gone. */
    const unsigned frames = job.m.frames;
    lx_free(&job.m, drop); lx_free(&first_job.m, drop);
    if (lx_io) fio_free(lx_io);
    lx_io = NULL;
    job.m.frames = frames;
done:
    took_ms = get_ms_clock() - from;
    powersave_permit();
    NotifyBox(4000, "Creative: %s", status);
    busy = 0;
}
static MENU_SELECT_FUNC(make)
{
    if (busy) { cancel = 1; return; }
    if (RECORDING) return;
    cancel = 0; busy = 1;
    memset(&job, 0, sizeof(job)); memset(&first_job, 0, sizeof(first_job));
    if (!task_create_optional("longexp", 0x1e, 0x4000, work, NULL)) { busy = 0; snprintf(status, sizeof(status), "Task failed"); }
}
/* For MCP (mcp_usb imports it by name). 1 = done, 0 = refused. */
int longexp_run(int start)
{
    if (start ? busy || RECORDING : !busy) return 0;
    make(NULL, 1);
    return 1;
}
static MENU_UPDATE_FUNC(make_update)
{
    if (busy) MENU_SET_NAME("Stop");
    const struct lx_job *j = first_job.total ? &first_job : &job;
    if (busy && j->total) MENU_SET_VALUE("%s %u of %u", status, j->m.frames, j->total);
    else MENU_SET_VALUE("%s", status);
    if (!busy && took_ms && job.m.frames)
        MENU_SET_HELP("%u frames in %u s: %s", job.m.frames, (took_ms + 500) / 1000, out_path);
}
static MENU_UPDATE_FUNC(length_update) { if (!length_s) MENU_SET_VALUE("Whole clip"); }

static MENU_UPDATE_FUNC(slit_update) { if (!slit) MENU_SET_VALUE("Auto"); else MENU_SET_VALUE("%d px", slit * 2); }

/* Pre-capture and the ghost overlay live in the recorder and in Overlay. These entries only
 * switch them, so there is one place to find them. */
static int pre_now(void)
{
    const int on = menu_get_value_from_script("RAW video", "Pre-record");
    return on < 0 ? -1 : on ? menu_get_value_from_script("RAW video", "Pre trigger") + 1 : 0;
}
static MENU_SELECT_FUNC(pre_select)
{
    const int now = pre_now();
    if (now < 0 || RECORDING) return;
    const int next = (now + (delta < 0 ? 4 : 1)) % 5;
    menu_set_value_from_script("RAW video", "Pre trigger", next ? next - 1 : 0);
    menu_set_value_from_script("RAW video", "Pre-record", next ? 4 : 0);
}
static MENU_UPDATE_FUNC(pre_update)
{
    static const char *const names[] = {"OFF", "REC button", "Motion", "Focus return", "Lightning"};
    const int now = pre_now();
    MENU_SET_VALUE("%s", now < 0 || now > 4 ? "Needs mlv_lite" : names[now]);
    MENU_SET_ICON(now > 0 ? IT_BOOL : IT_BOOL_NEG, 0);
}
enum { AID_IS_GHOST = 18 };
static MENU_SELECT_FUNC(ghost_select)
{
    const int now = menu_get_value_from_script("Overlay", "LCD aid");
    if (now < 0 || RECORDING) return;
    if (now == AID_IS_GHOST) { menu_set_value_from_script("Overlay", "LCD aid", 0); return; }
    menu_set_value_from_script("LCD aid", "Large preview", 1);
    menu_set_value_from_script("Overlay", "LCD aid", AID_IS_GHOST);
}
static MENU_UPDATE_FUNC(ghost_update)
{
    const int now = menu_get_value_from_script("Overlay", "LCD aid");
    MENU_SET_VALUE("%s", now < 0 ? "Not in this build" : now == AID_IS_GHOST ? "ON" : "OFF");
    MENU_SET_ICON(now == AID_IS_GHOST ? IT_BOOL : IT_BOOL_NEG, 0);
}

static struct menu_entry entries[] = {{
    .name = "Creative modes", .select = menu_open_submenu,
    .help = "Pictures made from your newest RAW clip.",
    .children = (struct menu_entry[]) {
        { .name = "Look", .priv = &mode, .max = LX_STACK,
          .choices = CHOICES("Smooth motion", "Light trails", "Graduated ND", "Time sweep", "Slit-scan", "Clean plate", "Lightning", "Double exposure", "Focus stack"),
          .help = "Smooth motion: like an ND filter\n"
                  "Light trails: normal background plus every moving light\n"
                  "Graduated ND: smooth motion with a held-back sky\n"
                  "Time sweep: time passes from one side to the other\n"
                  "Slit-scan: one narrow strip per frame, side by side\n"
                  "Clean plate: removes people who walk through\n"
                  "Lightning: adds up every frame with a flash\n"
                  "Double exposure: blends your two newest clips\n"
                  "Focus stack: turn the focus ring slowly while recording\n" },
        { .name = "Start at", .priv = &start_s, .max = 600, .unit = UNIT_DEC, .help = "Seconds into the clip." },
        { .name = "Seconds to use", .priv = &length_s, .max = 600, .unit = UNIT_DEC, .update = length_update, .help = "0 uses everything after the start." },
        { .name = "Make picture", .select = make, .update = make_update, .icon_type = IT_ACTION,
          .help = "Newest lossless 1080p clip. Saves a DNG beside it." },
        { .name = "Direction", .priv = &dir, .max = 3, .choices = CHOICES("Left to right", "Right to left", "Top to bottom", "Bottom to top"),
          .help = "Time sweep and Slit-scan: where time starts and ends." },
        { .name = "Slit width", .priv = &slit, .max = 64, .update = slit_update, .help = "Slit-scan. Auto fills the picture. Fast subjects need more." },
        { .name = "Slit position", .priv = &slit_at, .max = 100, .unit = UNIT_PERCENT, .help = "Slit-scan. From the left or the top." },
        { .name = "ND strength", .priv = &stops, .min = 1, .max = 4, .choices = CHOICES("1 stop", "2 stops", "3 stops", "4 stops"),
          .help = "Graduated ND. Expose for the sky. The ground is lifted." },
        { .name = "Horizon", .priv = &horizon, .max = 100, .unit = UNIT_PERCENT, .help = "Graduated ND. Height of the edge, from the top." },
        { .name = "ND edge", .priv = &hard, .max = 1, .choices = CHOICES("Soft", "Hard"), .help = "Graduated ND." },
        { .name = "Blend", .priv = &blend, .max = 2, .choices = CHOICES("Add", "Average", "Lighten"),
          .help = "Double exposure. Add is like film: underexpose both a stop." },
        { .name = "Overlay last view", .select = ghost_select, .update = ghost_update,
          .help = "Double exposure: turn on after clip 1, before you move.",
          .help2 = "Freezes the view and shows it over clip 2 (1080p25)." },
        { .name = "Pre-capture", .select = pre_select, .update = pre_update,
          .help = "Keeps the last seconds before a clip. Lossless 1080p25.",
          .help2 = "REC arms. The trigger or REC saves. REC stops." },
        MENU_EOL,
    }
}};
static unsigned init_module(void)
{
    if (!is_camera("5D4", "1.3.3")) return 1;
    menu_add("Shoot", entries, COUNT(entries));
    return 0;
}
static unsigned stop_module(void)
{
    cancel = 1;
    while (busy) msleep(20);
    menu_remove("Shoot", entries, COUNT(entries));
    return 0;
}
MODULE_INFO_START()
    MODULE_INIT(init_module)
    MODULE_DEINIT(stop_module)
MODULE_INFO_END()
MODULE_CONFIGS_START()
    MODULE_CONFIG(mode)
    MODULE_CONFIG(start_s)
    MODULE_CONFIG(length_s)
    MODULE_CONFIG(dir)
    MODULE_CONFIG(slit)
    MODULE_CONFIG(slit_at)
    MODULE_CONFIG(stops)
    MODULE_CONFIG(horizon)
    MODULE_CONFIG(hard)
    MODULE_CONFIG(blend)
MODULE_CONFIGS_END()
