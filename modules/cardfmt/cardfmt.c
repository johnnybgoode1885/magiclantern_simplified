/** \file
 * "Preserve ML and Settings" in Canon's Format card screen (5D Mark IV, 1.3.3).
 *
 * Canon's dialogs may only be touched from the CtrlSrv task. Files and raw
 * sectors are handled by a task of our own.
 */
#include <dryos.h>
#include <module.h>
#include <string.h>
#include <bmp.h>
#include <fio-ml.h>
#include <mem.h>
#include <property.h>
#include <gui-common.h>
#include <beep.h>
#include "bootmark.h"

extern int ml_shutdown_requested;

typedef int (*canon_fn)();
#define FN(a) ((canon_fn) ((a) | 1))
#define canon_ctrlsrv_timer(ms, f, late, arg) FN(0xFE2E9DD0)(ms, f, late, arg)
#define canon_visible(d, w, on)         FN(0xFE4C35BA)(d, w, on)
#define canon_get_item(d, w)            FN(0xFE4C4EAE)(d, w)
#define canon_set_prop(d, w, p, v, n)   FN(0xFE4C4F50)(d, p, v, n, w)
#define canon_get_prop(d, w, p, pv, pn) FN(0xFE4C4FA6)(d, p, pv, pn, w)
#define canon_set_pos(i, x, y)          FN(0xFE48D372)(i, x, y)
#define canon_get_pos(i, px, py)        FN(0xFE48D3FA)(i, px, py)
#define canon_get_size(i, pcx, pcy)     FN(0xFE48D4C0)(i, pcx, pcy)
#define canon_create_item(d, kind, x, y, cx, cy, w) FN(0xFE48D0BE)(d, kind, x, y, cx, cy, w)
#define canon_set_text(d, w, s)         FN(0xFE4C3508)(d, w, s)
#define canon_redraw(d)                 FN(0xFE4C4C30)(d)
#define CANON_HANDLER(d) ((d)[25])

#define WORD(a)         (*(volatile uint32_t *) (a))
#define FORMAT_DRIVE    (*(volatile uint16_t *) 0x1617C)        /* 1: CF, 2: SD */
#define FORMAT_DIALOG   (*(uint32_t * volatile *) 0x16180)
#define FORMAT_RUNNING  WORD(0x1A654)                           /* the "Busy" dialog */
#define FORMAT_HANDLER  0xFE4D7573

/* Canon's widgets for the low level format row: touch area, two frames, button, checkmark, text */
#define ROW_FIRST       12
#define ROW_COUNT       6
#define ROW_BUTTON      15
#define ROW_CHECK       16
#define ROW_TEXT        17
#define OURS            0x20            /* our copy of widget n is n + OURS */
static const uint8_t row_kinds[ROW_COUNT] = { 0x1B, 0x0D, 0x0D, 0x01, 0x02, 0x11 };

/* Canon's widgets move to make room for a second row: 4, 5 text, 6, 7 used space bar, 8, 9 its
 * numbers, 10, 11 buttons, 12... the low level format row */
#define FIRST_MOVED     4
static const int8_t moved[ROW_FIRST - FIRST_MOVED] = { -6, -12, -30, -30, -42, -42, 12, 12 };
#define ROW_MOVED       -36
#define ROW_STEP        64              /* a row is 52 high */
#define ICON_X          3               /* the Q icon is wider than Canon's trash can */

#define PROP_CHECKED    0x30C01500      /* u32 */
#define PROP_BUTTON     0x80C00E00      /* u32: icon */
#define ICON_Q          0x4000009E

#define EVENT_OK        11
#define TOUCH_DOWN      1

/* ---- keeping the files ---- */

#define MAX_FILES       600
#define MAX_BYTES       (48 * 1024 * 1024)
#define MAX_DEPTH       6
#define PATH_LEN        100
#define CHUNK           (1024 * 1024)

struct kept
{
    char path[PATH_LEN];
    uint32_t size;
    uint32_t offset;                    /* in kept_data */
    uint32_t sum;
    int dir;
};

static struct kept * kept;              /* MAX_FILES of them */
static int kept_count;
static uint8_t * kept_data;
static uint32_t kept_bytes;
static uint8_t * check_buf;             /* reserved before the format, so that writing back can't run out of memory */

enum { SAVE_NONE, SAVE_BUSY, SAVE_READY, SAVE_FAILED };
static volatile int save_state;
static const char * volatile save_error;
static volatile int checked = 1;
static volatile int ok_accepted;        /* Canon's format was started from the dialog */
static uint32_t * hooked;               /* the dialog that has our row */
static volatile int hook_pending;
static volatile int restoring;

