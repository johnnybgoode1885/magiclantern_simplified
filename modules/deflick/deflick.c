#include "shoot.h"
#include "config-defines.h"

#include "dryos.h"
#include "bmp.h"
#include "version.h"
#include "config.h"
#include "menu.h"
#include "property.h"
#include "lens.h"
#include "math.h"
#include "raw.h"
#include "histogram.h"
#include "fileprefix.h"
#include "module.h"
#include "console.h"
#include "fio-ml.h"
#include "propvalues.h"
#include "cr2_meter.h"

/* not exported by cores without a photo RAW histogram */
extern WEAK_FUNC(ret_0) int raw_hist_get_percentile_level(int percentile_x10, int gray_projection, int speed);

/* The 5D4 port has no photo RAW buffer, so meter the saved CR2 instead. */
static int meter_from_file = 0;

static CONFIG_INT("post.deflicker", post_deflicker, 0);
static CONFIG_INT("post.deflicker.sidecar", post_deflicker_sidecar_type, 1);
static CONFIG_INT("post.deflicker.prctile", post_deflicker_percentile, 50);
static CONFIG_INT("post.deflicker.level", post_deflicker_target_level, -4);

static int deflicker_last_correction_x100 = 0;
static struct semaphore * deflicker_sem = 0;
static volatile int deflicker_waiting = 0;

static char* xmp_template =
"<x:xmpmeta xmlns:x=\"adobe:ns:meta/\" x:xmptk=\"Magic Lantern\">\n"
" <rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">\n"
"  <rdf:Description rdf:about=\"\"\n"
"    xmlns:dc=\"http://purl.org/dc/elements/1.1/\"\n"
"    xmlns:photoshop=\"http://ns.adobe.com/photoshop/1.0/\"\n"
"    xmlns:crs=\"http://ns.adobe.com/camera-raw-settings/1.0/\"\n"
"   photoshop:DateCreated=\"2050-01-01T00:00:00:00\"\n"
"   photoshop:EmbeddedXMPDigest=\"\"\n"
"   crs:ProcessVersion=\"6.7\"\n"
"   crs:Exposure2012=\"%s%d.%05d\">\n"
"   <dc:subject>\n"
"    <rdf:Bag>\n"
"     <rdf:li>ML Post-Deflicker</rdf:li>\n"
"    </rdf:Bag>\n"
"   </dc:subject>\n"
"  </rdf:Description>\n"
" </rdf:RDF>\n"
"</x:xmpmeta>\n";

static char* ufraw_template =
"<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
"<UFRaw Version='7'>\n"
"<InputFilename>%s</InputFilename>\n"
"<OutputFilename>%s</OutputFilename>\n"
"<Exposure>%s%d.%05d</Exposure>\n"
"<ExposureNorm>1</ExposureNorm>\n"
"<ClipHighlights>film</ClipHighlights>\n"
"<OutputType>4</OutputType>\n"
"</UFRaw>\n";

/* 1 = saved */
static int post_deflicker_save_sidecar_file(int type, char* photo_filename, float ev)
{
    /* find and strip extension */
    char* ext = photo_filename + strlen(photo_filename) - 1;
    while (ext > photo_filename && *ext != '/' && *ext != '.') ext--;
    if (*ext != '.') return 0;
    *ext = 0;
    
    /* find and strip base filename (e.g. IMG_1234) */
    char* p = ext;
    while (p > photo_filename && *p != '/') p--;
    if (*p != '/') return 0;
    *p = 0;
    
    /* path components */
    char* dir = photo_filename; /* A:/DCIM/100CANON */
    char* basename = p+1;       /* IMG_1234 */
    char* extension = ext+1;    /* CR2 */
    
    //~ NotifyBox(2000, "'%s'\n'%s'\n'%s'", dir, basename, extension);
    
    char sidecar[100];
    snprintf(sidecar, sizeof(sidecar), "%s/%s.%s", dir, basename, type ? "UFR" : "XMP");

    FILE* f = FIO_CreateFile(sidecar);
    if (!f) return 0;
    int written = -1;
    if (type == 0)
    {
        /* not sure */
        int evi = ev * 100000;
        
        written = my_fprintf(f, xmp_template, FMT_FIXEDPOINT5S(evi));
    }
    else if (type == 1)
    {
        char raw[100];
        char jpg[100];
        snprintf(raw, sizeof(raw), "%s.%s", basename, extension);
        snprintf(jpg, sizeof(jpg), "%s.JPG", basename);
        ev = COERCE(ev, -6, 6);
        int evi = ev * 100000;
        written = my_fprintf(f, ufraw_template, raw, jpg, FMT_FIXEDPOINT5(evi));
    }
    FIO_CloseFile(f);

    /* card full? do not leave an incomplete file */
    uint32_t size = 0;
    if (written <= 0 || FIO_GetFileSize(sidecar, &size) != 0 || size != (uint32_t)written)
    {
        FIO_RemoveFile(sidecar);
        return 0;
    }
    return 1;
}

