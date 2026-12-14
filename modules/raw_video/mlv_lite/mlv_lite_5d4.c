/* 5D Mark IV 4K RAW recorder for mlv_lite ("RAW video" on the 5D4).
 *
 * Captures Canon's own 4K/25 Bayer frames (4104 x 2166, packed 12-bit,
 * GBRG) while Canon records its 4K movie. The core redirects each Canon
 * frame write and the matching read to an ML-owned buffer (EDMAC channel
 * 22 writer, channel 41 reader), so no frame is copied from a buffer Canon
 * can reuse. See 5D4_RAW_VIDEO_DEBUG.md "Full-frame 4K redirect confirmed".
 *
 * Start: enable RAW video, set Canon 4K 25p, press Canon's Record button.
 * Frames are captured into RAM while free buffers exist and saved as MLV.
 * With "Write while recording", frames also stream to the card during the
 * clip, by default to the card Canon is not recording to (RAW4K/), so the
 * RAW stream does not share a card interface with Canon's MJPEG.
 *
 * "Resolution" saves a centered crop of each frame (compacted in place
 * before the write), and "Frame rate" can keep every other frame, so the
 * data rate can fit the card for long clips. Files over ~3.75 GB continue
 * in .M00, .M01, ... with the same GUID.
 *
 * Each session appends a summary to ML/LOGS/RAW4K.LOG and saves per-frame
 * write timings to ML/LOGS/RAW4K.CSV (card throughput under real load).
 */

#include <dryos.h>
#include <module.h>
#include <menu.h>
#include <config.h>
#include <property.h>
#include <propvalues.h>
#include <powersave.h>
#include <fio-ml.h>
#include <raw.h>
#include <string.h>
#include <exmem.h>
#include <bmp.h>
#include "mlv_lite_5d4.h"
#include "fhd_ring.h"
#include "../mlv_rec/mlv.h"

static void set_type(void *header, const char *type)
{
    memcpy(((mlv_hdr_t *)header)->blockType, type, 4);
}

#define SENSOR_WIDTH 6720
#define FHD_SAMPLING_X 3
#define WIDTH 4104
#define HEIGHT 2166
#define PITCH 6156
#define FRAME_BYTES (PITCH * HEIGHT)
#define MAX_BUFFERS 48
#define RESERVE_BYTES (64 * 1024 * 1024)    /* keep free on the card for Canon */
#define FILE_LIMIT 0xF0000000ull            /* stay under FAT32's 4 GiB */

extern int raw_5d4_rec_start(void);
extern int raw_5d4_rec_add_buffer(uint32_t address);
extern int raw_5d4_rec_pop(uint32_t *address, uint32_t *writer_tick);
extern void raw_5d4_rec_release(int index);
extern void raw_5d4_rec_stop_capture(void);
extern void raw_5d4_rec_get_stats(uint32_t out[5]);
extern uint64_t raw_5d4_rec_finish(uint32_t *registered);
extern void raw_5d4_rec_reset(void);
extern int raw_lv_is_enabled(void);

static volatile int *raw_video_enabled_ptr;
#define raw4k_enabled (*raw_video_enabled_ptr)
/* Settings live in mlv_lite.c, where module configs are registered. */
static int *raw4k_buffers_ptr, *raw4k_write_live_ptr;
#define raw4k_buffers (*raw4k_buffers_ptr)
#define raw4k_write_live (*raw4k_write_live_ptr)
static int *raw4k_card_ptr;
#define raw4k_card_mode (*raw4k_card_ptr)
static int *raw4k_area_ptr, *raw4k_half_rate_ptr;
#define raw4k_area (*raw4k_area_ptr)
#define raw4k_half_rate (*raw4k_half_rate_ptr)

/* Saved geometry, fixed for each session. Offsets are even so the crop
 * keeps the GBRG phase; x is a multiple of 4, a whole 6-byte RAW12 group. */
/* Keep existing raw.5d4.area indices stable. Stripe matches the size of
 * one Canon MJPEG stripe, but is centered on the RAW frame. */
static const struct { int width, height; } areas[] = {
    { WIDTH, HEIGHT },
    { 2560, 1440 },
    { 1920, 1080 },
    { 1280, 720 },
    { 4096, 2160 },
    { 2064, 2160 },
};
static int out_width = WIDTH, out_height = HEIGHT, out_x, out_y;
/* Output sample format: 4K is RAW12 GBRG; 1080p is 16-bit (see fhd_*). */
static int out_bpp = 12, out_black = 512, out_white = 4095;
#define FHD_CFA_RGGB 0x02010100u
static uint32_t out_cfa = 0x01000201;
static int out_rawc_y;           /* nonzero: write RAWC with this vertical/3 sampling */
static int out_lj92;             /* frames are LJ92 streams (MLVI video class flag) */
static int out_audio_ch;         /* nonzero: WAV audio (48 kHz 16-bit) with this many channels, WAVI header */
#define OUT_PITCH (out_width * out_bpp / 8)
#define OUT_BYTES (OUT_PITCH * out_height)
static int fps_nom = 25000;
static uint64_t session_guid;
static uint32_t copy_us_max, copy_us_total, copy_count;

static int selected_area(void)
{
    return COERCE(raw4k_area, 0, (int)COUNT(areas) - 1);
}

static void set_geometry(void)
{
    int area = selected_area();
    out_width = areas[area].width;
    out_height = areas[area].height;
    out_x = ((WIDTH - out_width) / 2) & ~3;     /* whole 4-pixel/6-byte groups */
    out_y = ((HEIGHT - out_height) / 2) & ~1;
    fps_nom = raw4k_half_rate ? 12500 : 25000;
    out_bpp = 12;
    out_black = 512;
    out_white = 4095;
    out_cfa = 0x01000201;
    out_rawc_y = 0;
}

/* Move the crop rows to the start of the buffer. Each destination row
 * starts at or before its source, so rows can be moved in order. */
static void compact_frame(uint32_t address)
{
    if (out_bpp != 12 || (out_width == WIDTH && out_height == HEIGHT))
        return;
    uint64_t started = get_us_clock();
    uint8_t *base = (uint8_t *)address;
    const uint8_t *src = base + out_y * PITCH + out_x * 3 / 2;
    for (int row = 0; row < out_height; row++)
        memmove(base + row * OUT_PITCH, src + row * PITCH, OUT_PITCH);
    uint32_t elapsed = (uint32_t)(get_us_clock() - started);
    copy_us_total += elapsed;
    copy_us_max = MAX(copy_us_max, elapsed);
    copy_count++;
}

/* With half rate, keep frames on even 40 ms steps from the first one. */
static int skip_frame(uint32_t tick, uint32_t first_tick)
{
    if (!raw4k_half_rate)
        return 0;
    uint32_t step = ((uint32_t)(tick - first_tick) + 20000) / 40000;
    return step & 1;
}

static volatile int task_running;
static volatile int session_active;
static char status[64] = "Idle";
static char last_file[48] = "";

/* Per-frame write timing, saved to ML/LOGS/RAW4K.CSV after each session. */
#define TIMING_MAX 1024
struct timing {
    uint32_t tick_ms;       /* writer time relative to the first frame */
    uint32_t write_us;      /* FIO_WriteFile duration */
    uint32_t copy_us;       /* crop compaction before the write */
    uint16_t pending;       /* frames waiting when this write began */
    uint16_t live;          /* 1 = written during Canon recording */
};
static struct timing timings[TIMING_MAX];
static int timing_count;
static uint64_t write_bytes, write_us_total;
static uint32_t write_us_max;

struct frame {
    int index;
    uint32_t address;
    uint32_t tick;
};

static struct frame held[MAX_BUFFERS];
static int held_count;
static void *allocations[MAX_BUFFERS];
static int allocation_count;

static int movie_is_4k25(void)
{
    return is_movie_mode() && video_mode_resolution == 3 && video_mode_fps == 25;
}

static uint64_t card_free_bytes(struct card_info *card)
{
    uint64_t bytes;
    if (get_card_free_bytes(card, &bytes))
        return bytes;
    return (uint64_t)get_free_space_32k(card) * 32768;
}

/* Card that receives the MLV. "Other card" uses the slot Canon is not
 * recording to when a card is inserted there with room for a few frames. */
static struct card_info *raw_card(void)
{
    struct card_info *shooting = get_shooting_card();
    if (raw4k_card_mode != 0)
        return shooting;
    struct card_info *other = get_card(shooting == get_card(CARD_A) ? CARD_B : CARD_A);
    uint64_t bytes;
    char root[4];
    snprintf(root, sizeof(root), "%s:/", other->drive_letter);
    if (get_card_free_bytes(other, &bytes) &&
        bytes > RESERVE_BYTES + 4ull * FRAME_BYTES && is_dir(root))
        return other;
    return shooting;
}