static uint32_t sum_of(const uint8_t * p, uint32_t n)
{
    uint32_t a = 1, b = 0;
    while (n)
    {
        uint32_t k = MIN(n, 5552);
        n -= k;
        while (k--) { a += *p++; b += a; }
        a %= 65521; b %= 65521;
    }
    return b << 16 | a;
}

static void forget_files()
{
    if (kept_data) free(kept_data);
    if (check_buf) free(check_buf);
    check_buf = 0;
    if (kept) free(kept);
    kept_data = 0;
    kept = 0;
    kept_count = 0;
    kept_bytes = 0;
}

static int dialog_gone()
{
    return !FORMAT_DIALOG || ml_shutdown_requested;
}

static const char * add_path(const char * path, int dir)
{
    if (kept_count >= MAX_FILES)
        return "Too many files in the ML folder";
    struct kept * k = &kept[kept_count];
    memset(k, 0, sizeof(*k));
    snprintf(k->path, sizeof(k->path), "%s", path);
    k->dir = dir;
    if (!dir)
    {
        uint64_t size;
        if (FIO_GetFileSize64(path, &size))
            return "Can't read the ML files";
        if (size > MAX_BYTES || kept_bytes + size > MAX_BYTES)
            return "The ML folder is too big";
        k->size = size;
        k->offset = kept_bytes;
        kept_bytes += (k->size + 63) & ~63;
    }
    kept_count++;
    return 0;
}

static int root_file(const char * name)
{
    char start[10];
    snprintf(start, sizeof(start), "%s", name);         /* "AUTOEXEC." */
    return !strcasecmp(start, "AUTOEXEC.") || !strcasecmp(name, "ML-SETUP.FIR");
}

/* dir ends with a slash */
static const char * list_dir(const char * dir, int depth)
{
    const char * err = 0;
    if (depth > MAX_DEPTH)
        return "The ML folder is too deep";
    struct fio_file * f = alloc_fio_file();
    if (!f)
        return "Not enough memory";
    struct fio_dirent * e = FIO_FindFirstEx(dir, f);
    for (int i = 0; i < 3 && IS_ERROR(e); i++)
    {
        msleep(100);
        e = FIO_FindFirstEx(dir, f);
    }
    if (IS_ERROR(e))
    {
        free(f);
        if (!depth)
            return "Can't read the card";
        /* An empty folder has no first entry, but Canon returns the same value for a read error.
         * These are never empty in a working installation. */
        if (!strcasecmp(dir, "B:/ML/") || !strcasecmp(dir, "B:/ML/SETTINGS/") ||
            !strcasecmp(dir, "B:/ML/MODULES/") || !strcasecmp(dir, "B:/ML/FONTS/"))
            return "Can't read an ML folder";
        printf("[cardfmt] %s looks empty\n", dir);
        return 0;
    }
    do
    {
        struct file_info i = convert_fio_file_info(f);
        char path[PATH_LEN];
        int is_folder = i.mode & ATTR_DIRECTORY;
        if (!i.name[0] || streq(i.name, ".") || streq(i.name, ".."))
            continue;
        if (i.mode & ATTR_VOLUME)
            continue;
        if (!depth && (is_folder ? strcasecmp(i.name, "ML") != 0 : !root_file(i.name)))
            continue;
        if (!strcasecmp(i.name, "LOADING.LCK"))
            continue;                   /* only there while ML runs; it would keep the modules off */
        if (strlen(dir) + strlen(i.name) + 2 > PATH_LEN)
        {
            err = "A name in the ML folder is too long";
            break;
        }
        snprintf(path, sizeof(path), "%s%s", dir, i.name);
        err = add_path(path, is_folder != 0);
        if (!err && is_folder && !(depth == 1 && !strcasecmp(i.name, "LOGS")))
        {
            strcpy(path + strlen(path), "/");
            err = list_dir(path, depth + 1);
        }
    }
    while (!err && !dialog_gone() && FIO_FindNextEx(e, f) == 0);
    FIO_FindClose(e);
    free(f);
    return err;
}

static int read_kept(const struct kept * k, uint8_t * to)
{
    FILE * f = FIO_OpenFile(k->path, O_RDONLY | O_SYNC);
    if (!f)
        return 0;
    uint32_t done = 0;
    while (done < k->size)
    {
        int n = MIN(k->size - done, CHUNK);
        if (FIO_ReadFile(f, to + done, n) != n)
            break;
        done += n;
    }
    FIO_CloseFile(f);
    return done == k->size;
}

