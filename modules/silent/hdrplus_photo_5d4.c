/* Full-resolution photo merge for the 5D4, using two Canon card originals.
 * No release emulation or dependence on reused still DMA buffers. */
#include <dryos.h>
#include <fileprefix.h>
#include <fio-ml.h>
#include <lens.h>
#include <menu.h>
#include <module.h>
#include <propvalues.h>
#include <tasks.h>
#include "hdrplus_cr2_dng.h"

enum { HDRPLUS_PHOTO_WIDTH = 6720, HDRPLUS_PHOTO_HEIGHT = 4480, HDRPLUS_IO = 65536 };
static int first_number = 1;
static volatile int photo_running;
static volatile int photo_cancelled;

struct photo_input
{
    FILE *file;
    uint8_t *io;
};

struct photo_job
{
    char first[64], second[64], temp[64], final[64];
    struct photo_input a, b;
    struct cr2_bayer ref, donor;
    struct cr2_dng dng;
    FILE *file;
    uint64_t black_sum;
    unsigned black_count;
};

static int photo_stopped(void)
{
    return photo_cancelled || ml_shutdown_requested || RECORDING || lens_info.job_state || is_movie_mode();
}

static int photo_read_at(void *context, uint32_t offset, void *out, unsigned count)
{
    struct photo_input *in = context;
    if (photo_stopped() || count > 4096 ||
        FIO_SeekSkipFile(in->file, offset, SEEK_SET) != offset ||
        FIO_ReadFile(in->file, in->io, count) != (int)count)
        return 0;
    memcpy(out, in->io, count);
    return 1;
}

static int photo_open(struct photo_input *in, struct cr2_bayer *image, const char *path)
{
    uint32_t bytes;
    if (FIO_GetFileSize(path, &bytes) != 0 || bytes < 16)
        return 0;
    in->file = FIO_OpenFile(path, O_RDONLY);
    if (!in->file)
        return 0;
    struct cr2_input input = {in, bytes, photo_read_at};
    return cr2_open_bayer(image, &input);
}

static int photo_write_at(void *context, uint32_t offset, const void *in, unsigned count)
{
    struct photo_job *job = context;
    return !photo_stopped() && FIO_SeekSkipFile(job->file, offset, SEEK_SET) == offset &&
           FIO_WriteFile(job->file, in, count) == (int)count;
}

static int photo_span(void *context, unsigned x, unsigned y,
                      const uint16_t *samples, unsigned count)
{
    struct photo_job *job = context;
    const struct cr2_photo *p = &job->dng.photo;
    /* Sample the left masked band, skipping the outer edge and the
     * transition into active pixels. Include both Bayer row parities. */
    if (y >= p->y && y - p->y < p->height && ((y - p->y) & 31) < 2 &&
        p->x >= 80 && x < p->x - 16)
    {
        const unsigned end = MIN(x + count, p->x - 16);
        for (unsigned i = MAX(x, 32); i < end; i++)
        {
            unsigned value = samples[i - x];
            if (value >= 512 && value <= 4096)
            {
                job->black_sum += value;
                job->black_count++;
            }
        }
    }
    return cr2_dng_span(&job->dng, x, y, samples, count);
}

