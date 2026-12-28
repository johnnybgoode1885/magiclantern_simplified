/* HDR+ and Night Sight for the 5D4: merge the last handheld burst of Canon
 * CR2s on the card to one RAW DNG. Runs after the shots, from the originals.
 * Only Shoot Night Sight can request new exposures. Its electronic shutter
 * reads the sensor in movie Live View and never releases the mechanical one. */
#include <dryos.h>
#include <exmem.h>
#include <fileprefix.h>
#include <fio-ml.h>
#include <lens.h>
#include <focus.h>
#include <shoot.h>
#include <zebra.h>
#include <property.h>
#include <menu.h>
#include <module.h>
#include <propvalues.h>
#include <tasks.h>
#include <timer.h>
#include <raw.h>
#include <powersave.h>
#include <bmp.h>
#include "hdrplus_session.h"
#include "hdrplus_quick.h"
#include "hdrplus_control.h"
#include "hdrplus_card.h"
#include "hdrplus_srm.h"

extern volatile int ml_taking_pic;
extern void dcache_clean(uint32_t address, uint32_t bytes);

enum
{
    HDRPLUS_SKIP = 100,       /* newer photos and clips passed over */
    HDRPLUS_SPARE = 24 << 20,   /* photo memory left for Canon */
};
extern int hdrplus_shots, hdrplus_method, hdrplus_later, hdrplus_shutter;    /* saved, see silent_5d4.c */
enum { SHUTTER_ELECTRONIC, SHUTTER_MECHANICAL };
enum { METHOD_QUICK, METHOD_CAREFUL };
static int brighten = 1;
volatile int hdrplus_running;
volatile int hdrplus_cancelled;
static volatile int hdrplus_closing;
static volatile int night_active;

struct photo_strip { uint32_t at, bytes; };     /* where a CR2 has its RAW data */

struct photo_job
{
    char dir[52], prefix[5], final[64], picture[64];
    int last, method, night;
    struct card_info *card;       /* only set for a new capture */
    unsigned tv, av, iso;
    unsigned most;
    unsigned count;
    unsigned shot;                          /* released, only for a new capture */
    int start;                              /* clock at the first release */
    int when[HQ_SHOTS];                     /* ms after the first release */
    int up[HQ_SHOTS];                       /* when the button read as up again, -1 for never */
    int enough;                             /* a half-press ended the series */
    int later;                              /* leave the merge to the PC */
    struct photo_strip strip[HQ_SHOTS];     /* the newest shot first */
    struct cr2_photo first;                 /* the oldest */
    struct hs_session session;
    struct cr2_bayer image;
    struct card_source source;
    uint8_t *thumbs, *work, *scratch, *header;
    struct memSuite *memory;    /* shots kept in memory */
    unsigned kept, merged;
    FILE *picture_file;
    int spill_made[HB_MAX_FRAMES], final_made, picture_made;
    struct hf_look look;
    struct hj_writer jpeg;
};

/* Shots of a burst that will be merged. */
static unsigned photo_most(void)
{
    const unsigned most = hdrplus_method == METHOD_QUICK ? HQ_SHOTS : HB_MAX_FRAMES;
    return (unsigned)hdrplus_shots < most ? (unsigned)hdrplus_shots : most;
}

/* Rough estimate only. Card speed and free photo memory affect both methods. */
static unsigned photo_expected(void)
{
    const unsigned n = photo_most();
    return hdrplus_method == METHOD_QUICK ? (57 * n + 25) / 50 : 74 + 43 * n;
}

#include "hdrplus_button.h"

static int photo_stopped(void)
{
    if (night_active && (lv || (night_active == 1 && night_pressed()))) hdrplus_cancelled = 1;
    return hdrplus_cancelled || hdrplus_closing || ml_shutdown_requested || RECORDING || is_movie_mode();
}

static int photo_read_source(void *source, uint32_t offset, void *out, unsigned count)
{
    return !photo_stopped() && card_fetch(source, offset, out, count);
}

static int photo_read_spill(void *file, uint32_t offset, void *out, unsigned bytes)
{
    return !photo_stopped() && card_read(CARD_READ, file, offset, out, bytes);
}

/* Returns before the data is written. An error shows at the next transfer. */
static int photo_append(void *file, const void *data, unsigned bytes)
{
    if (!card_wait(&card_written) || photo_stopped())
        return 0;
    card_start(&card_written, CARD_WRITE, file, 0, (void *)data, bytes);
    return 1;
}