static const char * save_files()
{
    forget_files();
    kept = malloc(MAX_FILES * sizeof(struct kept));
    if (!kept)
        return "Not enough memory";
    const char * err = list_dir("B:/", 0);
    if (err)
        return err;
    if (dialog_gone())
        return "Cancelled";
    int core = 0;
    for (int i = 0; i < kept_count; i++)
        core |= !strcasecmp(kept[i].path, "B:/AUTOEXEC.BIN") && kept[i].size;
    if (!core)
        return "AUTOEXEC.BIN not found";
    kept_data = fio_malloc(kept_bytes);
    uint32_t biggest = (1 + 2 * MARK_SECTORS) * 512;    /* also used by make_bootable */
    for (int i = 0; i < kept_count; i++)
        biggest = MAX(biggest, kept[i].size);
    check_buf = fio_malloc(biggest);
    if (!kept_data || !check_buf)
        return "Not enough memory";
    for (int i = 0; i < kept_count; i++)
    {
        struct kept * k = &kept[i];
        if (k->dir)
            continue;
        if (dialog_gone())
            return "Cancelled";
        if (!read_kept(k, kept_data + k->offset))
            return "Can't read the ML files";
        k->sum = sum_of(kept_data + k->offset, k->size);
    }
    return 0;
}

static int write_kept(const struct kept * k)
{
    FILE * f = FIO_CreateFile(k->path);
    if (!f)
        return 0;
    uint32_t done = 0;
    while (done < k->size)
    {
        int n = MIN(k->size - done, CHUNK);
        if (FIO_WriteFile(f, kept_data + k->offset + done, n) != n)
            break;
        done += n;
    }
    FIO_CloseFile(f);
    return done == k->size;
}

/* memory and card both have to match the checksum taken before the format */
static int check_kept(const struct kept * k, uint8_t * buf)
{
    uint32_t size;
    if (FIO_GetFileSize(k->path, &size) || size != k->size)
        return 0;
    return read_kept(k, buf) && sum_of(buf, k->size) == k->sum;
}

static const char * restore_files()
{
    uint8_t * buf = check_buf;
    const char * err = 0;
    for (int i = 0; i < kept_count && !err; i++)
    {
        const struct kept * k = &kept[i];
        if (ml_shutdown_requested)
            err = "Interrupted";
        else if (k->dir)
        {
            FIO_CreateDirectory(k->path);
            if (!is_dir(k->path))
                err = "Can't create the ML folders";
        }
        else if ((!write_kept(k) || !check_kept(k, buf)) && (!write_kept(k) || !check_kept(k, buf)))
            err = "Can't write the ML files";
    }
    return err;
}

/* ---- boot markers ---- */

/* Same calls as USB disk mode (modules/usbplus/disk_sd.h) */
#define SD_DEVICE       0x9444
#define SD_MOUNTED      0x4C44C         /* the device while its card is mounted */
#define sd_mounted()    (((int (*)(const char *)) 0xFE494FA5)("B:/"))
#define sd_release()    (((int (*)(unsigned)) 0xFE231B37)(1))
#define sd_restore()    (((int (*)(unsigned, unsigned, unsigned)) 0xFE231693)(1, 0, 0))
#define sd_get(b, pos, n) (((unsigned (*)(uint32_t, void *, uint32_t, uint32_t)) 0xFE273321)(dev, b, pos, n) == (uint32_t) (n))
#define sd_put(b, pos, n) (((unsigned (*)(uint32_t, const void *, uint32_t, uint32_t)) 0xFE2734E3)(dev, b, pos, n) == (uint32_t) (n))

static int sd_driver(uint32_t d)
{
    return d >= 0x10000 && d < 0x1FFFF000 && !(d & 3) && WORD(SD_DEVICE) == d
        && WORD(d) == 0xFE273321 && WORD(d + 4) == 0xFE2734E3 && WORD(d + 40) == 512;
}