static void make_file_name(struct card_info *card, char *name, int size)
{
    char dir[32];
    if (card == get_shooting_card())
        snprintf(dir, sizeof(dir), "%s", get_dcim_dir());
    else
    {
        /* Outside DCIM, so Canon's folder and file numbering never see it. */
        snprintf(dir, sizeof(dir), "%s:/RAW4K", card->drive_letter);
        if (!is_dir(dir))
            FIO_CreateDirectory(dir);
    }

    struct tm now;
    LoadCalendarFromRTC(&now);
    /* RHHMMSS.MLV, then RHHMMSSA..Z for clips started in the same second. */
    for (int number = 0; number <= 26; number++)
    {
        char suffix[2] = { number ? 'A' + number - 1 : 0, 0 };
        snprintf(name, size, "%s/R%02d%02d%02d%s.MLV", dir,
                 now.tm_hour, now.tm_min, now.tm_sec, suffix);
        uint32_t existing;
        if (FIO_GetFileSize(name, &existing) != 0)
            return;
    }
}

static int mlv_stop_flags;             /* 8 = clip stopped on a write error */

#ifdef USB_LJ_MIRROR
extern void usbplus_lj_v1(unsigned event, const void *source, unsigned size, unsigned gap);
#endif

static int write_headers(FILE *file, uint32_t frames, int chunk)
{
    mlv_file_hdr_t mlvi = {0};
    set_type(&mlvi, "MLVI");
    mlvi.blockSize = sizeof(mlvi);
    memcpy(mlvi.versionString, "v2.0", 5);
    mlvi.fileGuid = session_guid;
    mlvi.fileNum = chunk;
    mlvi.fileCount = chunk + 1;         /* lossless: total is patched when the clip closes */
    mlvi.fileFlags = (uint32_t)mlv_stop_flags;
    mlvi.videoClass = 1 | (out_lj92 ? MLV_VIDEO_CLASS_FLAG_LJ92 : 0);   /* RAW (+ LJ92) */
    mlvi.videoFrameCount = frames;
    mlvi.sourceFpsNom = fps_nom;
    mlvi.sourceFpsDenom = 1000;
    mlvi.audioClass = out_audio_ch ? 1 : 0;

    mlv_rawi_hdr_t rawi = {0};
    set_type(&rawi, "RAWI");
    rawi.blockSize = sizeof(rawi);
    rawi.xRes = out_width;
    rawi.yRes = out_height;
    rawi.raw_info.api_version = 1;
    rawi.raw_info.height = out_height;
    rawi.raw_info.width = out_width;
    rawi.raw_info.pitch = OUT_PITCH;
    rawi.raw_info.frame_size = OUT_BYTES;
    rawi.raw_info.bits_per_pixel = out_bpp;
    /* 4K: no optical-black margin, 512 is the measured floor. 1080p: black
     * measured from the top rows of the first frame, white provisional. */
    rawi.raw_info.black_level = out_black;
    rawi.raw_info.white_level = out_white;
    rawi.raw_info.crop.origin[0] = out_x;
    rawi.raw_info.crop.origin[1] = out_y;
    rawi.raw_info.crop.size[0] = out_width;
    rawi.raw_info.crop.size[1] = out_height;
    rawi.raw_info.active_area.y2 = out_height;
    rawi.raw_info.active_area.x2 = out_width;
    rawi.raw_info.exposure_bias[1] = 1;
    /* 4K GBRG and FHD RGGB retain their phase through even crop offsets. */
    rawi.raw_info.cfa_pattern = out_cfa;
    rawi.raw_info.calibration_illuminant1 = raw_info.calibration_illuminant1;
    memcpy(rawi.raw_info.color_matrix1, raw_info.color_matrix1, sizeof(rawi.raw_info.color_matrix1));
    rawi.raw_info.dynamic_range = raw_info.dynamic_range;

    mlv_idnt_hdr_t idnt = {0};
    set_type(&idnt, "IDNT");
    idnt.blockSize = sizeof(idnt);
    snprintf((char *)idnt.cameraName, sizeof(idnt.cameraName), "%s", camera_model);
    idnt.cameraModel = camera_model_id;

    /* 1080p is line-skipped: tell MLV players to stretch it vertically. */
    mlv_rawc_hdr_t rawc = {0};
    set_type(&rawc, "RAWC");
    rawc.blockSize = sizeof(rawc);
    rawc.sensor_res_x = SENSOR_WIDTH;
    rawc.sensor_res_y = 4480;
    rawc.sensor_crop = 100;
    rawc.binning_x = FHD_SAMPLING_X;
    rawc.binning_y = out_rawc_y;
    /* VIDF offsets are relative to the capture. The absolute sensor
     * origin requested by RAWC has not been measured. */
    rawc.offset_x = rawc.offset_y = -32768;

    mlv_wavi_hdr_t wavi = {0};
    set_type(&wavi, "WAVI");
    wavi.blockSize = sizeof(wavi);
    wavi.format = 1;
    wavi.channels = out_audio_ch;
    wavi.samplingRate = 48000;
    wavi.bytesPerSecond = 48000 * 2 * out_audio_ch;
    wavi.blockAlign = 2 * out_audio_ch;
    wavi.bitsPerSample = 16;

#ifdef USB_LJ_MIRROR
    if (out_lj92 && !frames && !chunk)
    {
        static uint8_t header[sizeof(mlvi)+sizeof(rawi)+sizeof(idnt)+sizeof(rawc)+sizeof(wavi)];
        unsigned used = 0;
#define APPEND_MLV(h) do { memcpy(header+used, &(h), sizeof(h)); used += sizeof(h); } while (0)
        APPEND_MLV(mlvi);
        APPEND_MLV(rawi);
        APPEND_MLV(idnt);
        if (out_rawc_y) APPEND_MLV(rawc);
        if (out_audio_ch) APPEND_MLV(wavi);
#undef APPEND_MLV
        usbplus_lj_v1(1, header, used, 0);
    }
#endif
    return FIO_WriteFile(file, &mlvi, sizeof(mlvi)) == sizeof(mlvi) &&
           FIO_WriteFile(file, &rawi, sizeof(rawi)) == sizeof(rawi) &&
           FIO_WriteFile(file, &idnt, sizeof(idnt)) == sizeof(idnt) &&
           (!out_rawc_y || FIO_WriteFile(file, &rawc, sizeof(rawc)) == sizeof(rawc)) &&
           (!out_audio_ch || FIO_WriteFile(file, &wavi, sizeof(wavi)) == sizeof(wavi));
}

static int header_bytes(void)
{
    return sizeof(mlv_file_hdr_t) + sizeof(mlv_rawi_hdr_t) + sizeof(mlv_idnt_hdr_t) +
           (out_rawc_y ? sizeof(mlv_rawc_hdr_t) : 0) + (out_audio_ch ? sizeof(mlv_wavi_hdr_t) : 0);
}

/* The frame's VIDF header occupies the 32 bytes before the DMA target,
 * which the allocation reserves, so header and pixels go out in one write. */
static int write_frame(FILE *file, const struct frame *frame, uint32_t number,
                       uint32_t first_tick, uint64_t *written, int pending, int live,
                       uint32_t copy_us)
{
    mlv_vidf_hdr_t *vidf = (mlv_vidf_hdr_t *)(frame->address - sizeof(mlv_vidf_hdr_t));
    memset(vidf, 0, sizeof(*vidf));
    set_type(vidf, "VIDF");
    vidf->blockSize = sizeof(*vidf) + OUT_BYTES;
    vidf->cropPosX = vidf->panPosX = out_x;
    vidf->cropPosY = vidf->panPosY = out_y;
    int32_t offset = (int32_t)(frame->tick - first_tick);
    vidf->timestamp = offset > 0 ? (uint32_t)offset : 0;
    vidf->frameNumber = number;
    int size = sizeof(*vidf) + OUT_BYTES;
    uint64_t started = get_us_clock();
    int ok = FIO_WriteFile(file, vidf, size) == size;
    uint32_t elapsed = (uint32_t)(get_us_clock() - started);
    if (timing_count < TIMING_MAX)
        timings[timing_count++] = (struct timing){
            .tick_ms = vidf->timestamp / 1000, .write_us = elapsed, .copy_us = copy_us,
            .pending = (uint16_t)MIN(MAX(pending, 0), 0xffff), .live = (uint16_t)live };
    if (!ok)
        return 0;
    write_bytes += size;
    write_us_total += elapsed;
    write_us_max = MAX(write_us_max, elapsed);
    *written += size;
    return 1;
}

static int allocation_failures;
static int half_count[2];       /* buffers registered per address half (bit 29) */
static int wrong_half_strikes;

/* Canon alternates between a low-half and a high-half slot each frame, and a
 * buffer only serves the slot with its own bit-29 value. Keep the two halves
 * balanced so motion stays smooth, instead of filling one half and capturing
 * every other frame. */
static void allocate_one(void)
{
    int target = MIN(raw4k_buffers, MAX_BUFFERS);
    int per_half = (target + 1) / 2;
    if (allocation_count >= target || allocation_failures >= 3 || wrong_half_strikes >= 8)
        return;
    void *allocation = fio_malloc(FRAME_BYTES + 128);
    if (!allocation)
    {
        allocation_failures++;
        return;
    }
    uint32_t frame = (uint32_t)UNCACHEABLE(((uintptr_t)allocation + 64 + 63) & ~(uintptr_t)63);
    int half = !!(frame & 0x20000000);
    /* This half is already full: free it and, once both are near target,
     * stop retrying so we do not spin on a starved half. */
    if (half_count[half] >= per_half && half_count[!half] < per_half)
    {
        fio_free(allocation);
        wrong_half_strikes++;
        return;
    }
    if (!raw_5d4_rec_add_buffer(frame))
    {
        fio_free(allocation);
        allocation_failures++;
        return;
    }
    half_count[half]++;
    allocations[allocation_count++] = allocation;
}