static void photo_read_ahead(void *file, uint32_t offset, void *out, unsigned bytes)
{
    if (!photo_stopped())
        card_start(&card_ahead, CARD_READ, file, offset, out, bytes);
    else
        card_ahead.ok = 0;
}

static int photo_arrive(void) { return card_wait(&card_ahead); }

static const struct hs_files photo_files = { photo_read_spill, photo_append, photo_read_ahead, photo_arrive };

static int photo_open(struct photo_job *job, int number)
{
    char path[64];
    snprintf(path, sizeof(path), "%s/%s%04d.CR2", job->dir, job->prefix, number);
    struct card_source *in = &job->source;
    in->held = 0;
    if (FIO_GetFileSize(path, &in->size) != 0 || in->size < 16)
        return 0;
    in->file = FIO_OpenFile(path, O_RDONLY);
    if (!in->file)
        return 0;
    struct cr2_input input = {in, in->size, photo_read_source};
    return cr2_open_bayer(&job->image, &input);
}

static void photo_close(struct photo_job *job)
{
    card_forget(&job->source);
    if (job->source.file)
        FIO_CloseFile(job->source.file);
    job->source.file = NULL;
}

static void photo_spill_name(const struct photo_job *job, unsigned f, char path[64])
{
    snprintf(path, 64, "%s/HDRP%02d.TMP", job->dir, f);
}

/* 5D4 1.3.3 directory entry, read back from the camera: mode at 0, size at 8, date at 16, name at 24.
 * convert_fio_file_info() returns the size as the date here, so take the date directly. */
static uint32_t photo_file_date(const struct fio_file *file) { return ((const uint32_t *)file)[4]; }

/* Canon's file name setting can replace the factory prefix, which is all
 * get_file_prefix() knows. Take the prefix from the newest photo itself. */
static void photo_find_prefix(struct photo_job *job)
{
    struct fio_file *file = alloc_fio_file();
    uint32_t newest = 0;
    char tail[9];
    if (!file)
        return;
    snprintf(tail, sizeof(tail), "%04d.CR2", job->last);
    struct fio_dirent *dir = FIO_FindFirstEx(job->dir, file);
    if (dir && !((uintptr_t)dir & 1))
    {
        do {
            struct file_info info = convert_fio_file_info(file);
            if (!(info.mode & 0x10) && strlen(info.name) == 12 && !memcmp(info.name + 4, tail, 8) &&
                photo_file_date(file) >= newest)
            {
                newest = photo_file_date(file);
                memcpy(job->prefix, info.name, 4);
            }
        } while (!photo_stopped() && !FIO_FindNextEx(dir, file));
        FIO_FindClose(dir);
    }
    free(file);
}

static int photo_supported(const struct photo_job *job, const struct cr2_photo *frame)
{
    const struct cr2_bayer *raw = &job->image;
    /* The hardware decoder is configured for exactly two 3440-wide slices. */
    return raw->width == 6880 && raw->height == 4544 &&
           (job->method != METHOD_QUICK ||
            (raw->components == 4 && raw->scan_height == 2272 && raw->scan_width == 13760 &&
             raw->full_slices == 1 && raw->slice_width == 3440 && raw->last_slice == 3440)) &&
           frame->model == 0x80000349 && frame->width == 6720 && frame->height == 4480 &&
           frame->x >= HS_MARGIN + HS_BORDER + 16 && !((frame->x | frame->y) & 1);
}

static int photo_prefix_valid(const char *prefix)
{
    for (int i = 0; i < 4; i++)
        if (!((prefix[i] >= 'A' && prefix[i] <= 'Z') ||
              (prefix[i] >= '0' && prefix[i] <= '9') || prefix[i] == '_'))
            return 0;
    return 1;
}

static int photo_start(int method, unsigned shots, int capture);
#include "hdrplus_electronic.h"
#include "hdrplus_capture.h"

/* Walk back from the newest file while shots belong together. */
static unsigned photo_find_burst(struct photo_job *job)
{
    struct cr2_photo late = {0}, early;
    unsigned count = 0;
    while (count < job->most && job->last - (int)count > 0)
    {
        const int ok = photo_open(job, job->last - count) && cr2_photo_info(&job->image, &early);
        photo_close(job);
        if (!ok || !photo_supported(job, &early) ||
            (count && !hs_same_burst(&early, &late)))
            break;
        const uint32_t start = job->image.start;
        job->strip[count] = (struct photo_strip){ start, job->image.end - start };
        job->first = late = early;
        count++;
    }
    return count;
}

