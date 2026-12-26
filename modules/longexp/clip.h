/* Card transfers go through a small uncached buffer (lx_io), the rest uses cached memory. */
/* Read the lossless 1080p clips of the 5D4 recorder, split files included. Needs FIO_* and lx_stop(). */
#ifndef LONGEXP_CLIP_H
#define LONGEXP_CLIP_H
#include "fast.h"
#include "looks.h"
#include "dng.h"

enum { LX_JPEG = 0x501000, LX_IO = 256 * 1024 };
static uint8_t *lx_io;
static int lx_get(FILE *f, void *out, unsigned n)
{
    for (unsigned at = 0, k; at < n; at += k)
    {
        k = n - at < LX_IO ? n - at : LX_IO;
        if (FIO_ReadFile(f, lx_io, k) != (int)k) return 0;
        memcpy((uint8_t *)out + at, lx_io, k);
    }
    return 1;
}
static int lx_put(FILE *f, const void *in, unsigned n)
{
    for (unsigned at = 0, k; at < n; at += k)
    {
        k = n - at < LX_IO ? n - at : LX_IO;
        memcpy(lx_io, (const uint8_t *)in + at, k);
        if (FIO_WriteFile(f, lx_io, k) != (int)k) return 0;
    }
    return 1;
}
struct lx_job
{
    const char *path, *out;
    int mode;
    unsigned start_ms, length_ms;       /* length 0: whole clip */
    unsigned dir, slit, at;             /* sweep and slit: direction, slit width, slit position in % */
    unsigned stops, horizon, soft;      /* graduated filter */
    unsigned total;                     /* frames in the chosen part */
    struct lx_merge m;
    struct lx_photo photo;
    unsigned missing, first, last, chunks, shutter_us;
    uint64_t begin, end;
    const char *error;
};
static inline uint32_t lx_word(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static int lx_line(void *ctx, unsigned y, const uint16_t *row, unsigned w, unsigned bits)
{
    struct lx_merge *m = ctx;
    /* 12 and 10-bit clips keep a 14-bit JPEG header around smaller values. */
    unsigned all = 0;
    for (unsigned x = 0; x < w; x++) all |= row[x];
    if (bits < m->bits || all >> m->bits || (!(y % 64) && lx_stop())) return 0;
    if (m->mode <= LX_GRAD || m->mode == LX_DOUBLE) return lx_row(m, y, row);
    lx_place(m, y, row);
    return 1;
}

static int lx_header(struct lx_job *j, const uint8_t *b, unsigned bits)
{
    /* b: RAWI block, raw_info starts at 20 */
    const unsigned w = lx_word(b + 32), h = lx_word(b + 28), cfa = lx_word(b + 96), shift = 16 - bits;
    if (lx_word(b + 16) != (w | h << 16) || w < 64 || w > LX_MAXW || h < 2 || h > 1265 ||
        (cfa != 0x02010100 && cfa != 0x01000201 && cfa != 0x00010102)) return 0;
    /* Early builds tagged GBRG data as 0x02010100. */
    j->photo = (struct lx_photo){ .w = w, .h = h, .black = lx_word(b + 48) << shift, .white = lx_word(b + 52) << shift,
                                  .cfa = cfa == 0x00010102 ? cfa : 0x01000201 };
    memcpy(j->photo.matrix, b + 104, sizeof(j->photo.matrix));
    return j->photo.black < j->photo.white && j->photo.white < 65536;
}

/* The median keeps several whole frames. Use fewer when memory is short. */
static int lx_room(struct lx_job *j, unsigned bits, void *(*take)(unsigned), void (*drop)(void *))
{
    struct lx_plan plan;
    if (!lx_plan(&plan, j->mode, j->total, j->photo.w, j->photo.h, j->dir, j->slit, j->at))
    {
        j->error = "Clip part is too short";
        return 0;
    }
    for (;; plan.picks -= 2)
    {
        if (lx_alloc(&j->m, j->mode, j->photo.w, j->photo.h, bits, &plan, take, drop)) { j->m.black = j->photo.black >> (16 - bits); return 1; }
        if (plan.picks <= 5) break;
    }
    j->error = "Not enough memory";
    return 0;
}

/* One pass over the clip. Counting reads only the block headers.
 * Frames are read in file order. Damage stops the job: no partial picture is written. */
static int lx_pass(struct lx_job *j, int counting, void *(*take)(unsigned), void (*drop)(void *))
{
    struct play_jpeg *jpeg = counting ? NULL : take(sizeof(*jpeg));
    uint8_t *data = counting ? NULL : take(LX_JPEG), h[52], b[180], v[32];
    char name[64];
    FILE *f = NULL;
    uint32_t guid[2] = {0, 0};
    int ok = 0, done = 0;
    unsigned bits = 0;
    const unsigned len = strlen(j->path);
    j->chunks = 1;
    j->missing = 0;
    if (!counting && (!jpeg || !data)) { j->error = "Not enough memory"; goto out; }
    if (len < 5 || len >= sizeof(name)) { j->error = "Bad clip name"; goto out; }
    for (unsigned c = 0; c < j->chunks && !done; c++)
    {
        uint32_t size = 0, at = 52;
        memcpy(name, j->path, len + 1);
        if (c) { name[len - 2] = '0' + (c - 1) / 10; name[len - 1] = '0' + (c - 1) % 10; }
        j->error = "Clip part is missing";
        if (FIO_GetFileSize(name, &size) || !(f = FIO_OpenFile(name, O_RDONLY))) { f = NULL; goto out; }
        j->error = "Not a finished lossless 1080p clip";
        if (!lx_get(f, h, 52) || memcmp(h, "MLVI", 4) || lx_word(h + 4) != 52 ||
            (h[32] | h[33] << 8) != 33 || (h[24] | h[25] << 8) != (int)c) goto out;
        const unsigned count = h[26] | h[27] << 8;
        if (!c) { memcpy(guid, h + 16, 8); j->chunks = count; if (!count || count > 100) goto out; }
        else if (memcmp(guid, h + 16, 8) || count != j->chunks) goto out;
        unsigned left = lx_word(h + 36);
        while (left && !done)
        {
            if (lx_stop()) { j->error = "Cancelled"; goto out; }
            j->error = "Clip is damaged";
            if (at > size || size - at < 32 || FIO_SeekSkipFile(f, at, SEEK_SET) != (int64_t)at ||
                !lx_get(f, v, 32)) goto out;
            const unsigned block = lx_word(v + 4);
            if (block < 16 || block > size - at) goto out;
            if (!memcmp(v, "RAWI", 4) && !c)
            {
                if (block != 180 || FIO_SeekSkipFile(f, at, SEEK_SET) != (int64_t)at || !lx_get(f, b, 180)) goto out;
                const unsigned white = lx_word(b + 52);
                bits = white == 16383 ? 14 : white == 4095 ? 12 : white == 1023 ? 10 : 0;
                if (!bits || !lx_header(j, b, bits)) goto out;
                if (!counting && !lx_room(j, bits, take, drop)) goto out;
            }
            else if (!memcmp(v, "EXPO", 4) && !c && block == 40)
            {
                if (!lx_get(f, b, 8)) goto out;
                j->photo.iso = lx_word(v + 20); j->shutter_us = lx_word(b);
            }
            else if (!memcmp(v, "VIDF", 4))
            {
                const unsigned space = lx_word(v + 28);
                const uint64_t stamp = lx_word(v + 8) | (uint64_t)lx_word(v + 12) << 32;
                const unsigned number = lx_word(v + 16);
                left--;
                if (!bits || space >= block - 32) goto out;
                if (stamp < (uint64_t)j->start_ms * 1000) { at += block; continue; }
                if (j->m.frames && (number <= j->last || stamp <= j->end)) goto out;
                if (j->m.frames && j->length_ms && stamp - j->begin >= (uint64_t)j->length_ms * 1000) { done = 1; break; }
                const unsigned bytes = block - 32 - space;
                if (bytes > LX_JPEG || j->m.frames >= LX_MAXFRAMES) goto out;
                if (!counting && lx_wants(&j->m, j->m.frames) && (FIO_SeekSkipFile(f, at + 32 + space, SEEK_SET) != (int64_t)(at + 32 + space) ||
                    !lx_get(f, data, bytes) ||
                    !fast_decode(jpeg, data, bytes, j->photo.w, j->photo.h, lx_line, &j->m)))
                {
                    if (lx_stop()) j->error = "Cancelled";
                    goto out;
                }
                if (!counting) lx_frame_done(&j->m);
                if (!j->m.frames) { j->first = number; j->begin = stamp; }
                else j->missing += number - j->last - 1;
                j->last = number; j->end = stamp; j->m.frames++;
            }
            at += block;
        }
        FIO_CloseFile(f); f = NULL;
    }
    j->error = j->m.frames < 2 ? "Fewer than 2 frames there" : NULL;
    ok = !j->error;
out:
    if (f) FIO_CloseFile(f);
    if (data) drop(data);
    if (jpeg) drop(jpeg);
    return ok;
}

static int lx_read(struct lx_job *j, void *(*take)(unsigned), void (*drop)(void *))
{
    if (!lx_pass(j, 1, take, drop)) return 0;
    j->total = j->m.frames; j->m.frames = 0;
    if (!lx_pass(j, 0, take, drop)) return 0;
    if (j->mode == LX_FLASH && !j->m.tile.found) { j->error = "No flash found"; return 0; }
    return 1;
}

/* other: the earlier clip of a double exposure, already read. NULL for all other looks. */
static int lx_write(struct lx_job *j, const struct lx_job *other, int blend, void *(*take)(unsigned), void (*drop)(void *))
{
    const int picked = j->mode > LX_GRAD && j->mode != LX_DOUBLE;
    if ((j->mode == LX_DOUBLE) != !!other) return 0;
    if (other && (other->photo.w != j->photo.w || other->photo.h != j->photo.h || other->photo.black != j->photo.black ||
                  other->photo.cfa != j->photo.cfa)) { j->error = "The two clips do not match"; return 0; }
    if (picked) { j->photo.w = j->m.plan.w; j->photo.h = j->m.plan.h; }
    const unsigned w = j->photo.w, h = j->photo.h, rows = 32;
    struct lx_grad grad = { .stops = j->stops, .horizon = j->horizon, .soft = j->soft, .black = j->photo.black, .white = j->photo.white,
                            .green = j->photo.cfa == 0x01000201 };
    uint8_t *head = take(LX_DNG);
    uint16_t *out = take(w * rows * 2), *second = other ? take(w * 4) : NULL;
    uint32_t size = 0;
    FILE *f = NULL;
    int ok = 0;
    j->error = "Not enough memory";
    if (!head || !out || (other && !second)) goto out;
    j->error = "Card write failed";
    if (!(f = FIO_CreateFile(j->out))) goto out;
    if (j->mode == LX_TRAILS) lx_noise(&j->m);
    /* Light gathered: time from the first to the last frame, plus one frame. */
    j->photo.exposure_us = picked ? j->shutter_us : (uint32_t)(j->end - j->begin) + 40000;
    j->photo.lift = j->mode == LX_GRAD ? j->stops : 0;
    lx_neutral(&j->photo, grad.neutral);
    for (unsigned i = 0, top = grad.neutral[0] > grad.neutral[1] ? grad.neutral[0] : grad.neutral[1], all = top > grad.neutral[2] ? top : grad.neutral[2]; i < 3; i++)
        grad.neutral[i] = (uint64_t)grad.neutral[i] * 65536 / all;
    lx_dng(head, &j->photo);
    ok = lx_put(f, head, LX_DNG);
    for (unsigned y = 0; ok && y < h; y += rows)
    {
        const unsigned n = h - y < rows ? h - y : rows;
        for (unsigned r = 0; r < n; r += 2)
        {
            uint16_t *a = out + r * w, *b = a + w;
            if (!picked) lx_pair(&j->m, y + r, a, b);
            else { lx_placed_row(&j->m, y + r, a); if (r + 1 < n) lx_placed_row(&j->m, y + r + 1, b); }
            if (other)
            {
                const int more = r + 1 < n;
                lx_pair(&other->m, y + r, second, second + w);
                lx_blend(blend, j->photo.black, w, (uint16_t *[2]){ a, more ? b : NULL }, (uint16_t *[2]){ second, more ? second + w : NULL });
            }
            if (j->mode == LX_GRAD) lx_grade(&grad, y + r, w, h, a, r + 1 < n ? b : NULL);
        }
        if (lx_stop()) { j->error = "Cancelled"; ok = 0; break; }
        ok = lx_put(f, out, n * w * 2);
    }
    FIO_CloseFile(f);
    ok = ok && !FIO_GetFileSize(j->out, &size) && size == LX_DNG + w * h * 2;
    if (!ok) FIO_RemoveFile(j->out);
    else j->error = NULL;
out:
    if (second) drop(second);
    if (out) drop(out);
    if (head) drop(head);
    return ok;
}
#endif
