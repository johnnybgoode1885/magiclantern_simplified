/* The quick merge on the camera. Included by hdrplus_burst_5d4.c.
 *
 * Three of Canon's RAW photo buffers hold the CR2 data that comes from the
 * card and two shots that Canon's decoder makes of it: while one is added, the
 * next is read and decoded. The sum is in the photo memory. If that is too
 * full, the sum takes the place of the second shot. The result goes out while
 * the last shot is added.
 *
 * With enough photo memory four shots are there as well, a halfword a sample,
 * which saves the unpacking (hdrplus_room.h): two are added in one pass while
 * the next two are decoded, and each is read while the last one is decoded. */
#include "hdrplus_room.h"

enum
{
    QUICK_BLOCKS = 3,
    QUICK_PITCH = CHIP_ROW * 14 / 8,        /* bytes a row of a decoded shot */
    QUICK_TWO = 2 * HQ_PIECE,       /* rows of the sum in one allocation */
    QUICK_BLOCK_ROWS = 7 * HQ_PIECE,        /* and in one of Canon's buffers */
};

struct quick
{
    struct hq_job q;
    struct photo_job *job;
    int loader;                     /* the card task reads and decodes. Else the merge does */
    volatile int placed, over;      /* the shots have their places; no more of them */
    volatile unsigned ready, freed; /* shots decoded, and those whose places are free again */
    unsigned next;                  /* to add, as in hq_order */
    uint8_t *input[2], *shot[ROOM_SHOTS];       /* q.places of them. The same input twice without room for two */
    uint8_t *more, *sum[4];         /* allocated */
    struct room room;               /* with the shots, if there was enough */
    struct card_move fetch;
    struct hq_crew crew;
    struct hq_out out;
    unsigned sent;                  /* blocks of the result given to the card */
};

#include "hdrplus_loader.h"

static int quick_write(void *context, const uint16_t *rows, unsigned bytes)
{
    crew_cache_out();
    return photo_append(((struct quick *)context)->job->session.output, UNCACHEABLE(rows), bytes);
}

/* The result with two cores: this one gives the blocks to the card in order. */
static void quick_full(void *context, unsigned block, unsigned me)
{
    if (me) crew_cache_out();
    crew_sync();
    crew->full[block] = 1;
    crew_sync();
}

static void quick_send(struct quick *k, int wait)
{
    struct hq_job *const q = &k->q;
    const unsigned blocks = hq_blocks(&q->s);
    while (k->sent < blocks && crew->full[k->sent] && (wait || !card_written.running || card_written.over))
    {
        /* All that is ready and in one piece, as this one looks here only
         * between its own blocks */
        const unsigned y = hq_block_begin(&q->s, k->sent);
        unsigned end;
        do end = hq_block_end(&q->s, k->sent++);
        while (k->sent < blocks && crew->full[k->sent] && end % HQ_PIECE);
        if (!q->failed && q->write(q->context, hq_line(&q->s.sum, y), (end - y) * q->s.width * 2)) q->written += end - y;
        else q->failed = 1;
    }
}

static void quick_idle(void *context) { quick_send(context, 0); }

static void quick_crew(void *context, hq_part_fn *part, const void *work, unsigned bytes, unsigned blocks)
{
    struct quick *const k = context;
    crew_run(part, work, bytes, blocks, quick_idle, k);
    if (crew_lost) k->q.failed = 1;
    else quick_send(k, 1);
}


static void *quick_lines(uint8_t *p) { return (void *)(((uintptr_t)p + 31) & ~31u); }

static void quick_free_sum(struct quick *k)
{
    for (unsigned i = 0; i < COUNT(k->sum); i++)
    {
        if (k->sum[i]) free(k->sum[i]);
        k->sum[i] = NULL;
    }
}