/* Card throughput of the frame writes so far, in kB/s (1000 bytes). */
static uint32_t write_kbps(void)
{
    return write_us_total ? (uint32_t)(write_bytes * 1000 / write_us_total) : 0;
}

static void save_session_log(const char *name, struct card_info *card, uint32_t saved,
                             int failures, const uint32_t stats[5], uint64_t pinned,
                             uint32_t skipped)
{
    FILE *log = FIO_CreateFileOrAppend("ML/LOGS/RAW4K.LOG");
    if (log)
    {
        my_fprintf(log,
            "%s area=%dx%d+%d+%d fps=%d skipped=%d copy_avg_us=%d copy_max_us=%d "
            "card=%s live=%d buffers=%d canon_frames=%d captured=%d no_buffer=%d "
            "reader_miss=%d lost=%d saved=%d failed=%d write_kBps=%d write_max_us=%d pinned=%d\n",
            name, out_width, out_height, out_x, out_y, fps_nom / 1000, (unsigned)skipped,
            copy_count ? (unsigned)(copy_us_total / copy_count) : 0, (unsigned)copy_us_max,
            card->type, raw4k_write_live, allocation_count,
            (unsigned)stats[0], (unsigned)stats[1], (unsigned)stats[2], (unsigned)stats[3],
            (unsigned)stats[4], (unsigned)saved, failures, (unsigned)write_kbps(),
            (unsigned)write_us_max, pinned ? 1 : 0);
        FIO_CloseFile(log);
    }

    FILE *csv = FIO_CreateFile("ML/LOGS/RAW4K.CSV");
    if (csv)
    {
        my_fprintf(csv, "frame,tick_ms,write_us,copy_us,pending,live\n");
        for (int i = 0; i < timing_count; i++)
            my_fprintf(csv, "%d,%d,%d,%d,%d,%d\n", i, (unsigned)timings[i].tick_ms,
                       (unsigned)timings[i].write_us, (unsigned)timings[i].copy_us,
                       timings[i].pending, timings[i].live);
        FIO_CloseFile(csv);
    }
}

/* The MLV being written, split into .M00, .M01, ... below FAT32's limit. */
struct output {
    FILE *file;
    char base[64];      /* first file's name */
    char name[64];      /* current chunk */
    uint64_t written;   /* bytes in the current chunk */
    uint32_t frames;    /* frames in the current chunk */
    int chunk;
    int ok;
};

static int open_chunk(struct output *out)
{
    if (out->chunk == 0)
        snprintf(out->name, sizeof(out->name), "%s", out->base);
    else
    {
        snprintf(out->name, sizeof(out->name), "%s", out->base);
        int len = strlen(out->name);
        snprintf(out->name + len - 2, 3, "%02d", out->chunk - 1);   /* .MLV -> .M00 */
    }
    out->file = FIO_CreateFile(out->name);
    out->written = 0;
    out->frames = 0;
    out->ok = out->file && write_headers(out->file, 0, out->chunk);
    if (out->ok)
        out->written = header_bytes();
    return out->ok;
}

static void close_chunk(struct output *out)
{
    if (!out->file)
        return;
    /* Rewrite the header even after a short write: out->frames counts only
     * complete VIDFs. A failed rewrite is reported, not ignored. */
    if (FIO_SeekSkipFile(out->file, 0, SEEK_SET) != 0 ||
        !write_headers(out->file, out->frames, out->chunk))
        NotifyBox(4000, "RAW: header rewrite failed, clip may not open");
    FIO_CloseFile(out->file);
    if (!out->frames)
        FIO_RemoveFile(out->name);
    out->file = 0;
}

/* fileCount is byte 26 of a packed MLVI header. Every piece gets the same total. */
_Static_assert(offsetof(mlv_file_hdr_t, fileCount) == 26, "MLVI fileCount moved");
static void chunk_name(const struct output *out, int chunk, char *name, int size)
{
    snprintf(name, size, "%s", out->base);
    if (chunk <= 0)
        return;
    int len = strlen(name);
    if (len >= 2)
        snprintf(name + len - 2, 3, "%02d", chunk - 1);
}

/* Returns 1 only if every piece took its total. */
static int patch_file_counts(const struct output *out, int count)
{
    uint16_t total = (uint16_t)count;
    int ok = 1;
    for (int c = 0; c < count; c++)
    {
        char name[64];
        chunk_name(out, c, name, sizeof(name));
        FILE *f = FIO_OpenFile(name, O_RDWR);
        if (!f)
        {
            ok = 0;
            continue;
        }
        if (FIO_SeekSkipFile(f, 26, SEEK_SET) != 26 ||
            FIO_WriteFile(f, &total, sizeof(total)) != (int)sizeof(total))
            ok = 0;
        FIO_CloseFile(f);
    }
    return ok;
}

/* Crop, then write one frame, starting a new chunk when this one is full. */
static int save_frame(struct output *out, const struct frame *frame, uint32_t number,
                      uint32_t first_tick, int pending, int live)
{
    if (!out->ok)
        return 0;
    if (out->written + sizeof(mlv_vidf_hdr_t) + OUT_BYTES > FILE_LIMIT)
    {
        close_chunk(out);
        out->chunk++;
        if (out->chunk > 99 || !open_chunk(out))
        {
            out->ok = 0;
            return 0;
        }
    }
    uint32_t before = copy_us_total;
    compact_frame(frame->address);
    if (!write_frame(out->file, frame, number, first_tick, &out->written, pending, live,
                     copy_us_total - before))
        return 0;
    out->frames++;
    return 1;
}

static void record_session(void)
{
    timing_count = 0;
    mlv_stop_flags = 0;
    write_bytes = write_us_total = 0;
    write_us_max = 0;
    copy_us_max = copy_us_total = copy_count = 0;
    held_count = allocation_count = allocation_failures = 0;
    half_count[0] = half_count[1] = wrong_half_strikes = 0;
    set_geometry();
    session_guid = ((uint64_t)get_us_clock() << 32) ^ get_ms_clock();
    snprintf(status, sizeof(status), "Starting");

    if (!raw_5d4_rec_start())
    {
        snprintf(status, sizeof(status), "Redirect hooks unavailable");
        NotifyBox(3000, "RAW: redirect hooks unavailable");
        return;
    }

    struct card_info *card = raw_card();
    struct output out = {0};
    make_file_name(card, out.base, sizeof(out.base));
    int file_ok = open_chunk(&out);
    uint64_t total_written = 0;

    uint32_t saved = 0, first_tick = 0, skipped = 0;
    int have_first = 0, failures = 0;
    uint64_t free_bytes = card_free_bytes(card);
#define CARD_USED (total_written + out.written)

    /* Allocate after Canon starts recording: large standby allocations
     * delayed Canon's own recording start in earlier tests. */
    while (RECORDING_H264_STARTED && raw4k_enabled)
    {
        /* Fill the pool quickly at the start so early frames are not missed. */
        for (int burst = 0; burst < 4; burst++)
        {
            int planned = allocation_count + 1;
            if (!(file_ok && free_bytes > RESERVE_BYTES + (uint64_t)planned * OUT_BYTES + CARD_USED))
                break;
            int before = allocation_count;
            allocate_one();
            if (allocation_count == before)
                break;
        }

        struct frame frame;
        while ((frame.index = raw_5d4_rec_pop(&frame.address, &frame.tick)) >= 0)
        {
            if (!have_first)
            {
                first_tick = frame.tick;
                have_first = 1;
            }
            if (skip_frame(frame.tick, first_tick))
            {
                skipped++;
                raw_5d4_rec_release(frame.index);
            }
            else if (raw4k_write_live && out.ok)
            {
                /* Stop before the card fills: Canon still needs room. */
                int chunk = out.chunk;
                uint64_t before = out.written;
                if (free_bytes > RESERVE_BYTES + CARD_USED + OUT_BYTES)
                {
                    /* Frames captured but not yet written, for the timing log. */
                    uint32_t stats[5];
                    raw_5d4_rec_get_stats(stats);
                    int pending = (int)stats[1] - (int)(saved + skipped) - failures - 1;
                    if (save_frame(&out, &frame, saved, first_tick, pending, 1))
                        saved++;
                    else
                        failures++;
                    if (out.chunk != chunk)
                        total_written += before;
                }
                else
                    failures++;
                raw_5d4_rec_release(frame.index);
                /* A write takes a while: keep growing the pool. */
                if (free_bytes > RESERVE_BYTES + (uint64_t)(allocation_count + 1) * OUT_BYTES + CARD_USED)
                    allocate_one();
            }
            else if (held_count < MAX_BUFFERS)
                held[held_count++] = frame;   /* keep in RAM until Canon stops */
            else
                raw_5d4_rec_release(frame.index);
        }
        snprintf(status, sizeof(status), "REC %s %dx%d: %d buf, %d saved, %d kB/s",
                 card->type, out_width, out_height, allocation_count, (int)saved,
                 (unsigned)write_kbps());
        msleep(10);
    }

    /* Canon stopped (or module disabled): let in-flight frames finish. */
    raw_5d4_rec_stop_capture();
    msleep(250);
    uint32_t registered = 0;
    uint64_t pinned = raw_5d4_rec_finish(&registered);

    struct frame frame;
    while ((frame.index = raw_5d4_rec_pop(&frame.address, &frame.tick)) >= 0)
    {
        if (!have_first)
        {
            first_tick = frame.tick;
            have_first = 1;
        }
        if (held_count < MAX_BUFFERS)
            held[held_count++] = frame;
    }

    /* Save in capture order. A frame whose reader was not redirected is
     * queued one Canon frame late, so sort by writer time. */
    for (int i = 1; i < held_count; i++)
        for (int j = i; j > 0 && (int32_t)(held[j].tick - held[j - 1].tick) < 0; j--)
        {
            struct frame swap = held[j];
            held[j] = held[j - 1];
            held[j - 1] = swap;
        }
    if (held_count && (!have_first || (int32_t)(held[0].tick - first_tick) < 0))
        first_tick = held[0].tick;

    snprintf(status, sizeof(status), "Saving %d frames", held_count);
    for (int i = 0; i < held_count; i++)
    {
        if (skip_frame(held[i].tick, first_tick))
            skipped++;
        else if (save_frame(&out, &held[i], saved, first_tick, held_count - i - 1, 0))
            saved++;
        else
            failures++;
    }
    close_chunk(&out);

    uint32_t stats[5];
    raw_5d4_rec_get_stats(stats);
    save_session_log(file_ok ? out.base : "(no file)", card, saved, failures, stats, pinned,
                     skipped);
    for (int i = 0; i < allocation_count; i++)
        if (!(pinned & ((uint64_t)1 << i)))
            fio_free(allocations[i]);
    raw_5d4_rec_reset();

    if (saved)
    {
        const char *base = out.base;
        for (const char *c = out.base; *c; c++)
            if (*c == '/')
                base = c + 1;
        snprintf(last_file, sizeof(last_file), "%s%s", base, out.chunk ? " +" : "");
    }
    snprintf(status, sizeof(status), "%d saved, %d not captured, %s %d kB/s%s",
             (int)saved, (int)(stats[0] - stats[1]), card->type, (unsigned)write_kbps(),
             pinned ? ", RAM pinned" : "");
    NotifyBox(5000, "RAW: %s", status);
#undef CARD_USED
}