static void post_deflicker_save_sidecar_file_for_cr2(int type, int file_number, float ev)
{
    char fn[100];
    snprintf(fn, sizeof(fn), "%s/%s%04d.CR2", get_dcim_dir(), get_file_prefix(), file_number);

    post_deflicker_save_sidecar_file(type, fn, ev);
}

static float raw_to_ev_custom(int raw, int black_level, int white_level)
{
    int raw_max = white_level - black_level;
    float raw_ev = -log2f(raw_max) + log2f(COERCE(raw - black_level, 1, raw_max));
    return raw_ev;
}

static void post_deflicker_task()
{
    /* not quite correct in burst mode, but at least only one task will run at a time */
    /* so at least the last deflicker in a burst sequence should be correct */
    deflicker_waiting++;
    take_semaphore(deflicker_sem, 0);
    deflicker_waiting--;
    
    int raw_fast = raw_hist_get_percentile_level(post_deflicker_percentile*10, GRAY_PROJECTION_GREEN, 4);
    //~ printf("fast deflick: %d\n", raw_fast);
    int raw = raw_fast;
        
    /* no rush? do a precise deflicker */
    for (int i = 0; i < 10; i++)
    {
        msleep(100);
        if (deflicker_waiting) break;
    }
    if (!deflicker_waiting)
    {
        int raw_precise = raw_hist_get_percentile_level(post_deflicker_percentile*10, GRAY_PROJECTION_GREEN, 0);
        //~ printf("precise deflick: %d\n", raw_precise);
        if (raw_precise > 0 && raw_precise < 16384) raw = raw_precise;
    }
    //~ else printf("hurry, hurry\n");
    
    if (raw <= 0 || raw >= 16384)
    {
        deflicker_last_correction_x100 = 0;
        give_semaphore(deflicker_sem);
        return;
    }
    
    /* assume a fixed white level, like most raw image processors do */
    /* any value around 15000 will do (the effect of changing it would be a small shift in exposure, same amount in all images) */
    /* without this, variations in the the default (autodetected) white level will introduce flicker */
    float ev = raw_to_ev_custom(raw, raw_info.black_level, 15000);

    float correction = post_deflicker_target_level - ev;
    deflicker_last_correction_x100 = (int)roundf(correction * 100);

    printf("deflick corr: %s%d.%02d\n", FMT_FIXEDPOINT2S(deflicker_last_correction_x100));
    post_deflicker_save_sidecar_file_for_cr2(post_deflicker_sidecar_type, get_shooting_card()->file_number, correction);
    give_semaphore(deflicker_sem);
}

enum { METER_READ = 4096, METER_IO = 6 * 5461 };

struct meter_job
{
    char path[100];
    FILE *file;
    uint8_t *io;            /* uncached, for FIO */
    uint8_t row[METER_IO];
    struct cr2_bayer raw;
    uint32_t histogram[CR2_METER_LEVELS];
};

static volatile int meter_running = 0;
static int metered_number = -1;     /* last picture already handled */
static const struct card_info *metered_card = 0;

/* pictures not handled yet, or -1 after a card change or renumbering */
static int meter_backlog()
{
    const struct card_info *card = get_shooting_card();
    int count = MOD(card->file_number - metered_number, 9999);
    return metered_number < 0 || card != metered_card || count > 100 ? -1 : count;
}

