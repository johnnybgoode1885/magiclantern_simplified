#ifndef CLIP_INFO_H
#define CLIP_INFO_H
/* Shooting data, slate and markers for the 5D4 RAW clips.
 *
 * The data blocks sit after the format headers with a fixed total size, so
 * closing a clip rewrites them in place and frame offsets do not move.
 * Markers stay in RAM and go in once, after the last frame. Nothing here
 * touches the card while frames are being written. */
struct __attribute__((packed)) clip_data {
    mlv_rtci_hdr_t rtci;
    mlv_expo_hdr_t expo;
    mlv_lens_hdr_t lens;
    mlv_wbal_hdr_t wbal;
    mlv_info_hdr_t info;
    char slate[112];
};
_Static_assert(sizeof(struct clip_data) == 352, "clip data size");
static struct clip_data clip_data;

#include "clip_time.h"

enum { MARKS_MAX = 64 };
static uint64_t mark_us[MARKS_MAX];
static volatile unsigned mark_count;
static unsigned mark_lost;

/* The last finished clip, so that it can be flagged as a good take. */
static struct {
    char name[64];
    uint32_t slate_at;
    uint64_t guid;
    int scene, shot, take, good;
} slate_last;

static void slate_text(char *text, unsigned size, int scene, int shot, int take, int good)
{
    memset(text, 0, size);
    snprintf(text, size, "Scene %d, shot %d, take %d%s", scene, shot, take, good ? ", good" : "");
}

/* Settings as they are now. The clock stays at the start of the clip. */
static void clip_info_settings(void)
{
    struct clip_data *d = &clip_data;
    memset(&d->expo, 0, sizeof(d->expo));
    memset(&d->lens, 0, sizeof(d->lens));
    memset(&d->wbal, 0, sizeof(d->wbal));
    mlv_fill_expo(&d->expo, 0);
    if (get_current_shutter_reciprocal_x1000() <= 0)
        d->expo.shutterValue = 0;
    mlv_fill_lens(&d->lens, 0);
    d->lens.lensName[sizeof(d->lens.lensName) - 1] = 0;
    mlv_fill_wbal(&d->wbal, 0);
    /* Readers divide by custom gains. Without them, say nothing. */
    if (d->wbal.wb_mode == WB_CUSTOM &&
        (!d->wbal.wbgain_r || !d->wbal.wbgain_g || !d->wbal.wbgain_b))
    {
        memset(&d->wbal, 0, sizeof(d->wbal));
        set_type(&d->wbal, "NULL");
        d->wbal.blockSize = sizeof(d->wbal);
    }
    /* All of it describes the first frame. */
    d->expo.timestamp = d->lens.timestamp = d->wbal.timestamp = 0;
}

static void clip_info_begin(void)
{
    struct clip_data *d = &clip_data;
    memset(d, 0, sizeof(*d));
    mlv_fill_rtci(&d->rtci, 0);
    d->rtci.timestamp = 0;
    clip_info_settings();
    set_type(&d->info, "INFO");
    d->info.blockSize = sizeof(d->info) + sizeof(d->slate);
    slate_text(d->slate, sizeof(d->slate), raw_5d4_scene, raw_5d4_shot, raw_5d4_take, 0);
    mark_count = mark_lost = 0;
    clip_time.valid = 0;
}

/* GUI task. The writer reads the times only after recording ends. */
static void clip_mark(uint64_t us)
{
    unsigned n = mark_count;
    if (n < MARKS_MAX)
    {
        mark_us[n] = us;
        __asm__ volatile ("" ::: "memory");
        mark_count = n + 1;
    }
    else mark_lost++;
}

/* " M3" on the REC line, nothing without markers. */
static const char *clip_marks_osd(void)
{
    static char text[8];
    if (!mark_count) return "";
    snprintf(text, sizeof(text), " M%d", mark_count);
    return text;
}

/* MARK blocks for every marker, in clip time. Returns the bytes used. */
static unsigned clip_mark_blocks(mlv_mark_hdr_t blocks[MARKS_MAX])
{
    const unsigned n = mark_count;
    /* The full clock at the first frame. The last frame is only moments old. */
    const uint64_t now = get_us_clock();
    const int64_t start = (int64_t)(now - (uint32_t)((uint32_t)now - clip_time.last)) - clip_time.us;
    memset(blocks, 0, n * sizeof(blocks[0]));
    for (unsigned i = 0; i < n; i++)
    {
        const int64_t offset = (int64_t)mark_us[i] - start;
        set_type(&blocks[i], "MARK");
        blocks[i].blockSize = sizeof(blocks[i]);
        blocks[i].timestamp = offset > 0 ? (uint64_t)offset : 0;
        blocks[i].type = i + 1;
    }
    return n * sizeof(blocks[0]);
}

static void clip_info_done(const char *name, unsigned saved, uint32_t header_blocks)
{
    if (!saved)
        return;
    snprintf(slate_last.name, sizeof(slate_last.name), "%s", name);
    slate_last.guid = session_guid;
    slate_last.slate_at = header_blocks - sizeof(clip_data.info) - sizeof(clip_data.slate);
    slate_last.scene = raw_5d4_scene;
    slate_last.shot = raw_5d4_shot;
    slate_last.take = raw_5d4_take;
    slate_last.good = 0;
    if (raw_5d4_take < 999) raw_5d4_take++;
}

/* Rewrite the slate of the last clip. Checks that it is still there. */
static int slate_set_good(int good)
{
    mlv_info_hdr_t info;
    char text[sizeof(clip_data.slate)], old[sizeof(clip_data.slate)];
    slate_text(old, sizeof(old), slate_last.scene, slate_last.shot, slate_last.take, slate_last.good);
    if (!slate_last.name[0])
        return 0;
    FILE *file = FIO_OpenFile(slate_last.name, O_RDWR);
    if (!file)
        return 0;
    const int64_t at = slate_last.slate_at;
    /* A different card can contain the same file name and scene numbers. */
    mlv_file_hdr_t first;
    int ok = FIO_ReadFile(file, &first, sizeof(first)) == (int)sizeof(first) &&
             !memcmp(first.fileMagic, "MLVI", 4) && first.fileNum == 0 &&
             first.fileGuid == slate_last.guid &&
             FIO_SeekSkipFile(file, at, SEEK_SET) == at &&
             FIO_ReadFile(file, &info, sizeof(info)) == (int)sizeof(info) &&
             !memcmp(info.blockType, "INFO", 4) &&
             info.blockSize == sizeof(info) + sizeof(text) &&
             FIO_ReadFile(file, text, sizeof(text)) == (int)sizeof(text) &&
             !memcmp(text, old, sizeof(text));
    if (ok)
    {
        slate_text(text, sizeof(text), slate_last.scene, slate_last.shot, slate_last.take, good);
        ok = FIO_SeekSkipFile(file, at + sizeof(info), SEEK_SET) == (int64_t)(at + sizeof(info)) &&
             FIO_WriteFile(file, text, sizeof(text)) == (int)sizeof(text);
    }
    FIO_CloseFile(file);
    if (ok) slate_last.good = good;
    return ok;
}
#endif