/* ------------------------------------------------------------------ */
/* 1080p full-width RAW (Canon 1080p/25).
 *
 * In 1080p Canon's Bayer writer is EDMAC 8: 1824 x 774, 16-bit, double
 * buffered (camera measurement 2026-11-21). Canon's 1080p movie is made from
 * this same line-skipped readout. A capture task watches the channel's live
 * pointer; when a buffer is complete it is copied with Canon's HPCopy XDMAC
 * (~15 ms for 2.8 MB) into an ML buffer before Canon reuses it (80 ms per
 * buffer), then a check rejects the frame if Canon restarted writing that
 * buffer during the copy. The session task writes queued frames to the card.
 */
#define FHD_EDMAC 0xd0026400
#define FHD_GEOMETRY 0x03050e40
#define FHD_WIDTH 1824
#define FHD_HEIGHT 774
#define FHD_PITCH 3648
#define FHD_BYTES (FHD_PITCH * FHD_HEIGHT)
#define FHD_LAST_ROW (FHD_PITCH * (FHD_HEIGHT - 1))
#define FHD_MAX_BUFFERS 48              /* heap (fio_malloc) slots */
#define FHD_STRIDE (FHD_BYTES + FHD_SLOT_PAD)   /* 2,823,616, a multiple of 64 */
#define FHD_RUN_MAX 4                   /* frames per card write (about 11 MB) */
#define FHD_POLL_LOG 256

extern int hpcopy_reserve(int *channel);
extern int hpcopy_release(int channel);
extern int xdmac_copy_sync(int channel, void *dst, void *src, unsigned int size);

/* ------------------------------------------------------------------ */
/* Spare SRM first-job blocks (RAM only).
 *
 * While Canon records, two 0x03458000-byte first-job blocks stay grantable beyond Canon's
 * RecData slots, can be held through record/stop, and their contents are
 * untouched. Same guards as that probe: request only while recording, only
 * with a free RecData node and no pending SRM request, one at a time.
 * If Canon later queues a request of its own (ctx+0x264), the blocks are
 * withdrawn and released at once, dropping any frames still in them.
 * Not yet tested during 1080p recording: the free-list guard decides. */
#define SRM_CONTEXT_PTR 0x00005160
#define SRM_FLAGS 0x00008b84
#define SRM_GRANT_BYTES 0x03458000
#define SRM_MAX_GRANTS 4         /* third and fourth: lossless ML-only clips only */
#define SRM_FHD_GRANTS 2
#define SRM_WAIT_MS 1500
#define SRM_EMPTY 0xffffffffu
#define SRM_WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))

static int raw_srm_enabled = 1;         /* menu, not saved */
/* "Canon video": 0 = off when the MLV goes to Canon's card, 1 = always on. */
static int raw_canon_video = 0;         /* menu, not saved */
static int raw_sound = 1;               /* menu, not saved: 1080p lossless audio */
static volatile int ml_rec_request;     /* ML-only 1080p clip: set/cleared by Record */
static volatile int ml_only;            /* current session runs without Canon recording */
static volatile uint32_t srm_slot[SRM_MAX_GRANTS][2];     /* {buffer, size} from the callback */
static volatile uint32_t srm_done[SRM_MAX_GRANTS][2];     /* release callback */
static int srm_held;                    /* grants 0..srm_held-1 are ours */
static int srm_late = -1;               /* request that timed out (may still be granted) */
static int srm_pending_seen, srm_abandoned, srm_release_errors;
static uint32_t srm_free_before;

/* Called from Canon's RscMgr task: (ctx, buffer, size). */
static void srm_callback(void **dst, void *buffer, uint32_t size)
{
    volatile uint32_t *slot = (volatile uint32_t *)dst;
    slot[1] = size;
    slot[0] = (uint32_t)buffer;
}

static int srm_valid_ram(uint32_t a, uint32_t size)
{
    uint32_t p = a & 0x3fffffff;
    return (a & 0x80000003) == 0 && p >= 0x10000 && p <= 0x40000000 - size;
}

static int srm_rom_ok(void)
{
    static const uint8_t entry[8] = {0x2d, 0xe9, 0xfc, 0x41, 0x06, 0x46, 0x0f, 0x46};
    return !memcmp((const void *)0xfe485e12, entry, 8) &&
           !memcmp((const void *)0xfe488702, entry, 8) &&
           SRM_WORD(0xfe48b3b4) == SRM_CONTEXT_PTR &&
           SRM_WORD(0xfe42e354) + 0x5c == SRM_FLAGS;
}

static uint32_t srm_context(void)
{
    uint32_t ctx = SRM_WORD(SRM_CONTEXT_PTR);
    return srm_valid_ram(ctx, 0x268) && ctx < 0x04000000 ? ctx : 0;
}

/* Free RecData nodes, or 0xff if the list looks wrong. */
static uint32_t srm_free_nodes(uint32_t ctx)
{
    uint32_t recdata = SRM_WORD(ctx + 0x78);
    if (!srm_valid_ram(recdata, 16) || recdata >= 0x04000000)
        return 0xff;
    uint32_t head = recdata + 8, n = 0;
    for (uint32_t node = SRM_WORD(head + 4); node != head; node = SRM_WORD(node + 4))
        if (!srm_valid_ram(node, 0x1c) || node >= 0x04000000 || ++n > 64)
            return 0xff;
    return n;
}

static uint32_t srm_pending(void)
{
    uint32_t ctx = srm_context();
    return ctx ? SRM_WORD(ctx + 0x264) : 0;
}

static int srm_wait(volatile uint32_t *word)
{
    for (int ms = 0; *word == SRM_EMPTY; ms += 2)
    {
        if (ms > SRM_WAIT_MS)
            return 0;
        msleep(2);
    }
    return 1;
}

static void srm_release(int i)
{
    if (srm_slot[i][0] == SRM_EMPTY || srm_slot[i][0] == 0)
        return;
    srm_done[i][0] = srm_done[i][1] = SRM_EMPTY;
    /* ML's prototype names the last two "unk"; the probe passed a callback
     * and its context, which Canon calls with (0, 0) when done. */
    SRM_FreeMemoryResourceFor1stJob((void *)srm_slot[i][0], (int)(uintptr_t)srm_callback,
                                    (int)(uintptr_t)srm_done[i]);
    if (!srm_wait(&srm_done[i][0]))
        srm_release_errors++;
    srm_slot[i][0] = 0;
}