/* That many shots and the sum in the photo memory */
static int quick_room(struct quick *k, unsigned shots)
{
    struct hq_job *const q = &k->q;
    const unsigned w = q->photo.width, h = q->photo.height, rows = HQ_ROWS * w * 2;
    if (!room_take(&k->room, shots)) return 0;
    q->places = shots;
    for (unsigned i = 0; i < shots; i++) k->shot[i] = room_shot(&k->room, i);
    for (unsigned y = 0, i = 0; y < h; y += HQ_PIECE, i++)
    {
        q->s.sum.piece[i] = room_piece(&k->room, (h - y < HQ_PIECE ? h - y : HQ_PIECE) * w * 2);
        if (!q->s.sum.piece[i]) return 0;
    }
    q->work = room_piece(&k->room, hq_work_bytes(w, h));
    q->rows[0] = room_piece(&k->room, 2 * rows);
    if (!q->work || !q->rows[0]) return 0;
    q->rows[1] = q->rows[0] + rows / 2;
    q->s.sum.pitch = w;
    q->shot = (struct hq_pack){ (uint32_t *)k->shot[0], k->room.pitch / 2, q->photo.x, q->photo.y, 1 };
    return 1;
}

static int quick_wide(struct quick *k)
{
    for (unsigned i = 0; i < k->job->count; i++)
        if (k->job->strip[i].bytes > SRM_BYTES) return 0;
    if (srm_take(2) < 1 || srm_block[0][1] != SRM_BYTES) return 0;
    k->input[0] = k->input[1] = CACHEABLE(srm_block[0][0]);
    if (srm_count > 1 && srm_block[1][1] == SRM_BYTES) k->input[1] = CACHEABLE(srm_block[1][0]);
    crew_cache_out();
    k->loader = quick_begin(k);
    if (k->job->count > 2 && quick_room(k, ROOM_SHOTS)) return 1;
    room_give(&k->room);
    return quick_room(k, 2);
}

/* Everything has its place. Cells of the sum begin at cache lines. */
static int quick_places(struct quick *k)
{
    if (quick_wide(k)) return 1;
    quick_close(k);
    k->loader = k->ready = 0;
    k->fetch.ok = 1;
    room_give(&k->room);
    srm_give();
    struct hq_job *q = &k->q;
    const unsigned w = q->photo.width, h = q->photo.height;
    const unsigned two = QUICK_TWO * w * 2, rows = HQ_ROWS * w * 2, end = (h - 4 * QUICK_TWO) * w * 2;
    uint8_t *block[QUICK_BLOCKS];
    if (srm_take(QUICK_BLOCKS) < QUICK_BLOCKS) return 0;
    for (unsigned i = 0; i < QUICK_BLOCKS; i++)
    {
        if (srm_block[i][1] != SRM_BYTES) return 0;
        block[i] = CACHEABLE(srm_block[i][0]);
    }
    for (unsigned i = 0; i < k->job->count; i++)
        if (k->job->strip[i].bytes > SRM_BYTES) return 0;
    k->more = tmp_malloc(end + hq_work_bytes(w, h) + 32);
    if (!k->more) return 0;
    uint8_t *const more = quick_lines(k->more);
    k->input[0] = k->input[1] = block[0];
    q->places = 2;
    k->shot[0] = block[1];
    k->shot[1] = block[2];
    for (unsigned i = 0; i < 4 && (k->sum[i] = tmp_malloc(two + 32)); i++)
    {
        q->s.sum.piece[2 * i] = quick_lines(k->sum[i]);
        q->s.sum.piece[2 * i + 1] = q->s.sum.piece[2 * i] + HQ_PIECE * w;
    }
    if (!k->sum[3])
    {
        quick_free_sum(k);
        q->places = 1;
        for (unsigned i = 0; i < 7; i++)
            q->s.sum.piece[i] = (uint16_t *)quick_lines(block[2]) + i * HQ_PIECE * w;
        if (QUICK_BLOCK_ROWS * w * 2 + 32 > SRM_BYTES || !(k->sum[0] = tmp_malloc(HQ_PIECE * w * 2 + 32))) return 0;
        q->s.sum.piece[7] = quick_lines(k->sum[0]);
    }
    q->s.sum.piece[8] = (uint16_t *)more;
    q->s.sum.pitch = w;
    q->shot = (struct hq_pack){ (uint32_t *)k->shot[0], QUICK_PITCH / 4, CHIP_X + q->photo.x, CHIP_Y + q->photo.y, 0 };
    q->rows[0] = (uint16_t *)quick_lines(k->input[0]);
    q->rows[1] = q->rows[0] + rows / 2;
    q->work = more + end;
    return 1;
}