/* Rows held in memory for every shot, all or none. */
static int photo_windows(struct photo_job *job, unsigned rows)
{
    struct hs_session *s = &job->session;
    unsigned f = 0;
    while (f < job->count && (s->frame[f].window = tmp_malloc(job->image.width * rows * 2)))
        f++;
    s->window_rows = rows;
    if (f == job->count)
        return 1;
    while (f--)
    {
        free(s->frame[f].window);
        s->frame[f].window = NULL;
    }
    return 0;
}

/* Before the first shot is decoded only the sensor's size is known. */
static unsigned photo_work_bytes(const struct photo_job *job)
{
    const struct hb_burst whole = { .width = job->image.width };
    return hb_work_bytes(&whole, job->count);
}

/* Hand out pieces of a frame from the photo memory, whole frames only. Returns
 * how many bytes of it that takes. With no session it only counts. */
static uint32_t photo_carve(struct photo_job *job, struct hs_session *s, uint32_t room)
{
    const uint32_t bytes = hs_piece_bytes(&job->image);
    const unsigned pieces = hs_pieces(&job->image);
    uint32_t passed = 0, whole = 0;
    unsigned n = 0;
    for (struct memChunk *c = GetFirstChunkFromSuite(job->memory); c;
         c = GetNextMemoryChunk(job->memory, c))
    {
        const uint32_t size = GetSizeOfMemoryChunk(c);
        uint8_t *at = CACHEABLE(GetMemoryAddressOfMemoryChunk(c));
        const uint32_t skip = -(uint32_t)at & 31;
        for (uint32_t used = skip; used + bytes <= size; used += bytes)
        {
            if (n == job->count * pieces || passed + used + bytes > room)
                break;
            if (s)
                s->frame[n / pieces].piece[n % pieces] = (uint16_t *)(void *)(at + used);
            if (++n % pieces == 0)
                whole = passed + used + bytes;
        }
        passed += size;
    }
    /* A frame that is only partly there goes to the card. */
    for (; s && n % pieces; n--)
        s->frame[n / pieces].piece[n % pieces - 1] = NULL;
    return whole;
}

/* As many unpacked shots as fit into the photo memory stay there. */
static void photo_keep_shots(struct photo_job *job)
{
    job->memory = shoot_malloc_suite(0);
    if (!job->memory)
        return;
    uint32_t all = 0;
    for (struct memChunk *c = GetFirstChunkFromSuite(job->memory); c;
         c = GetNextMemoryChunk(job->memory, c))
        all += GetSizeOfMemoryChunk(c);
    const uint32_t need = all > HDRPLUS_SPARE ? photo_carve(job, NULL, all - HDRPLUS_SPARE) : 0;
    shoot_free_suite(job->memory);
    job->memory = need ? shoot_malloc_suite(need) : NULL;
    if (job->memory)
        photo_carve(job, &job->session, UINT32_MAX);
}


#include "hdrplus_chip.h"
#include "hdrplus_crew.h"
#include "hdrplus_quick_5d4.h"