/* Take up to `max` spare blocks while Canon records. Returns blocks held. */
static int srm_grab(int max)
{
    srm_held = srm_pending_seen = srm_abandoned = srm_release_errors = 0;
    srm_free_before = 0;
    uint32_t ctx = srm_context();
    if (!ctx || !srm_rom_ok() || srm_late >= 0)
        return 0;
    srm_free_before = srm_free_nodes(ctx);
    for (int i = 0; i < MIN(max, SRM_MAX_GRANTS); i++)
    {
        uint32_t free_nodes = srm_free_nodes(ctx);
        /* Canon recording: any free node (hardware 4K25 and 1080p25 runs).
         * ML-only clip (Canon idle): the first two blocks leave two nodes
         * for Canon. Lossless clips take all four (v36 held three through
         * 69 s); if Canon then queues a request, the clip ends and the blocks
         * are released. */
        int state_ok = ml_only ? RECORDING_STATE == 0 && free_nodes >= (i < 2 ? 3u : 1u) && free_nodes != 0xff
                               : RECORDING_STATE == 2;
        if (free_nodes == 0 || free_nodes == 0xff || SRM_WORD(ctx + 0x264) ||
            !state_ok || !lv || !is_movie_mode())
            break;
        srm_slot[i][0] = srm_slot[i][1] = SRM_EMPTY;
        SRM_AllocateMemoryResourceFor1stJob(srm_callback, (void **)srm_slot[i]);
        if (!srm_wait(&srm_slot[i][0]))
        {
            /* Queued in Canon: a late grant is released at the end. */
            srm_late = i;
            break;
        }
        srm_held = i + 1;
        if (srm_slot[i][1] != SRM_GRANT_BYTES || !srm_valid_ram(srm_slot[i][0], SRM_GRANT_BYTES))
            break;              /* unexpected: kept in srm_held so it is released, not used */
    }
    return srm_held;
}

static int srm_usable(int i)
{
    return i < srm_held && srm_slot[i][1] == SRM_GRANT_BYTES &&
           srm_valid_ram(srm_slot[i][0], SRM_GRANT_BYTES);
}

static void srm_release_all(void)
{
    for (int i = srm_held; i-- > 0;)
        srm_release(i);
    srm_held = 0;
    /* A request that timed out may have been granted since. */
    if (srm_late >= 0 && srm_slot[srm_late][0] != SRM_EMPTY)
    {
        srm_release(srm_late);
        srm_late = -1;
    }
}

/* ------------------------------------------------------------------ */

static struct fhd_ring fhd_ring;
static void *fhd_alloc[FHD_MAX_BUFFERS];
static int fhd_alloc_count;
static volatile int fhd_capture_run, fhd_capture_alive;
static volatile int fhd_copy_slot = -1;     /* slot the capture task is copying into */
/* completions seen, copied, no free buffer, torn, DMA errors */
static volatile uint32_t fhd_stats[5];
static uint32_t fhd_bases[2];
static int fhd_base_count;
static struct { uint32_t us, shadow, live; } fhd_poll[FHD_POLL_LOG];
static int fhd_poll_count;
static uint32_t fhd_dma_us_max, fhd_dma_us_total;
static uint32_t fhd_runs, fhd_run_frames;

static int movie_is_fhd25(void)
{
    return is_movie_mode() && video_mode_resolution == 0 && video_mode_fps == 25;
}

static void fhd_capture_task(void)
{
    fhd_capture_alive = 1;
    uint32_t last_done = 0;
    while (fhd_capture_run)
    {
        uint32_t shadow = shamem_read(FHD_EDMAC + 8) & 0x3fffffff;
        uint32_t live = *(const volatile uint32_t *)(FHD_EDMAC + 8) & 0x3fffffff;
        if (fhd_poll_count < FHD_POLL_LOG)
            fhd_poll[fhd_poll_count++] = (typeof(fhd_poll[0])){ (uint32_t)get_us_clock(), shadow, live };

        /* Learn Canon's two buffers from the shadow register. */
        if (shadow && fhd_base_count < 2 && (fhd_base_count == 0 || fhd_bases[0] != shadow))
            fhd_bases[fhd_base_count++] = shadow;

        uint32_t done = 0;
        for (int i = 0; i < fhd_base_count; i++)
            if (live >= fhd_bases[i] + FHD_LAST_ROW && live <= fhd_bases[i] + FHD_BYTES)
                done = fhd_bases[i];

        if (done && done != last_done)
        {
            last_done = done;
            uint32_t tick = (uint32_t)get_us_clock();
            fhd_stats[0]++;
            /* "Frame rate: 12.5 fps" keeps every other frame (half the data
             * rate, about 35 MB/s, which slower cards can sustain). */
            if (raw4k_half_rate && !(fhd_stats[0] & 1))
            {
                msleep(2);
                continue;
            }
            /* Slots fill in ring order; if the next one is still queued the
             * card is behind and this frame is dropped. */
            int slot = fhd_ring_claim(&fhd_ring);
            if (slot < 0)
                fhd_stats[2]++;
            else
            {
                fhd_copy_slot = slot;
                int channel = -1;
                uint64_t started = get_us_clock();
                int error = hpcopy_reserve(&channel);
                if (!error)
                {
                    error = xdmac_copy_sync(channel, (void *)fhd_ring.addr[slot],
                                            (void *)(done | 0x40000000), FHD_BYTES);
                    hpcopy_release(channel);
                }
                uint32_t elapsed = (uint32_t)(get_us_clock() - started);
                fhd_dma_us_total += elapsed;
                fhd_dma_us_max = MAX(fhd_dma_us_max, elapsed);
                /* Torn if Canon is writing this buffer again but has not
                 * reached the last row: part of the copy may be new data. */
                uint32_t after = *(const volatile uint32_t *)(FHD_EDMAC + 8) & 0x3fffffff;
                int torn = after >= done && after < done + FHD_LAST_ROW;
                if (error)
                    fhd_stats[4]++;
                else if (torn)
                    fhd_stats[3]++;
                else if (!fhd_ring.usable[slot])
                    fhd_stats[2]++;     /* withdrawn during the copy */
                else
                {
                    fhd_ring_commit(&fhd_ring, slot, tick);
                    fhd_stats[1]++;
                }
                fhd_copy_slot = -1;
            }
        }
        msleep(2);
    }
    fhd_capture_alive = 0;
}

static void fhd_allocate(int target)
{
    while (fhd_alloc_count < MIN(target, FHD_MAX_BUFFERS))
    {
        void *allocation = fio_malloc(FHD_STRIDE + 64);
        if (!allocation)
            break;
        fhd_alloc[fhd_alloc_count++] = allocation;
        /* Frame 64-byte aligned with the 64-byte VIDF slot header before it. */
        uint32_t frame = (uint32_t)UNCACHEABLE(((uintptr_t)allocation + FHD_SLOT_PAD + 63) & ~(uintptr_t)63);
        fhd_ring_add(&fhd_ring, frame, 0);
    }
}

/* Carve each spare SRM block into back-to-back slots (19 per block). */
static int fhd_add_srm_slots(void)
{
    int added = 0;
    for (int i = 0; i < srm_held; i++)
    {
        if (!srm_usable(i))
            continue;
        uint32_t base = srm_slot[i][0], end = base + SRM_GRANT_BYTES;
        for (uint32_t slot = (base + 63) & ~63u; slot + FHD_STRIDE <= end; slot += FHD_STRIDE)
            if (fhd_ring_add(&fhd_ring, slot + FHD_SLOT_PAD, i + 1))
                added++;
    }
    return added;
}

/* Canon queued a memory request: stop using the spare blocks, drop the
 * frames still in them and give the blocks back now. */
static void fhd_return_srm(void)
{
    for (int i = 0; i < srm_held; i++)
        fhd_ring_withdraw(&fhd_ring, i + 1);
    /* Let a copy into a withdrawn slot finish (xdmac_copy_sync is ~12 ms). */
    for (int wait = 0; wait < 50 && fhd_copy_slot >= 0 && fhd_ring.group[fhd_copy_slot]; wait++)
        msleep(2);
    /* Queued frames stay in FIFO order; the writer skips withdrawn ones. */
    srm_release_all();
}

/* Black from the optical-black rows at the top of the first frame. */
static int fhd_measure_black(uint32_t address)
{
    const uint16_t *row = (const uint16_t *)(address + FHD_PITCH);
    uint32_t sum = 0;
    for (int x = 0; x < FHD_WIDTH; x++)
        sum += row[x];
    return sum / FHD_WIDTH;
}