static const char *quick_run(struct quick *k)
{
    struct photo_job *job = k->job;
    struct hs_session *s = &job->session;
    struct hq_job *q = &k->q;
    uint32_t length;
    /* The sharpest of the first three, as in HDR+. More detail takes more bytes. */
    for (unsigned f = 1; f < job->count && f < 3; f++)
        if (job->strip[job->count - 1 - f].bytes > job->strip[job->count - 1 - q->reference].bytes)
            q->reference = f;
    if (!photo_open(job, job->last - job->count + 1 + q->reference) || !cr2_photo_info(&job->image, &q->photo))
        return "HDR+: could not read a shot";
    photo_close(job);
    if (job->image.width + 2 * CHIP_X != CHIP_ROW || q->photo.width != 6720 || q->photo.height != 4480)
        return "HDR+: only for full size RAW photos";
    if (!chip_free()) return "HDR+: the camera is busy, try again";
    if (!quick_places(k))
        return "HDR+: the camera is busy, try again";
    /* Its messages need memory that nobody uses yet. */
    if (crew_start(k->room.pitch ? k->shot[1] : k->input[0]))
    {
        k->crew = (struct hq_crew){ quick_crew, k };
        k->out = (struct hq_out){ quick_full, k };
        q->s.crew = &k->crew;
        q->out = &k->out;
    }
    else if (crew_lost)
        return "HDR+: second CPU stuck, restart the camera";
    crew_cache_out();
    k->placed = 1;
    if (!k->loader) k->loader = quick_begin(k);
    if (photo_stopped()) return "HDR+: cancelled";
    if (is_file(job->final)) return "HDR+: this burst is already merged";
    s->output = FIO_CreateFile(job->final);
    if (!s->output)
        return "HDR+: could not write to the card";
    job->final_made = 1;
    /* The header goes in last. Until then the file is not a DNG. */
    static uint8_t header[HDRPLUS_DNG_DATA];
    memset(job->header, 0, HDRPLUS_DNG_DATA);
    if (!photo_append(s->output, job->header, HDRPLUS_DNG_DATA))
        return "HDR+: save failed";
    if (!(job->merged = hq_merge(q)))
        return photo_stopped() ? "HDR+: cancelled" : "HDR+: a shot is damaged or differs";
    if (job->merged < 2)
        return "HDR+: the shots do not match";
    if (!hq_finish(q, NULL, header, NULL) ||
        !card_wait(&card_written))
        return photo_stopped() ? "HDR+: cancelled" : "HDR+: save failed";
    memcpy(job->header, header, sizeof(header));
    if (FIO_SeekSkipFile(s->output, 0, SEEK_SET) != 0 ||
        FIO_WriteFile(s->output, job->header, HDRPLUS_DNG_DATA) != HDRPLUS_DNG_DATA)
        return "HDR+: save failed";
    FIO_CloseFile(s->output);
    s->output = NULL;
    if (FIO_GetFileSize(job->final, &length) != 0 ||
        length != HDRPLUS_DNG_DATA + q->photo.width * q->photo.height * 2)
        return "HDR+: save failed";
    night_written(job->final, length);
    job->final_made = 0;
    return NULL;
}


static const char *quick_merge(struct photo_job *job)
{
    uint64_t space;
    if (!night_space(job->final, &space) || space < 2 * (63u << 20))
        return "HDR+: not enough card space";
    struct quick *k = malloc(sizeof(*k));
    if (!k) return "HDR+: not enough memory";
    memset(k, 0, sizeof(*k));
    k->job = job;
    k->q.count = job->count;
    k->q.night = job->night;
    k->q.early = 1;
    k->fetch.ok = 1;
    k->fetch.done = card_ahead.done;
    k->q.context = k;
    k->q.decode = quick_decode;
    k->q.write = quick_write;
    const char *problem = quick_run(k);
    /* Nobody may use the blocks any more, nor write back to them later. */
    quick_close(k);
    card_wait(&card_written);
    crew_stop();
    crew_cache_out();
    if (chip_lost) problem = "HDR+: decoder stuck, restart the camera";
    else if (crew_lost) problem = "HDR+: second CPU stuck, restart the camera";
    else
    {
        room_give(&k->room);
        srm_give();
        quick_free_sum(k);
        if (k->more) free(k->more);
    }
    if (!crew_lost) free(k);
    return problem;
}