/* buf: one sector and twice MARK_SECTORS, for DMA */
static const char * mark_released(uint32_t dev, uint32_t first, uint32_t sectors, uint8_t * buf)
{
    uint8_t * mark = buf + 512, * check = mark + MARK_SECTORS * 512;
    if (!sd_get(buf, 0, 1) || buf[510] != 0x55 || buf[511] != 0xAA
        || mark_le(buf + 454) != first || !first || first + MARK_SECTORS > sectors)
        return "Unknown card layout";
    if (!sd_get(mark, first, MARK_SECTORS))
        return "Can't read the card";
    if (!mark_boot(mark))
        return "Unknown card format";
    /* second half first: exFAT keeps its copy there, so one of the two is always good */
    for (int half = 1; half >= 0; half--)
    {
        int from = half * MARK_SECTORS / 2, n = MARK_SECTORS / 2;
        if (!sd_get(check, first + from, n))
            return "Can't read the card";
        if (!memcmp(check, mark + from * 512, n * 512))
            continue;
        if (!sd_put(mark + from * 512, first + from, n) || !sd_get(check, first + from, n)
            || memcmp(check, mark + from * 512, n * 512))
            return "Can't make the card bootable";
    }
    return 0;
}

static const char * make_bootable()
{
    uint32_t dev = WORD(SD_MOUNTED);
    if (!sd_driver(dev) || !sd_mounted())
        return "The card is not ready";
    uint32_t sectors = WORD(dev + 96), first = WORD(dev + 100);
    uint8_t * buf = check_buf;
    const char * err = "The card is busy";
    if (!sd_release())
    {
        msleep(250);
        for (int i = 0; i < 25 && sd_mounted(); i++)
            msleep(20);
        if (!sd_mounted() && !WORD(SD_MOUNTED) && sd_driver(dev) && !ml_shutdown_requested)
            err = mark_released(dev, first, sectors, buf);
        if (!WORD(SD_MOUNTED))
            sd_restore();
        msleep(300);
        for (int i = 0; i < 200 && !sd_mounted(); i++)
            msleep(20);
        if (!sd_mounted())
            err = "Take the card out and put it back in";
    }
    return err;
}

/* ---- Canon's dialog, from CtrlSrv ---- */

static uint32_t last_check_drawn;

static void draw_check(uint32_t * d)
{
    uint32_t on = checked;
    canon_set_prop(d, ROW_CHECK + OURS, PROP_CHECKED, &on, 4);
    last_check_drawn = on;
    canon_redraw(d);
}

static int our_handler(uint32_t * d, uint32_t b, uint32_t event, uint32_t action, uint32_t e, uint32_t f)
{
    if (hooked)
    {
        if (event == ROW_FIRST + OURS)
        {
            if (action == TOUCH_DOWN)
            {
                checked = !checked;
                draw_check(hooked);
            }
            return 0;
        }
        if (event == EVENT_OK)
        {
            if (checked && save_state != SAVE_READY)
            {
                if (save_state == SAVE_FAILED)
                    NotifyBox(5000, "Can't preserve ML: %s\nPress Q to format without it", save_error);
                else
                    NotifyBox(1500, "Reading ML files...");
                return 0;
            }
            ok_accepted = 1;
        }
    }
    return FN(FORMAT_HANDLER)(d, b, event, action, e, f);
}

static void ui_add_row()
{
    uint32_t * d = FORMAT_DIALOG;
    if (d && d != hooked && CANON_HANDLER(d) == FORMAT_HANDLER && FORMAT_DRIVE == 2)
    {
        for (int w = FIRST_MOVED; w < ROW_FIRST + ROW_COUNT; w++)
            if (canon_get_item(d, w) & 1)       /* an error code */
            {
                hook_pending = 0;
                return;
            }
        for (int w = FIRST_MOVED; w < ROW_FIRST; w++)
        {
            int x, y, item = canon_get_item(d, w);
            canon_get_pos(item, &x, &y);
            canon_set_pos(item, x, y + moved[w - FIRST_MOVED]);
        }
        for (int i = 0; i < ROW_COUNT; i++)
        {
            int from = ROW_FIRST + i, to = from + OURS;
            int x, y, cx, cy, item = canon_get_item(d, from);
            canon_get_pos(item, &x, &y);
            canon_get_size(item, &cx, &cy);
            canon_create_item(d, row_kinds[i], x + (from == ROW_BUTTON ? ICON_X : 0), y + ROW_MOVED + ROW_STEP, cx, cy, to);
            uint32_t * obj = ((uint32_t **) item)[1];
            int props = ((uint32_t *) obj[8])[0];
            for (int p = 5; p <= props; p++)      /* Canon looks up 4 by widget number, ours are past its table */
            {
                void * value = 0;
                uint32_t len = 0;
                if (!canon_get_prop(d, from, 0x80C00000 | p << 8, &value, &len) && value && len && len <= 4)
                    canon_set_prop(d, to, 0x80C00000 | p << 8, value, len);
            }
            canon_set_pos(item, x, y + ROW_MOVED);
            canon_visible(d, to, 1);
        }
        uint32_t icon = ICON_Q;
        canon_set_prop(d, ROW_BUTTON + OURS, PROP_BUTTON, &icon, 4);
        canon_set_text(d, ROW_TEXT + OURS, "Preserve ML and Settings");
        hooked = d;
        CANON_HANDLER(d) = (uint32_t) our_handler;
        draw_check(d);
    }
    hook_pending = 0;
}