/* Write n back-to-back queued slots as n VIDF blocks in one card write. */
static int fhd_write_run(struct output *out, int n, uint32_t number, uint32_t first_tick,
                         int pending, int live)
{
    if (!out->ok)
        return 0;
    uint32_t bytes = (uint32_t)n * FHD_STRIDE;
    if (out->written + bytes > FILE_LIMIT)
    {
        close_chunk(out);
        out->chunk++;
        if (out->chunk > 99 || !open_chunk(out))
        {
            out->ok = 0;
            return 0;
        }
    }
    for (int k = 0; k < n; k++)
    {
        int slot = fhd_ring_peek(&fhd_ring, k);
        mlv_vidf_hdr_t *vidf = (mlv_vidf_hdr_t *)(fhd_ring.addr[slot] - FHD_SLOT_PAD);
        memset(vidf, 0, FHD_SLOT_PAD);
        set_type(vidf, "VIDF");
        vidf->blockSize = FHD_STRIDE;
        vidf->frameSpace = FHD_SLOT_PAD - sizeof(*vidf);
        int32_t offset = (int32_t)(fhd_ring.tick[slot] - first_tick);
        vidf->timestamp = offset > 0 ? (uint32_t)offset : 0;
        vidf->frameNumber = number + k;
    }
    void *start = (void *)(fhd_ring.addr[fhd_ring_peek(&fhd_ring, 0)] - FHD_SLOT_PAD);
    uint64_t started = get_us_clock();
    int ok = FIO_WriteFile(out->file, start, bytes) == (int)bytes;
    uint32_t elapsed = (uint32_t)(get_us_clock() - started);
    for (int k = 0; k < n && timing_count < TIMING_MAX; k++)
        timings[timing_count++] = (struct timing){
            .tick_ms = (fhd_ring.tick[fhd_ring_peek(&fhd_ring, k)] - first_tick) / 1000,
            .write_us = elapsed / n, .copy_us = n,
            .pending = (uint16_t)MIN(MAX(pending - k, 0), 0xffff), .live = (uint16_t)live };
    if (!ok)
    {
        out->ok = 0;
        return 0;
    }
    write_bytes += bytes;
    write_us_total += elapsed;
    write_us_max = MAX(write_us_max, elapsed);
    out->written += bytes;
    out->frames += n;
    fhd_runs++;
    fhd_run_frames += n;
    return n;
}

static void fhd_save_logs(const char *name, struct card_info *card, uint32_t saved, int failures)
{
    FILE *log = FIO_CreateFileOrAppend("ML/LOGS/RAW4K.LOG");
    if (log)
    {
        int heap = 0, srm = 0;
        for (int i = 0; i < fhd_ring.count; i++)
            fhd_ring.group[i] ? srm++ : heap++;
        my_fprintf(log,
            "%s FHD %dx%d 16-bit card=%s fps=%d buffers=%d heap=%d srm_slots=%d srm_blocks=%d "
            "srm_free_nodes=%d srm_pending=%d srm_dropped=%d srm_rel_err=%d srm_late=%d "
            "bases=%x,%x completions=%d copied=%d no_buffer=%d torn=%d dma_err=%d saved=%d "
            "failed=%d black=%d dma_avg_us=%d dma_max_us=%d write_kBps=%d write_max_us=%d "
            "runs=%d run_frames=%d\n",
            name, FHD_WIDTH, FHD_HEIGHT, card->type, fps_nom / 1000, fhd_ring.count, heap, srm,
            srm_held, (int)srm_free_before, srm_pending_seen, srm_abandoned, srm_release_errors,
            srm_late, fhd_bases[0], fhd_bases[1], (int)fhd_stats[0], (int)fhd_stats[1],
            (int)fhd_stats[2], (int)fhd_stats[3], (int)fhd_stats[4], (int)saved, failures,
            out_black, fhd_stats[1] ? (int)(fhd_dma_us_total / fhd_stats[1]) : 0,
            (int)fhd_dma_us_max, (int)write_kbps(), (int)write_us_max,
            (int)fhd_runs, (int)fhd_run_frames);
        FIO_CloseFile(log);
    }
    FILE *csv = FIO_CreateFile("ML/LOGS/RAW4K.CSV");
    if (csv)
    {
        my_fprintf(csv, "frame,tick_ms,write_us,pending,run,live\n");
        for (int i = 0; i < timing_count; i++)
            my_fprintf(csv, "%d,%d,%d,%d,%d,%d\n", i, (int)timings[i].tick_ms,
                       (int)timings[i].write_us, timings[i].pending,
                       (int)timings[i].copy_us, timings[i].live);
        FIO_CloseFile(csv);
    }
    FILE *poll = FIO_CreateFile("ML/LOGS/FHDPOLL.CSV");
    if (poll)
    {
        my_fprintf(poll, "us,shadow,live\n");
        for (int i = 0; i < fhd_poll_count; i++)
            my_fprintf(poll, "%d,%x,%x\n", (int)fhd_poll[i].us, fhd_poll[i].shadow, fhd_poll[i].live);
        FIO_CloseFile(poll);
    }
}

static void fhd_free_all(void)
{
    srm_release_all();
    for (int i = 0; i < fhd_alloc_count; i++)
        fio_free(fhd_alloc[i]);
    fhd_alloc_count = 0;
    fhd_ring_reset(&fhd_ring);
}

static void record_fhd_session(void)
{
    timing_count = 0;
    mlv_stop_flags = 0;
    write_bytes = write_us_total = 0;
    write_us_max = 0;
    fhd_alloc_count = fhd_base_count = fhd_poll_count = 0;
    fhd_ring_reset(&fhd_ring);
    fhd_bases[0] = fhd_bases[1] = 0;
    fhd_dma_us_max = fhd_dma_us_total = 0;
    fhd_runs = fhd_run_frames = 0;
    fhd_copy_slot = -1;
    srm_held = srm_pending_seen = srm_abandoned = srm_release_errors = 0;
    srm_free_before = 0;
    memset((void *)fhd_stats, 0, sizeof(fhd_stats));

    if (shamem_read(FHD_EDMAC + 0x10) != FHD_GEOMETRY)
    {
        snprintf(status, sizeof(status), "1080p: unexpected geometry %x",
                 (int)shamem_read(FHD_EDMAC + 0x10));
        NotifyBox(4000, "RAW: %s", status);
        return;
    }

    out_width = FHD_WIDTH;
    out_height = FHD_HEIGHT;
    out_x = out_y = 0;
    out_bpp = 16;
    out_black = 4088;           /* replaced by the measured value */
    out_white = 16383;          /* provisional: clipping level not yet measured */
    out_cfa = FHD_CFA_RGGB;
    out_rawc_y = 4;             /* 1824 x 774 shown as 16:9: 4/3 vertical stretch */
    fps_nom = raw4k_half_rate ? 12500 : 25000;
    session_guid = ((uint64_t)get_us_clock() << 32) ^ get_ms_clock();
    snprintf(status, sizeof(status), "1080p: starting");

    struct card_info *card = raw_card();
    struct output out = {0};
    make_file_name(card, out.base, sizeof(out.base));
    int file_ok = open_chunk(&out);
    uint64_t free_bytes = card_free_bytes(card);
    uint64_t total_written = 0;

    /* Allocate after Canon starts, as in 4K. A 1080p frame is about a fifth
     * of a 4K frame, so use four times the configured count. Then add the
     * spare SRM blocks: 38 more slots, back to back, so runs of frames go
     * to the card in one write. */
    fhd_allocate(MAX(raw4k_buffers * 4, 8));
    if (raw_srm_enabled && file_ok)
    {
        srm_grab(SRM_FHD_GRANTS);
        fhd_add_srm_slots();
    }
    if (!file_ok || fhd_ring.count < 2)
    {
        snprintf(status, sizeof(status), "1080p: %s", file_ok ? "no RAM buffers" : "file error");
        NotifyBox(4000, "RAW: %s", status);
        close_chunk(&out);
        fhd_free_all();
        return;
    }

    fhd_capture_run = 1;
    task_create("raw_fhd_cap", 0x17, 0x1000, fhd_capture_task, 0);
    uint32_t osd_start_ms = get_ms_clock(), osd_last_ms = 0;
    if (ml_only)
        NotifyBox(2000, "RAW REC (Canon video off)");

    uint32_t saved = 0, first_tick = 0;
    int failures = 0, have_first = 0;
    for (;;)
    {
        /* ML-only clip: runs until Record is pressed again (or Canon starts
         * recording after all, or Live View / 1080p25 is left). */
        int recording = raw4k_enabled &&
            (ml_only ? ml_rec_request && lv && movie_is_fhd25() && !RECORDING_H264
                     : RECORDING_H264_STARTED);
        if (!recording && fhd_capture_run)
        {
            fhd_capture_run = 0;
            for (int wait = 0; wait < 100 && fhd_capture_alive; wait++)
                msleep(10);
        }
        /* Canon wants memory: hand the spare blocks back immediately. */
        if (srm_held && srm_pending())
        {
            srm_pending_seen++;
            fhd_return_srm();
        }
        /* 1080p always streams to the card: holding frames in RAM only
         * gives a few seconds. At most a few writes per pass, so a backlog
         * that never empties (card slower than capture) cannot hide the
         * stop check above. */
        for (int batch = 0; batch < 2 && fhd_ring_queued(&fhd_ring) > 0; batch++)
        {
            int slot = fhd_ring_peek(&fhd_ring, 0);
            if (!fhd_ring.usable[slot])
            {
                /* Its SRM block was returned to Canon: the data is gone. */
                srm_abandoned++;
                fhd_ring_pop(&fhd_ring, 1);
                continue;
            }
            if (!have_first)
            {
                first_tick = fhd_ring.tick[slot];
                out_black = fhd_measure_black(fhd_ring.addr[slot]);
                have_first = 1;
            }
            int n = fhd_ring_run(&fhd_ring, FHD_RUN_MAX, FHD_STRIDE);
            int chunk = out.chunk;
            uint64_t before = out.written;
            int pending = fhd_ring_queued(&fhd_ring) - 1;
            if (free_bytes > RESERVE_BYTES + total_written + out.written + (uint64_t)n * FHD_STRIDE &&
                fhd_write_run(&out, n, saved, first_tick, pending, recording))
                saved += n;
            else
                failures += n;
            if (out.chunk != chunk)
                total_written += before;
            fhd_ring_pop(&fhd_ring, n);
        }
        snprintf(status, sizeof(status), "1080p %s: %d seen, %d saved, %d drop, %d kB/s",
                 card->type, (int)fhd_stats[0], (int)saved,
                 (int)(fhd_stats[2] + fhd_stats[3] + fhd_stats[4]), (int)write_kbps());
        /* RAW-only clip: Canon shows no REC timer, so draw our own. */
        if (ml_only && (int)(get_ms_clock() - osd_last_ms) >= 500)
        {
            osd_last_ms = get_ms_clock();
            int seconds = (int)(osd_last_ms - osd_start_ms) / 1000;
            int dropped = (int)(fhd_stats[2] + fhd_stats[3] + fhd_stats[4]);
            bmp_printf(FONT(FONT_MED, COLOR_WHITE, recording ? COLOR_RED : COLOR_BLACK), 40, 40,
                       "%s %02d:%02d  %d saved  %d dropped  %d MB/s ",
                       recording ? "RAW REC" : "SAVING ", seconds / 60, seconds % 60,
                       (int)saved, dropped, (int)(write_kbps() / 1000));
        }
        if (!fhd_capture_run && !fhd_capture_alive && fhd_ring_queued(&fhd_ring) == 0)
            break;
        msleep(5);
    }
    close_chunk(&out);
    fhd_save_logs(file_ok ? out.base : "(no file)", card, saved, failures);
    fhd_free_all();
    if (ml_only)
        redraw();               /* clear the REC timer */

    if (saved)
    {
        const char *base = out.base;
        for (const char *c = out.base; *c; c++)
            if (*c == '/')
                base = c + 1;
        snprintf(last_file, sizeof(last_file), "%s%s", base, out.chunk ? " +" : "");
    }
    snprintf(status, sizeof(status), "1080p: %d saved of %d, %d torn, %d no buf, %d kB/s",
             (int)saved, (int)fhd_stats[0], (int)fhd_stats[3], (int)fhd_stats[2], (int)write_kbps());
    NotifyBox(5000, "RAW: %s", status);
}