static void hdrplus_photo_task(void *context)
{
    struct photo_job *job = context;
    uint8_t *io = NULL;
    uint16_t *scratch = NULL;
    int temp_created = 0, ok = 0;
    struct cr2_photo donor;
    const uint32_t bytes = CR2_DNG_DATA + HDRPLUS_PHOTO_WIDTH * HDRPLUS_PHOTO_HEIGHT * 2u;
    uint64_t space;
    if (photo_stopped() || is_file(job->final) || is_file(job->temp) ||
        !get_card_free_bytes(get_shooting_card(), &space) || space < 2ull * bytes + (64u << 20) ||
        !photo_open(&job->a, &job->ref, job->first) || !photo_open(&job->b, &job->donor, job->second) ||
        !cr2_photo_info(&job->ref, &job->dng.photo) || !cr2_photo_info(&job->donor, &donor) ||
        !cr2_same_exposure(&job->dng.photo, &donor) || job->dng.photo.model != 0x80000349 ||
        ((job->dng.photo.x | job->dng.photo.y) & 1) ||
        job->dng.photo.width != HDRPLUS_PHOTO_WIDTH || job->dng.photo.height != HDRPLUS_PHOTO_HEIGHT)
        goto finish;

    unsigned span = MAX(job->ref.slice_width, job->ref.last_slice);
    unsigned capacity = job->ref.scan_width + job->donor.scan_width + 4 * span;
    scratch = malloc(capacity * sizeof(*scratch));
    io = fio_malloc(HDRPLUS_IO);
    if (!scratch || !io)
        goto finish;
    job->file = FIO_CreateFile(job->temp);
    if (!job->file)
        goto finish;
    temp_created = 1;

    /* Some Canon FIO implementations cannot seek beyond the end of a file.
     * Pre-size sequentially, and write the identifying header only last. */
    memset(io, 0, HDRPLUS_IO);
    for (uint32_t remaining = bytes; remaining; )
    {
        unsigned n = MIN(remaining, HDRPLUS_IO);
        if (photo_stopped() || FIO_WriteFile(job->file, io, n) != (int)n)
            goto finish;
        remaining -= n;
        msleep(1);
    }
    job->dng.context = job;
    job->dng.write = photo_write_at;
    job->dng.line = (void *)io;
    job->dng.line_capacity = HDRPLUS_IO / sizeof(uint16_t);
    if (!cr2_merge_pair(&job->ref, &job->donor, scratch, capacity, 16383, 96,
                        photo_span, job) || job->black_count < 4096)
        goto finish;
    unsigned black = (unsigned)(job->black_sum / job->black_count);
    if (!cr2_dng_header(&job->dng, black, 16383))
        goto finish;
    FIO_CloseFile(job->file);
    job->file = NULL;
    uint32_t length;
    if (!photo_stopped() && !is_file(job->final) &&
        FIO_GetFileSize(job->temp, &length) == 0 && length == bytes)
    {
        /* On this port FIO_RenameFile may copy. A failed copy can leave a
         * destination behind even though it was absent before publication. */
        if (FIO_RenameFile(job->temp, job->final) == 0 &&
            FIO_GetFileSize(job->final, &length) == 0 && length == bytes)
            ok = 1;
        else
            FIO_RemoveFile(job->final);
    }
finish:
    if (job->file) FIO_CloseFile(job->file);
    if (job->a.file) FIO_CloseFile(job->a.file);
    if (job->b.file) FIO_CloseFile(job->b.file);
    if (job->a.io) fio_free(job->a.io);
    if (job->b.io) fio_free(job->b.io);
    if (temp_created) FIO_RemoveFile(job->temp);
    if (io) fio_free(io);
    free(scratch);
    free(job);
    if (!ml_shutdown_requested)
        NotifyBox(5000, ok ? "HDR+: full RAW DNG saved" : "HDR+: pair rejected or save failed");
    photo_running = 0;
}

static MENU_SELECT_FUNC(hdrplus_photo_start)
{
    if (photo_running || photo_stopped())
        return;
    const char *dir = get_dcim_dir(), *prefix = get_file_prefix();
    if (strlen(prefix) != 4 || strlen(dir) > 48 || first_number < 1 || first_number > 9998)
        return;
    for (int i = 0; i < 4; i++)
        if (!((prefix[i] >= 'A' && prefix[i] <= 'Z') ||
              (prefix[i] >= '0' && prefix[i] <= '9') || prefix[i] == '_'))
            return;
    struct photo_job *job = malloc(sizeof(*job));
    if (!job)
        return;
    memset(job, 0, sizeof(*job));
    job->a.io = fio_malloc(4096);
    job->b.io = fio_malloc(4096);
    if (!job->a.io || !job->b.io)
    {
        if (job->a.io) fio_free(job->a.io);
        if (job->b.io) fio_free(job->b.io);
        free(job);
        return;
    }
    /* Match Canon's current file prefix and DCIM directory. Never search or
     * switch to another card if a source is absent. */
    snprintf(job->first, sizeof(job->first), "%s/%s%04d.CR2", dir, prefix, first_number);
    snprintf(job->second, sizeof(job->second), "%s/%s%04d.CR2", dir, prefix, first_number + 1);
    snprintf(job->temp, sizeof(job->temp), "%s/HDR_%04d.TMP", dir, first_number);
    snprintf(job->final, sizeof(job->final), "%s/HDR_%04d.DNG", dir, first_number);
    photo_running = 1;
    unsigned task = task_create("hdr_photo", 0x1c, 0x2000, hdrplus_photo_task, job);
    if (!task || (task & 1))
    {
        fio_free(job->a.io);
        fio_free(job->b.io);
        free(job);
        photo_running = 0;
    }
}

static struct menu_entry hdrplus_photo_menu[] = {
    {
        .name = "HDR+ photo",
        .select = menu_open_submenu,
        .depends_on = DEP_PHOTO_MODE,
        .help = "Merge adjacent full-size Canon CR2s at fixed exposure.",
        .children = (struct menu_entry[]) {
            { .name = "First CR2 number", .priv = &first_number, .min = 1, .max = 9998,
              .help = "Use two consecutive RAW files in Canon's current folder." },
            { .name = "Merge pair", .select = hdrplus_photo_start, .icon_type = IT_ACTION,
              .help = "Create HDR_number.DNG. Use a steady camera and manual exposure." },
            MENU_EOL
        },
    },
};

void hdrplus_photo_add_menu(void)
{
    if (is_camera("5D4", "1.3.3"))
        menu_add("Shoot", hdrplus_photo_menu, COUNT(hdrplus_photo_menu));
}

void hdrplus_photo_stop(void)
{
    photo_cancelled = 1;
    for (unsigned i = 0; photo_running && i < 50; i++)
        msleep(20);
}