static int meter_busy()
{
    return ml_shutdown_requested || !post_deflicker || RECORDING || is_movie_mode();
}

static int meter_read(void *context, uint32_t offset, void *out, unsigned count)
{
    struct meter_job *job = context;
    if (meter_busy() || FIO_SeekSkipFile(job->file, offset, SEEK_SET) != (int64_t)offset)
        return 0;
    for (unsigned done = 0; done < count; )
    {
        unsigned n = MIN(count - done, METER_READ);
        if (FIO_ReadFile(job->file, job->io, n) != (int)n)
            return 0;
        memcpy((uint8_t *)out + done, job->io, n);
        done += n;
    }
    return 1;
}

/* 1: sidecar saved, 0: file absent, still being written or not usable */
static int meter_picture(struct meter_job *job, int number)
{
    uint32_t before, after;
    struct cr2_meter meter;

    snprintf(job->path, sizeof(job->path), "%s/%s%04d.CR2", get_dcim_dir(), get_file_prefix(), number);
    if (FIO_GetFileSize(job->path, &before) != 0 || before < 16)
        return 0;
    msleep(300);
    if (FIO_GetFileSize(job->path, &after) != 0 || after != before)
        return 0;

    job->file = FIO_OpenFile(job->path, O_RDONLY | O_SYNC);
    if (!job->file)
        return 0;
    struct cr2_input input = {job, after, meter_read};
    int ok = cr2_meter_green(&input, &job->raw, job->histogram, job->row, sizeof(job->row),
                             post_deflicker_percentile, &meter);
    FIO_CloseFile(job->file);
    if (!ok)
        return 0;

    float ev = raw_to_ev_custom(meter.level, meter.black, 15000);
    float correction = post_deflicker_target_level - ev;
    deflicker_last_correction_x100 = (int)roundf(correction * 100);
    printf("deflick %04d: %s%d.%02d\n", number, FMT_FIXEDPOINT2S(deflicker_last_correction_x100));

    /* next to the CR2, even if the card or the folder was changed meanwhile */
    char fn[sizeof(job->path)];
    snprintf(fn, sizeof(fn), "%s", job->path);
    return post_deflicker_save_sidecar_file(post_deflicker_sidecar_type, fn, correction);
}

static void meter_task()
{
    struct meter_job *job = malloc(sizeof(*job));
    uint8_t *io = fio_malloc(METER_READ);
    if (job && io)
    {
        job->io = io;
        while (!meter_busy() && meter_backlog() > 0)
        {
            int number = metered_number % 9999 + 1;
            /* wait for the camera to finish saving, up to 30 seconds */
            int saved = 0;
            for (int i = 0; i < 60 && !saved && !meter_busy(); i++)
            {
                msleep(500);
                saved = meter_picture(job, number);

                /* only a JPEG was taken? */
                if (!saved && i >= 10 && !is_file(job->path))
                {
                    char *ext = job->path + strlen(job->path) - 3;
                    memcpy(ext, "JPG", 3);
                    if (is_file(job->path)) break;
                }
            }
            if (!saved)
                printf("deflick %04d: no usable CR2\n", number);
            metered_number = number;
        }
    }
    if (io) fio_free(io);
    free(job);
    meter_running = 0;
}

/* Follow Canon's file number, so image review is not needed and every
 * picture in a burst gets its own sidecar. */
static unsigned int post_deflicker_poll()
{
    if (!meter_from_file || meter_running) return 0;

    int count = meter_backlog();
    if (meter_busy() || count < 0)
    {
        /* off or first look: start from the current picture */
        metered_card = get_shooting_card();
        metered_number = metered_card->file_number;
        return 0;
    }
    if (count == 0) return 0;

    meter_running = 1;
    unsigned task = task_create("deflick_cr2", 0x1c, 0x2000, meter_task, (void*) 0);
    if (!task || (task & 1))
    {
        metered_number = metered_card->file_number;
        meter_running = 0;
    }
    return 0;
}