extern void dcache_clean(uint32_t addr, uint32_t size);
extern void icache_invalidate(uint32_t addr, uint32_t size);
#include "fhd_lj.h"

/* Canon applies the 2248x1265 ch8 size only when Live View starts, so restart
 * Live View once instead of asking for MENU twice. Limited to three restarts
 * per boot; one try until the size has been right again. */
#define LJ_LVR_MAX 3
static int lj_lvr_tried;          /* lj_lvr_count: fhd_lj.h, logged */
static uint32_t lj_lvr_since;

static int lj_lv_restart_allowed(void)
{
    return raw4k_enabled && raw_lossless && !lj_engine_dead && lv && !lv_paused &&
           movie_is_fhd25() && !RECORDING_H264 && !session_active &&
           !gui_menu_shown() && gui_state == GUISTATE_IDLE;
}

static void lj_lv_auto_restart(int now)
{
    if (!lj_lv_restart_allowed())
    {
        lj_lvr_since = 0;
        return;
    }
    if (lj_geom_ready())
    {
        lj_lvr_tried = 0;
        lj_lvr_since = 0;
        return;
    }
    if (lj_lvr_tried || lj_lvr_count >= LJ_LVR_MAX)
        return;
    /* Let Live View and the mode settle for 2 s, unless Record was pressed. */
    uint32_t t = get_ms_clock();
    if (!lj_lvr_since)
        lj_lvr_since = t ? t : 1;
    if (!now && t - lj_lvr_since < 2000)
        return;
    lj_lvr_tried = 1;
    lj_lvr_count++;
    lj_arm();
    PauseLiveView();
    msleep(300);
    ResumeLiveView();
    for (int i = 0; i < 30 && !(lv && lj_geom_ready()); i++)
        msleep(100);
    msleep(500);
    if (!(lv && lj_geom_ready()))
        NotifyBox(5000, "RAW lossless: MENU twice, then Record");
}

static void raw4k_task(void)
{
    while (task_running)
    {
        if (!ml_rec_request || (movie_is_fhd25() && lv && !RECORDING_H264))
            lj_lv_auto_restart(ml_rec_request);
        if (raw4k_enabled && RECORDING_H264_STARTED && movie_is_4k25() && raw_lv_is_enabled())
        {
            /* Every redirect test ran with ML's older 14-bit RAW tap off. */
            snprintf(status, sizeof(status), "Older RAW tap active; restart camera");
            NotifyBox(3000, "RAW: older 14-bit tap active, restart");
            while (task_running && RECORDING_H264)
                msleep(100);
        }
        else if (raw4k_enabled && ml_rec_request && movie_is_fhd25() && lv && !RECORDING_H264)
        {
            /* Record was pressed with Canon video off: RAW only, from the
             * same Live View Bayer stream (EDMAC 8 runs without recording). */
            session_active = 1;
            ml_only = 1;
            if (raw_lossless)
            {
                record_lj_session();
                set_recording_custom(CUSTOM_RECORDING_NOT_RECORDING);
            }
            else
                record_fhd_session();
            ml_only = 0;
            ml_rec_request = 0;
            session_active = 0;
        }
        else if (raw4k_enabled && RECORDING_H264_STARTED && movie_is_fhd25())
        {
            session_active = 1;
            record_fhd_session();
            session_active = 0;
            while (task_running && RECORDING_H264)
                msleep(100);
        }
        else if (raw4k_enabled && RECORDING_H264_STARTED && movie_is_4k25())
        {
            session_active = 1;
            record_session();
            session_active = 0;
            /* One session per Canon clip. */
            while (task_running && RECORDING_H264)
                msleep(100);
        }
        msleep(20);
    }
}

static MENU_UPDATE_FUNC(buffers_update)
{
    MENU_SET_HELP("%d MB of RAM. At most this many frames are held before Canon stops.",
                  raw4k_buffers * (FRAME_BYTES >> 20));
}

static char area_labels[COUNT(areas)][12];
static const char *area_choices[COUNT(areas)];

static char lj_labels[LJ_WINDOW_COUNT][12];
static const char *lj_choices[LJ_WINDOW_COUNT];

static MENU_SELECT_FUNC(resolution_select)
{
    if (session_active || ml_rec_request || !delta)
        return;
    int lossless = movie_is_fhd25() && raw_lossless;
    if (!lossless && !movie_is_4k25())
        return;
    int *setting = lossless ? lj_area_ptr : raw4k_area_ptr;
    int count = lossless ? LJ_WINDOW_COUNT : (int)COUNT(areas);
    int index = (unsigned)*setting < (unsigned)count ? *setting : 0;
    set_config_var_ptr(setting, (index + (delta > 0 ? 1 : -1) + count) % count);
}

/* Preview the next MLV without touching live encoder state. Only
 * LJ_GEOM_REC is accepted by lj_geom_ready for lossless recording. */
static int menu_geometry(int *width, int *height)
{
    if (movie_is_4k25())
    {
        int i = selected_area();
        *width = areas[i].width;
        *height = areas[i].height;
        return 1;
    }
    if (movie_is_fhd25())
    {
        const struct lj_window *w = lj_window_for(*lj_area_ptr);
        *width = raw_lossless ? w->width : FHD_WIDTH;
        *height = raw_lossless ? w->height : FHD_HEIGHT;
        return FHD_SAMPLING_X;
    }
    return 0;
}

static MENU_UPDATE_FUNC(resolution_update)
{
    int width, height;
    int sampling = menu_geometry(&width, &height);
    int lossless = sampling == FHD_SAMPLING_X && raw_lossless;
    entry->priv = lossless ? lj_area_ptr : raw4k_area_ptr;
    entry->choices = lossless ? lj_choices : area_choices;
    entry->max = lossless ? LJ_WINDOW_COUNT - 1 : sampling == 1 ? COUNT(areas) - 1 : 0;
    entry->icon_type = entry->max ? IT_DICE : IT_ALWAYS_ON;
    if (!sampling)
    {
        MENU_SET_VALUE("N/A");
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Set Canon to Full HD 25p or 4K 25p.");
        return;
    }
    MENU_SET_VALUE("%dx%d", width, height);
    if (sampling == 1)
        MENU_SET_HELP("4K 25p: full frame or centered crop. 2064x2160 is stripe-sized.");
    else if (lossless)
        MENU_SET_HELP("1080p lossless: full width or centered crop for lower data rates.");
    else
        MENU_SET_HELP("Fixed in 16-bit mode. Select lossless for other resolutions.");
}

static MENU_UPDATE_FUNC(crop_factor_update)
{
    int width, height;
    int sampling = menu_geometry(&width, &height);
    if (!sampling)
    {
        MENU_SET_VALUE("N/A");
        return;
    }
    int span = width * sampling;
    int factor = (SENSOR_WIDTH * 100 + span / 2) / span;
    int estimate = sampling == FHD_SAMPLING_X && width == FHD_WIDTH;
    MENU_SET_VALUE("%s%d.%02dx", estimate ? "~" : "", factor / 100, factor % 100);
    MENU_SET_HELP("Horizontal crop vs full sensor width, based on RAW sampling.");
}