static const char *photo_merge(struct photo_job *job)
{
    struct hs_session *s = &job->session;
    struct hb_burst *b = &s->burst;
    char path[64];
    if (job->card)
    {
        /* Exact, confirmed exposures only. Never search backward on failure. */
        const char *problem = night_capture(job);
        if (photo_stopped()) return "Night Sight: cancelled";
        return problem || job->later ? problem : quick_merge(job);
    }
    photo_find_prefix(job);
    /* Single photos may follow the burst. */
    for (int skipped = 0; skipped < HDRPLUS_SKIP && job->last > 1 && !photo_stopped(); skipped++, job->last--)
        if ((job->count = photo_find_burst(job)) >= 2)
            break;
    if (job->count < 2 || photo_stopped())
        return photo_stopped() ? "HDR+: cancelled" : "HDR+: no burst in the last photos";
    snprintf(job->final, sizeof(job->final), "%s/" "HDR" "_%04d.DNG", job->dir, job->last - job->count + 1);
    if (is_file(job->final))
        return "HDR+: this burst is already merged";

    if (job->method == METHOD_QUICK)
        return quick_merge(job);

    uint64_t space;
    /* One 63 MB scratch file per shot, and room to publish the result. */
    if (!night_space(job->final, &space) ||
        space < (uint64_t)(job->count + 3) * (63u << 20))
        return "HDR+: not enough card space";

    for (unsigned f = 0; f < job->count; f++)
    {
        NotifyBox(60000, "HDR+: reading shot %d of %d", f + 1, job->count);
        if (!photo_open(job, job->last - job->count + 1 + f))
            return "HDR+: could not read a shot";
        if (!f)
        {
            s->io = fio_malloc(hs_io_bytes(&job->image));
            s->io_next = fio_malloc(hs_io_bytes(&job->image));
            s->save = fio_malloc(hs_save_bytes(&job->image));
            s->save_next = fio_malloc(hs_save_bytes(&job->image));
            job->scratch = tmp_malloc(hs_scratch_bytes(&job->image));
            job->thumbs = tmp_malloc(hs_thumb_bytes(&job->image) * job->count);
            job->work = tmp_malloc(photo_work_bytes(job));
            if (!s->io || !s->io_next || !s->save || !s->save_next || !job->scratch || !job->thumbs || !job->work ||
                (!photo_windows(job, 2 * HS_WINDOW_MOST) && !photo_windows(job, HS_WINDOW_MOST) &&
                 !photo_windows(job, HS_WINDOW)))
                return "HDR+: not enough memory, use fewer shots";
            photo_keep_shots(job);
            for (job->kept = 0; job->kept < job->count && s->frame[job->kept].piece[0]; ) job->kept++;
        }
        b->frame[f].thumb = (uint16_t *)job->thumbs + f * (hs_thumb_bytes(&job->image) / 2);
        FILE *spill = NULL;
        if (!s->frame[f].piece[0])
        {
            photo_spill_name(job, f, path);
            if (is_file(path)) return "HDR+: scratch file already exists";
            spill = FIO_CreateFile(path);
            if (!spill)
                return "HDR+: could not write to the card";
            job->spill_made[f] = 1;
        }
        s->frame[f].spill = spill;
        const int decoded = hs_decode(s, f, &job->image, job->scratch), ok = card_wait(&card_written) && decoded;
        photo_close(job);
        if (spill) FIO_CloseFile(spill);
        s->frame[f].spill = NULL;
        if (!ok)
            return photo_stopped() ? "HDR+: cancelled" : "HDR+: a shot is damaged or differs";
        if (!spill)
            continue;
        s->frame[f].spill = FIO_OpenFile(path, O_RDONLY);
        if (!s->frame[f].spill)
            return "HDR+: could not read the card";
    }

    if (photo_stopped()) return "HDR+: cancelled";
    if (is_file(job->final)) return "HDR+: this burst is already merged";
    s->output = FIO_CreateFile(job->final);
    if (!s->output)
        return "HDR+: could not write to the card";
    job->final_made = 1;
    NotifyBox(300000, "HDR+: merging %d shots", job->count);
    unsigned merged = hs_merge(s, job->count, job->work, job->night, job->header);
    if (!card_wait(&card_written)) merged = 0;
    if (!merged)
        return photo_stopped() ? "HDR+: cancelled" : "HDR+: the shots do not match";
    /* The header goes in last. Until then the file is not a DNG. */
    if (FIO_SeekSkipFile(s->output, 0, SEEK_SET) != 0 ||
        FIO_WriteFile(s->output, job->header, HDRPLUS_DNG_DATA) != HDRPLUS_DNG_DATA)
        return "HDR+: save failed";
    FIO_CloseFile(s->output);
    s->output = NULL;
    const uint32_t bytes = HDRPLUS_DNG_DATA + b->width * b->height * 2;
    uint32_t length;
    if (FIO_GetFileSize(job->final, &length) != 0 || length != bytes)
        return "HDR+: save failed";
    night_written(job->final, length);
    job->final_made = 0;
    return NULL;
}