static void ui_draw_check()
{
    if (hooked && hooked == FORMAT_DIALOG && last_check_drawn != (uint32_t) checked)
        draw_check(hooked);
}

static void in_ctrlsrv(void (*f)())
{
    canon_ctrlsrv_timer(10, f, f, 0);
}

/* ---- our task ---- */

static int ml_on_sd()
{
    return get_ml_card()->drive_letter[0] == 'B';
}

/* after OK: returns 1 if Canon has formatted the card */
static int wait_for_format()
{
    for (int i = 0; i < 100 && !FORMAT_RUNNING; i++)
        msleep(50);
    while (FORMAT_RUNNING && !ml_shutdown_requested)
        msleep(100);
    for (int i = 0; i < 100 && !sd_mounted() && !ml_shutdown_requested; i++)
        msleep(100);
    for (int i = 0; i < 50 && !is_dir("B:/DCIM") && !is_file("B:/AUTOEXEC.BIN") && !ml_shutdown_requested; i++)
        msleep(100);                    /* Canon creates it last */
    msleep(500);
    return !ml_shutdown_requested && sd_mounted() && !is_file("B:/AUTOEXEC.BIN");
}

static void put_back()
{
    restoring = 1;                      /* takes the buttons; a full lock would close Canon's menu */
    gui_uilock(UILOCK_SHUTTER | UILOCK_POWER_SW);
    NotifyBox(60000, "Putting ML back...\nDon't open the card door");
    const char * err = restore_files();
    if (!err)
        err = make_bootable();
    gui_uilock(UILOCK_NONE);
    restoring = 0;
    msleep(1500);                       /* Canon closes its menu when the card is back */
    if (err)
    {
        beep();
        NotifyBox(20000, "ML is not back on the card:\n%s", err);
        printf("[cardfmt] %s\n", err);
    }
    else
    {
        NotifyBox(6000, "Card formatted\nML and settings preserved");
        printf("[cardfmt] %d entries, %d bytes\n", kept_count, kept_bytes);
    }
}

static void cardfmt_task()
{
    while (!ml_shutdown_requested)
    {
        msleep(50);
        uint32_t * d = FORMAT_DIALOG;
        if (!d)
        {
            hooked = 0;
            hook_pending = 0;
            continue;
        }
        if (FORMAT_DRIVE != 2 || CANON_HANDLER(d) != FORMAT_HANDLER || !ml_on_sd() || !sd_driver(WORD(SD_MOUNTED)))
            continue;

        checked = 1;
        ok_accepted = 0;
        save_state = SAVE_BUSY;
        hooked = 0;
        hook_pending = 1;
        in_ctrlsrv(ui_add_row);
        while (hook_pending && !dialog_gone())
            msleep(10);

        save_error = save_files();
        save_state = save_error ? SAVE_FAILED : SAVE_READY;
        if (save_error)
            printf("[cardfmt] %s\n", save_error);

        while (!dialog_gone())
            msleep(20);
        hooked = 0;
        if (ok_accepted && checked && save_state == SAVE_READY && wait_for_format())
            put_back();
        save_state = SAVE_NONE;
        forget_files();
    }
}

static unsigned int cardfmt_keypress(unsigned int key)
{
    if (restoring)
        return 0;
    if (key != MODULE_KEY_Q || !hooked || hooked != FORMAT_DIALOG)
        return 1;
    checked = !checked;
    in_ctrlsrv(ui_draw_check);
    return 0;
}

static unsigned int cardfmt_init()
{
    if (!is_camera("5D4", "1.3.3"))
        return 0;
    task_create("cardfmt_task", 0x1C, 0x4000, cardfmt_task, 0);
    return 0;
}

static unsigned int cardfmt_deinit()
{
    return 0;
}

MODULE_INFO_START()
    MODULE_INIT(cardfmt_init)
    MODULE_DEINIT(cardfmt_deinit)
MODULE_INFO_END()

MODULE_CBRS_START()
    MODULE_CBR(CBR_KEYPRESS, cardfmt_keypress, 0)
MODULE_CBRS_END()