static void post_deflicker_step()
{
    if (!post_deflicker || meter_from_file) return;

    /* not a really good idea to slow down the property task */
    /* must have a lower priority than clock_task */
    task_create("deflicker_task", 0x1a, 0x1000, post_deflicker_task, (void*) 0);
}

static MENU_UPDATE_FUNC(post_deflicker_update)
{
    if (!meter_from_file && !can_use_raw_overlays_photo())
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Photo RAW data not available.");

    if (is_hdr_bracketing_enabled())
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Not compatible with HDR bracketing.");

    if (!meter_from_file && image_review_time == 0)
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Enable image review from Canon menu.");
    
    if (!meter_from_file && is_continuous_drive())
        MENU_SET_WARNING(MENU_WARN_ADVICE, "Not fully compatible with continuous drive.");

    if (meter_from_file)
        MENU_SET_WARNING(MENU_WARN_INFO, "Needs full-size RAW. Sidecar follows a few seconds after the picture.");

    if (post_deflicker)
    {
        MENU_SET_VALUE(post_deflicker_sidecar_type ? "UFRaw" : "XMP");
        MENU_SET_RINFO("%dEV/%d%%", post_deflicker_target_level, post_deflicker_percentile);
    }
    
    if (post_deflicker && post_deflicker_sidecar_type==1)
        MENU_SET_WARNING(MENU_WARN_INFO, "You must rename *.UFR to *.ufraw: rename 's/UFR$/ufraw/' *");
}

PROP_HANDLER(PROP_GUI_STATE)
{
    uint32_t *data = buf;
    if (data[0] == GUISTATE_QR)
    {
        post_deflicker_step();
    }
}

static struct menu_entry post_deflicker_menu[] = {
    {
        .name = "Post Deflicker", 
        .priv = &post_deflicker, 
        .max = 1,
        .update = post_deflicker_update,
        .help  = "Create sidecar files with exposure compensation,",
        .help2 = "so all your pics look equally exposed, without flicker.",
        .works_best_in = DEP_PHOTO_MODE,
        .submenu_width = 710,
        .children =  (struct menu_entry[]) {
            {
                .name = "Sidecar file type",
                .priv = &post_deflicker_sidecar_type,
                .max = 1,
                .choices = CHOICES("Adobe XMP", "UFRaw"),
                .help = "Sidecar file format, for deflicker metadata.",
            },
            {
                .name = "Deflicker percentile",
                .priv = &post_deflicker_percentile,
                .min = 20,
                .max = 80,
                .unit = UNIT_PERCENT,
                .help  = "Where to meter for deflicking. Recommended: 50% (median).",
                .help2 = "Try 75% if you get black borders (e.g. Samyang 8mm on 5D).",
            },
            {
                .name = "Deflicker target level",
                .priv = &post_deflicker_target_level,
                .min = -8,
                .max = -1,
                .choices = CHOICES("-8 EV", "-7 EV", "-6 EV", "-5 EV", "-4 EV", "-3 EV", "-2 EV", "-1 EV"),
                .help = "Where to place the exposure level for processed pics",
                .help2 = "EV below overexposure.",
            },
            MENU_EOL,
        },
    },
};

static unsigned int post_deflicker_init()
{
    meter_from_file = is_camera("5D4", "1.3.3");
    deflicker_sem = create_named_semaphore("deflicker_sem", SEM_CREATE_UNLOCKED);
    menu_add("Shoot", post_deflicker_menu, COUNT(post_deflicker_menu));
    return 0;
}

MODULE_INFO_START()
    MODULE_INIT(post_deflicker_init)
MODULE_INFO_END()

MODULE_CONFIGS_START()
    MODULE_CONFIG(post_deflicker)
    MODULE_CONFIG(post_deflicker_sidecar_type)
    MODULE_CONFIG(post_deflicker_percentile)
    MODULE_CONFIG(post_deflicker_target_level)
MODULE_CONFIGS_END()

MODULE_CBRS_START()
    MODULE_CBR(CBR_SHOOT_TASK, post_deflicker_poll, 0)
MODULE_CBRS_END()

MODULE_PROPHANDLERS_START()
    MODULE_PROPHANDLER(PROP_GUI_STATE)
MODULE_PROPHANDLERS_END()