/* Scratch files and merge memory. */
static void photo_release(struct photo_job *job)
{
    struct hs_session *s = &job->session;
    char path[64];
    card_wait(&card_ahead);
    for (unsigned f = 0; f < HB_MAX_FRAMES; f++)
    {
        if (s->frame[f].spill) FIO_CloseFile(s->frame[f].spill);
        if (s->frame[f].window) free(s->frame[f].window);
        s->frame[f].spill = NULL;
        s->frame[f].window = NULL;
        if (job->spill_made[f])
        {
            photo_spill_name(job, f, path);
            FIO_RemoveFile(path);
        }
        job->spill_made[f] = 0;
        for (unsigned i = 0; i < HS_PIECES && s->frame[f].piece[i]; i++)
        {
            /* Nothing may be written back from the cache once Canon has it. */
            dcache_clean((uint32_t)s->frame[f].piece[i], hs_piece_bytes(&job->image));
            s->frame[f].piece[i] = NULL;
        }
    }
    if (job->memory)
    {
        shoot_free_suite(job->memory);
        job->memory = NULL;
    }
    if (job->scratch) free(job->scratch);
    if (job->thumbs) free(job->thumbs);
    if (job->work) free(job->work);
    job->scratch = job->thumbs = job->work = NULL;
}

/* The JPEG is made in cached memory. The merge is done with save by now. */
static int photo_append_jpeg(void *context, const void *data, unsigned bytes)
{
    struct photo_job *job = context;
    struct hs_session *s = &job->session;
    hd_copy(s->save, data, bytes);
    return hs_append(s, job->picture_file, &s->save, &s->save_next, bytes);
}

/* The finished JPEG beside the DNG. The DNG stays whatever happens here. */
static const char *photo_finish(struct photo_job *job)
{
    struct hs_session *s = &job->session;
    unsigned merged = 1;
    uint32_t length;
    for (unsigned f = 0; f < job->count; f++) merged += s->burst.frame[f].used;
    photo_release(job);
    snprintf(job->picture, sizeof(job->picture), "%s/" "HDR" "_%04d.JPG", job->dir, job->last - job->count + 1);
    if (is_file(job->picture))
        return "the JPEG already exists";
    NotifyBox(300000, "HDR+: finishing the picture");
    job->work = tmp_malloc(hf_work_bytes(s->burst.width, s->burst.height));
    job->jpeg.out = tmp_malloc(HJ_BUFFER);
    if (!job->work || !job->jpeg.out)
        return "not enough memory for the JPEG";
    s->output = FIO_OpenFile(job->final, O_RDONLY);
    job->picture_file = s->output ? FIO_CreateFile(job->picture) : NULL;
    if (!job->picture_file)
        return "could not write the JPEG";
    job->picture_made = 1;
    job->jpeg.context = job;
    job->jpeg.write = photo_append_jpeg;
    const int made = hs_finish(s, merged, job->night, &job->look, job->work, &job->jpeg);
    const int ok = card_wait(&card_written) && made;
    FIO_CloseFile(job->picture_file);
    if (!ok || photo_stopped() || FIO_GetFileSize(job->picture, &length) != 0 || length < 65536)
        return photo_stopped() ? "JPEG cancelled" : "could not write the JPEG";
    night_written(job->picture, length);
    job->picture_made = 0;
    return NULL;
}

static void hdrplus_photo_task(void *context)
{
    struct photo_job *job = context;
    struct hs_session *s = &job->session;
    card_prepare();
    const char *problem = photo_merge(job), *unfinished = NULL;
    photo_close(job);
    if (!problem && job->method == METHOD_CAREFUL)
        unfinished = photo_finish(job);
    photo_release(job);
    if (s->output) FIO_CloseFile(s->output);
    if (job->picture_made) FIO_RemoveFile(job->picture);
    if (job->final_made) FIO_RemoveFile(job->final);
    if (!ml_shutdown_requested)
    {
        if (problem)
            NotifyBox(5000, "%s", problem);
        else if (job->later)
            NotifyBox(8000, "Night Sight: %d shots kept for the PC\n%s", job->count,
                      job->final + strlen(job->dir) + 1);
        else
        {
            const int quick = job->method == METHOD_QUICK;
            unsigned used = quick ? job->merged : 1;
            for (unsigned f = 0; !quick && f < job->count; f++) used += s->burst.frame[f].used;
            NotifyBox(8000, "HDR+: %d of %d shots merged\n%s%s%s", used, job->count,
                      job->final + strlen(job->dir) + 1, quick ? "" : unfinished ? "\n" : " and JPG",
                      unfinished ? unfinished : "");
        }
    }
    if (s->io) fio_free(s->io);
    if (s->io_next) fio_free(s->io_next);
    if (s->save) fio_free(s->save);
    if (s->save_next) fio_free(s->save_next);
    if (job->jpeg.out) free(job->jpeg.out);
    fio_free(job->source.data);
    fio_free(job->source.next);
    fio_free(job->header);
    free(job);
    card_finish();
    night_active = 0;
    hdrplus_running = 0;
}