void mlv_lite_5d4_resolution(struct menu_entry *entry, struct menu_entry *crop,
                             int *area, int *lj_area)
{
    *crop = (struct menu_entry) {
        .name = "Crop factor",
        .icon_type = IT_ALWAYS_ON,
        .update = crop_factor_update,
    };
    lj_area_ptr = lj_area;
    for (int i = 0; i < LJ_WINDOW_COUNT; i++)
    {
        snprintf(lj_labels[i], sizeof(lj_labels[i]), "%dx%d",
                 lj_windows[i].width, lj_windows[i].height);
        lj_choices[i] = lj_labels[i];
    }
    raw4k_area_ptr = area;
    for (unsigned i = 0; i < COUNT(areas); i++)
    {
        snprintf(area_labels[i], sizeof(area_labels[i]), "%dx%d",
                 areas[i].width, areas[i].height);
        area_choices[i] = area_labels[i];
    }
    *entry = (struct menu_entry) {
        .name = "Resolution",
        .priv = area,
        .max = COUNT(areas) - 1,
        .choices = area_choices,
        .select = resolution_select,
        .update = resolution_update,
    };
}

static MENU_SELECT_FUNC(rate_select)
{
    if (!session_active && !(movie_is_fhd25() && raw_lossless))
        set_config_var_ptr(priv, !raw4k_half_rate);
}

static MENU_UPDATE_FUNC(rate_update)
{
    uint32_t bytes;
    if (movie_is_4k25())
    {
        int i = selected_area();
        bytes = areas[i].width * 3 / 2 * areas[i].height;
    }
    else if (movie_is_fhd25())
    {
        if (raw_lossless)
        {
            MENU_SET_VALUE("25 fps");
            MENU_SET_HELP("1080p lossless records at 25 fps. Data rate varies.");
            return;
        }
        bytes = FHD_BYTES;
    }
    else
        return;
    MENU_SET_RINFO("%d MB/s", (int)(bytes / 1000 * (raw4k_half_rate ? 125 : 250) / 10000));
}

static MENU_UPDATE_FUNC(card_update)
{
    MENU_SET_RINFO("%s", raw_card()->type);
}

static MENU_SELECT_FUNC(lossless_select)
{
    if (session_active)
        return;
    /* Use config setter so module .cfg actually persists across reboot. */
    int was = raw_lossless;
    int next = (raw_lossless + 1) % LJ_FORMAT_COUNT;
    if (priv)
        set_config_var_ptr((int *)priv, next);
    else
        raw_lossless = next;
    if (lj_engine_dead)
        return;
    if (raw_lossless && !was && lv && movie_is_fhd25())
        lj_arm();               /* only when lossless turns on: 14 <-> 12 keeps the armed path */
    else if (!raw_lossless)
        lj_disarm();
}

static struct menu_entry raw4k_menu[] = {
    {
        .name = "Frame buffers",
        .priv = NULL,
        .min = 2,
        .max = MAX_BUFFERS,
        .update = buffers_update,
    },
    {
        .name = "Write while recording",
        .priv = NULL,
        .max = 1,
        .help = "ON: write the MLV to the card during the take.",
        .help2 = "Lossless turns this on. Card can hold the stream.",
    },
    {
        .name = "RAW card",
        .priv = NULL,
        .max = 1,
        .choices = CHOICES("Other card", "Canon's card"),
        .update = card_update,
        .help = "Other card: MLV goes to RAW4K/ on the card Canon is not recording to.",
        .help2 = "Falls back to Canon's card (DCIM) if the other slot is empty or full.",
    },
    {
        .name = "Frame rate",
        .priv = NULL,
        .max = 1,
        .choices = CHOICES("25 fps", "12.5 fps"),
        .select = rate_select,
        .update = rate_update,
        .help = "12.5 fps keeps every other Canon frame: half the data rate.",
    },
    {
        .name = "Spare memory",
        .priv = &raw_srm_enabled,
        .max = 1,
        .help = "1080p: borrow up to two 52 MB blocks Canon leaves free while recording",
        .help2 = "(38 more frames, RAM only). Given back at once if Canon asks for them.",
    },
    {
        .name = "1080p format",
        .priv = NULL,               /* set in init → CONFIG raw.5d4.lossless */
        .max = LJ_FORMAT_COUNT - 1,
        .choices = CHOICES("16-bit", "14-bit lossless", "12-bit lossless", "12-bit Navy", "10-bit Navy"),
        .select = lossless_select,
        .help = "Navy: experimental LJ92 tables, reduced precision.",
        .help2 = "MENU twice after enabling, then Record.",
    },
    {
        .name = "Sound",
        .priv = &raw_sound,
        .max = 1,
        .help = "1080p lossless: record 48 kHz mono audio into the MLV (AUDF blocks).",
        .help2 = "Off for an A/B test of frame drops without audio.",
    },
    {
        .name = "Canon video",
        .priv = &raw_canon_video,
        .max = 1,
        .choices = CHOICES("Off if same card", "Always on"),
        .help = "1080p: when the MLV would go to Canon's card, Record starts RAW only",
        .help2 = "and Canon writes no movie (both on one SD card stalls and stops Canon).",
    },
};

/* Raw GUI event code of the Live View / movie START/STOP button
 * (platform/5D4.133/gui.h: BGMT_LV = BGMT_REC = 0x1E). */
#define RAW_5D4_REC_BUTTON 0x1E

/* Called from mlv_lite's raw keypress hook (GUI task). 0 = swallow. */
int mlv_lite_5d4_keypress(unsigned int raw_param)
{
    if (raw_param != RAW_5D4_REC_BUTTON || !raw4k_enabled || (raw_canon_video && !raw_lossless))
        return 1;
    if (ml_rec_request)
    {
        ml_rec_request = 0;             /* stop the ML-only clip */
        return 0;
    }
    if (session_active && ml_only)
        return 0;                       /* still saving the last clip */
    if (!lv || !movie_is_fhd25() || RECORDING_H264 || session_active || gui_menu_shown())
        return 1;
    if (lj_engine_dead && raw_lossless)
    {
        NotifyBox(5000, "RAW lossless: restart camera");
        return 0;
    }
    if (raw_card() != get_shooting_card() && !raw_lossless)
        return 1;                       /* other card: record both, as before */
    ml_rec_request = 1;
    return 0;
}

void mlv_lite_5d4_update(struct menu_entry *entry, struct menu_display_info *info)
{
    MENU_SET_RINFO("%s", status);
    if (!movie_is_4k25() && !movie_is_fhd25())
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "5D4: set Canon movie size to 4K 25p or 1080p 25p.");
    else if (lj_engine_dead && raw_lossless)
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "RAW lossless: restart camera");
    else if (movie_is_fhd25() && raw_lossless)
    {
        if (lj_geom_ready())
        {
            if (!lj_save_raw_on)
                lj_enable_save_raw();   /* MENU clears it; turn back on once geom sticks */
            const struct lj_window *w = lj_window_for(*lj_area_ptr);
            MENU_SET_WARNING(MENU_WARN_INFO, "1080p LJ92 (%dx%d ready). Last: %s",
                             w->width, w->height, last_file[0] ? last_file : "none");
        }
        else
            MENU_SET_WARNING(MENU_WARN_INFO, "1080p lossless LJ92 (press MENU twice). Last: %s",
                             last_file[0] ? last_file : "none");
    }
    else if (movie_is_fhd25())
        MENU_SET_WARNING(MENU_WARN_INFO, "1080p 16-bit RAW. Last: %s",
                         last_file[0] ? last_file : "none");
    else
        MENU_SET_WARNING(MENU_WARN_INFO, "Press Canon's Record button. Last file: %s",
                         last_file[0] ? last_file : "none");
}

int mlv_lite_5d4_busy(void)
{
    return session_active;
}

void mlv_lite_5d4_init(volatile int *raw_video_enabled, int *buffers, int *write_live,
                       int *card_mode, int *half_rate, int *lossless)
{
#ifdef USB_LJ_MIRROR
    usbplus_lj_v1(0, NULL, 0, 0);
#endif
    raw4k_card_ptr = card_mode;
    raw4k_menu[2].priv = card_mode;
    raw4k_half_rate_ptr = half_rate;
    raw4k_menu[3].priv = half_rate;
    raw_lossless_ptr = lossless;
    raw4k_menu[5].priv = lossless;  /* "1080p format" */
    raw_video_enabled_ptr = raw_video_enabled;
    raw4k_buffers_ptr = buffers;
    raw4k_write_live_ptr = write_live;
    raw4k_menu[0].priv = buffers;
    raw4k_menu[1].priv = write_live;
    /* Do not poke save_raw at init — geom not sticky yet; wrong early enable wedged kicks. */
    if (raw_lossless && lv && movie_is_fhd25())
        lj_arm();
    task_running = 1;
    task_create("raw4k_task", 0x1c, 0x1000, raw4k_task, 0);
    menu_add("RAW video", raw4k_menu, COUNT(raw4k_menu));
}