/* The menu and USB can ask at the same time. */
int hdrplus_claim(void)
{
    const uint32_t old = cli();
    const int mine = !hdrplus_running && !hdrplus_closing;
    if (mine)
    {
        hdrplus_running = 1;
        hdrplus_cancelled = 0;
    }
    sei(old);
    return mine;
}

static int photo_start(int method, unsigned shots, int capture)
{
    if (photo_stopped() || lens_info.job_state || chip_lost || crew_lost)
        return 0;
    struct card_info *card = get_shooting_card();
    if (!card) return 0;
    const char *dir = get_dcim_dir(), *prefix = get_file_prefix();
    const int last = card->file_number;
    if (!dir || !prefix || strlen(prefix) != 4 || strlen(dir) > 45 ||
        last < (capture ? 1 : 2) || last > 9999 || !photo_prefix_valid(prefix))
        return 0;
    struct photo_job *job = malloc(sizeof(*job));
    if (!job)
        return 0;
    memset(job, 0, sizeof(*job));
    job->source.data = fio_malloc(CARD_PART);
    job->source.next = fio_malloc(CARD_PART);
    job->header = fio_malloc(HDRPLUS_DNG_DATA);
    job->session.files = &photo_files;
    job->last = last;
    job->method = method;
    job->most = shots;
    job->night = capture || brighten;
    if (capture)
    {
        job->card = card;
        job->later = hdrplus_later;
        job->tv = lens_info.raw_shutter;
        job->av = lens_info.raw_aperture;
        job->iso = lens_info.raw_iso;
    }
    snprintf(job->dir, sizeof(job->dir), "%s", dir);
    snprintf(job->prefix, sizeof(job->prefix), "%s", prefix);
    if (job->source.data && job->source.next && job->header)
    {
        /* Behind the other tasks, so that the menu and USB keep working. */
        if (task_create_optional("hdr_photo", 0x1e, 0x8000, hdrplus_photo_task, job))
            return 1;
    }
    if (job->source.data) fio_free(job->source.data);
    if (job->source.next) fio_free(job->source.next);
    if (job->header) fio_free(job->header);
    free(job);
    return 0;
}

/* For the menu and for other modules, such as mcpusb. on = 1: merge the last
 * burst, returns 1 if started. on = 0: cancel, returns 1 if one was running.
 * on = 2: shoot Night Sight as set in the menu, returns 1 if started. */
int hdrplus_run(int on)
{
    if (!on)
    {
        hdrplus_cancelled = 1;
        return hdrplus_running;
    }
    if (on == 2)
        return is_camera("5D4", "1.3.3") && !(hdrplus_shutter == SHUTTER_MECHANICAL ? night_begin(1) : electronic_begin());
    const int method = hdrplus_method;
    const int shots = hdrplus_shots;
    if (!is_camera("5D4", "1.3.3") || method < METHOD_QUICK || method > METHOD_CAREFUL ||
        shots < 2 || shots > HQ_SHOTS || (lv && method == METHOD_QUICK) || !hdrplus_claim())
        return 0;
    if (photo_start(method, method == METHOD_CAREFUL && shots > HB_MAX_FRAMES ? HB_MAX_FRAMES : shots, 0))
        return 1;
    hdrplus_running = 0;
    return 0;
}

static MENU_SELECT_FUNC(hdrplus_photo_start)
{
    if (hdrplus_running)
        hdrplus_run(0);
    else if (!hdrplus_run(1))
        NotifyBox(3000, "HDR+: not now. Leave Live View and wait\nuntil the last photo is saved.");
}

static MENU_UPDATE_FUNC(hdrplus_photo_start_display)
{
    if (hdrplus_running)
        MENU_SET_NAME("Cancel merge");
}


static MENU_UPDATE_FUNC(hdrplus_shots_display)
{
    /* Careful limits merges of existing photos, never the requested series. */
    const unsigned shots = hdrplus_shots;
    if (shots != photo_most())
    {
        MENU_SET_VALUE("%d (Careful merges %d)", shots, photo_most());
        return;
    }
    const unsigned s = photo_expected();
    if (s < 100)
        MENU_SET_VALUE("%d, about %d s", shots, s);
    else
        MENU_SET_VALUE("%d, about %d min", shots, (s + 30) / 60);
}

static MENU_UPDATE_FUNC(night_display)
{
    if (hdrplus_shutter == SHUTTER_MECHANICAL) return;
    const char *why = electronic_blocked();
    if (why) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "To shoot: %s.", why);
}

static MENU_UPDATE_FUNC(night_later_display)
{
    if (hdrplus_shutter == SHUTTER_MECHANICAL) return;
    MENU_SET_VALUE("Merge later on PC");
    MENU_SET_WARNING(MENU_WARN_INFO, "The electronic shutter always leaves the merge to the PC.");
}

static struct menu_entry hdrplus_photo_menu[] = {
    {
        .name = "HDR+ / Night Sight",
        .select = menu_open_submenu,
        .help = "Merge the last handheld burst to one clean RAW photo.",
        .help2 = "Hold the shutter in continuous drive, RAW, manual exposure.",
        .children = (struct menu_entry[]) {
            { .name = "Merge last burst", .select = hdrplus_photo_start,
              .update = hdrplus_photo_start_display, .depends_on = DEP_PHOTO_MODE, .icon_type = IT_ACTION,
              .help = "Creates HDR_number.DNG. Your original photos are kept.",
              .help2 = "Keep the camera on. Select again to cancel." },
            { .name = "Shoot Night Sight", .select = night_help, .select_Q = night_start,
              .update = night_display, .icon_type = IT_ACTION,
              .help = "Q: start on a steady support. Hold half-press to stop.",
              .help2 = "Electronic: turn Movie Servo AF off. Use MF or focus first." },
            { .name = "Shutter", .priv = &hdrplus_shutter, .max = 1,
              .choices = CHOICES("Electronic", "Mechanical"),
              .help = "Electronic: movie mode, 4K 25p, Live View, fixed ISO.\n"
                      "Mechanical: uses the camera shutter for every shot.",
              .help2 = "Electronic: set shutter time by hand. Photo quality RAW.\n"
                       "Mechanical: M, fixed ISO, Single, MF, RAW, Live View off." },
            { .name = "After shooting", .priv = &hdrplus_later, .update = night_later_display, .max = 1,
              .choices = CHOICES("Merge in camera", "Merge later on PC"),
              .help = "Mechanical: merge in camera or keep CR2s for the PC.",
              .help2 = "Electronic: merge the MLV on the PC." },
            { .name = "Shots", .priv = &hdrplus_shots, .min = 2, .max = HQ_SHOTS,
              .update = hdrplus_shots_display,
              .help = "Night Sight takes 2 to 100 shots. Time is for merging.",
              .help2 = "Electronic needs about 55 MB per shot." },
            { .name = "Method", .priv = &hdrplus_method, .max = 1, .choices = CHOICES("Quick", "Careful"),
              .help = "Quick: seconds a shot, saves a full size DNG.",
              .help2 = "Careful: a little cleaner, saves a DNG and a JPG, up to 16 shots." },
            { .name = "Brighten dark scenes", .priv = &brighten, .max = 1,
              .help = "Night Sight look: dark photos open brighter, by up to 5 stops.",
              .help2 = "In the DNG this is only a tag, the data is not changed." },
            { .name = "First CR2 number", .priv = &hdrplus_first_number, .min = 1, .max = 9998,
              .help = "For Merge pair only. Use two consecutive CR2s in the current folder." },
            { .name = "Merge pair", .select = hdrplus_pair_start, .icon_type = IT_ACTION,
              .help = "Merge the numbered pair at fixed exposure without auto-selection." },
            MENU_EOL
        },
    },
};


/* 5D4 only: this file is built for its processor. */
void hdrplus_photo_add_menu(void)
{
    menu_add("Shoot", hdrplus_photo_menu, COUNT(hdrplus_photo_menu));
}

void hdrplus_photo_stop(void)
{
    hdrplus_closing = 1;
    hdrplus_cancelled = 1;
    /* An electronic series puts Canon's Live View back first. */
    for (unsigned i = 0; hdrplus_running && i < (electronic_active ? 600 : 100); i++)
        msleep(20);
}
