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
#include <tasks.h>
#include <task_utils.h>
#include <arm-mcr.h>
#include <module.h>
#include <menu.h>
#include <config.h>
#include <property.h>
#include <propvalues.h>
#include <powersave.h>
#include <fio-ml.h>
#include <raw.h>
#include <chdk-dng.h>
#include <lens.h>
#include <fps.h>
#include <string.h>
#include <exmem.h>
#include <bmp.h>
#include "mlv_lite_5d4.h"
#include "jp_recorder.h"
#include "fhd_ring.h"
#include "raw12_crop.h"
#include "hdrplus_raw12.h"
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
extern volatile int video_mode_hdr;
extern volatile int video_mode_hdr_request;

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
/* LJ92 1080p data is GBRG like 4K: greens at (0,0) and (1,1) in decoded
 * clips. */
#define FHD_CFA_GBRG 0x01000201u
static uint32_t out_cfa = 0x01000201;
static int out_rawc_y;           /* nonzero: write RAWC with this vertical/3 sampling */
static int out_lj92;             /* frames are LJ92 streams (MLVI video class flag) */
static int out_audio_ch;         /* nonzero: WAV audio (48 kHz 16-bit) with this many channels, WAVI header */
#define OUT_PITCH (out_width * out_bpp / 8)
#define OUT_BYTES (OUT_PITCH * out_height)
/* Card writes stay on 512-byte sector boundaries: uncompressed VIDF blocks
 * end on a multiple of 512 (trailing padding, as in mlv_lite), and the
 * file headers are padded with a NULL block (header_bytes). */
#define SECTOR_ALIGN(n) (((n) + 511u) & ~511u)
#define OUT_BLOCK SECTOR_ALIGN(32u + (uint32_t)OUT_BYTES)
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
    out_lj92 = out_audio_ch = 0;
}

/* Move the crop rows to the start of the buffer. Each destination row
 * starts at or before its source, so rows can be moved in order. The
 * buffer is uncached: copy whole words, never bytes (raw12_crop.h). */
static void compact_frame(uint32_t address)
{
    if (out_bpp != 12 || (out_width == WIDTH && out_height == HEIGHT))
        return;
    uint64_t started = get_us_clock();
    raw12_compact((uint8_t *)address, PITCH, out_y * PITCH + out_x * 3 / 2, OUT_PITCH, out_height);
    uint32_t elapsed = (uint32_t)(get_us_clock() - started);
    copy_us_total += elapsed;
    copy_us_max = MAX(copy_us_max, elapsed);
    copy_count++;
}

#include "clip_time.h"

/* With half rate, keep frames on even 40 ms steps from the first one. */
static int skip_frame(uint32_t tick, uint32_t first_tick)
{
    if (!raw4k_half_rate)
        return 0;
    uint32_t step = (clip_time_us(tick, first_tick) + 20000) / 40000;
    return step & 1;
}

static volatile int task_running;

/* Stops of Canon's own recording, counted in the shoot task. */
static volatile unsigned canon_stops;
void mlv_lite_5d4_poll(void)
{
    static int was;
    int now = RECORDING_H264;
    if (was && !now)
    {
        canon_stops++;
        raw_5d4_rec_stop_capture();     /* even if the recorder waits for the card */
    }
    was = now;
}

/* One session per Canon clip: wait for the end of the clip that was running
 * when the session began. Record may have been pressed again while the RAW
 * frames were still being saved. That is a new clip and gets its own session. */
static void canon_take_wait(unsigned stops)
{
    while (task_running && RECORDING_H264 && canon_stops == stops)
        msleep(100);
    if (task_running && RECORDING_H264)
        NotifyBox(3000, "RAW starts late: the last take was still being saved");
}
static volatile int session_active;
static char status[96] = "Idle";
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
#include "take_tools.h"
static uint64_t write_bytes, write_us_total, audio_block_bytes;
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
/* The USB module is optional. Card recording always works without it. */
extern void usbplus_lj_v1(unsigned, const void *, unsigned, unsigned) __attribute__((weak));
static void (*volatile mirror_target)(unsigned, const void *, unsigned, unsigned) = usbplus_lj_v1;
static void mirror_send(unsigned event, const void *source, unsigned size, unsigned gap)
{
    if (mirror_target) mirror_target(event, source, size, gap);
}
#endif

#include "../../usbplus/usb_only.h"
static struct usb_only_request usb_take;
static volatile int usb_pending;
static int usb_running, usb_success;
static unsigned usb_reason;      /* why a USB-only take failed, see record_lj_session */

static int usb_emit(unsigned event, const void *data, unsigned size, unsigned gap)
{
    return usb_running && usb_take.publish(event,data,size,gap);
}

#include "clip_info.h"

static int header_blocks_bytes(void)
{
    return sizeof(mlv_file_hdr_t) + sizeof(mlv_rawi_hdr_t) + sizeof(mlv_idnt_hdr_t) +
           (out_rawc_y ? sizeof(mlv_rawc_hdr_t) : 0) + (out_audio_ch ? sizeof(mlv_wavi_hdr_t) : 0) +
           sizeof(clip_data);
}

/* NULL block that ends the uncompressed headers on a sector boundary. */
static int header_pad_bytes(void)
{
    if (out_lj92)
        return 0;
    int used = header_blocks_bytes();
    int pad = SECTOR_ALIGN(used) - used;
    return pad < (int)sizeof(mlv_hdr_t) ? pad + 512 : pad;
}

static int write_headers(FILE *file, uint32_t frames, uint32_t audio_frames, int chunk)
{
    mlv_file_hdr_t mlvi = {0};
    set_type(&mlvi, "MLVI");
    mlvi.blockSize = sizeof(mlvi);
    memcpy(mlvi.versionString, "v2.0", 5);
    mlvi.fileGuid = session_guid;
    mlvi.fileNum = chunk;
    mlvi.fileCount = chunk + 1;         /* provisional until the clip closes */
    mlvi.fileFlags = (uint32_t)mlv_stop_flags;
    mlvi.videoClass = 1 | (out_lj92 ? MLV_VIDEO_CLASS_FLAG_LJ92 : 0);   /* RAW (+ LJ92) */
    mlvi.videoFrameCount = frames;
    mlvi.audioFrameCount = audio_frames;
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
    /* 4K and LJ92 FHD are GBRG and retain their phase through even crop offsets. */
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
        if (usb_running) return usb_emit(1, header, used, 0);
        mirror_send(1, header, used, 0);
    }
#endif
    if (usb_running || !file) return 0;
    /* Uncompressed writers only: LJ92 blocks have no fixed size. */
    static uint8_t pad[512 + sizeof(mlv_hdr_t)];
    int pad_bytes = header_pad_bytes();
    if (pad_bytes)
    {
        set_type(pad, "NULL");
        ((mlv_hdr_t *)pad)->blockSize = pad_bytes;
    }
    return FIO_WriteFile(file, &mlvi, sizeof(mlvi)) == sizeof(mlvi) &&
           FIO_WriteFile(file, &rawi, sizeof(rawi)) == sizeof(rawi) &&
           FIO_WriteFile(file, &idnt, sizeof(idnt)) == sizeof(idnt) &&
           (!out_rawc_y || FIO_WriteFile(file, &rawc, sizeof(rawc)) == sizeof(rawc)) &&
           (!out_audio_ch || FIO_WriteFile(file, &wavi, sizeof(wavi)) == sizeof(wavi)) &&
           FIO_WriteFile(file, &clip_data, sizeof(clip_data)) == sizeof(clip_data) &&
           (!pad_bytes || FIO_WriteFile(file, pad, pad_bytes) == pad_bytes);
}

static int header_bytes(void)
{
    return header_blocks_bytes() + header_pad_bytes();
}

#include "fhd_lj_decisions.h"

/* Replace the partial last block only. If repair itself fails, keep the
 * last complete boundary and leave the take in its failed state. */
static void cover_torn_block(FILE *file, uint64_t *position, uint32_t torn)
{
    if (!torn) return;
    int64_t offset = (int64_t)*position;
    int64_t seek = FIO_SeekSkipFile(file, offset, SEEK_SET);
    uint32_t cover = lj_torn_block_size(torn, offset, seek);
    if (!cover) return;
    mlv_hdr_t nul = {0};
    _Static_assert(sizeof(nul) == LJ_NULL_HEADER_BYTES, "MLV NULL header size");
    set_type(&nul, "NULL");
    nul.blockSize = cover;
    int written = FIO_WriteFile(file, &nul, sizeof(nul));
    *position += lj_torn_written(cover, written);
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
    vidf->blockSize = OUT_BLOCK;
    vidf->cropPosX = vidf->panPosX = out_x;
    vidf->cropPosY = vidf->panPosY = out_y;
    vidf->timestamp = clip_time_us(frame->tick, first_tick);
    vidf->frameNumber = number;
    int size = OUT_BLOCK;
    uint64_t started = get_us_clock();
    int wrote = FIO_WriteFile(file, vidf, size);
    uint32_t elapsed = (uint32_t)(get_us_clock() - started);
    if (timing_count < TIMING_MAX)
        timings[timing_count++] = (struct timing){
            .tick_ms = vidf->timestamp / 1000, .write_us = elapsed, .copy_us = copy_us,
            .pending = (uint16_t)MIN(MAX(pending, 0), 0xffff), .live = (uint16_t)live };
    if (wrote != size)
    {
        if (wrote > 0 && wrote < size)
            cover_torn_block(file, written, (uint32_t)wrote);
        return 0;
    }
    write_bytes += size;
    write_us_total += elapsed;
    write_us_max = MAX(write_us_max, elapsed);
    *written += size;
    return 1;
}

static void dma_clean_range(uint32_t addr, uint32_t size);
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
    /* 64 for the VIDF header and alignment, the rest for the sector padding. */
    void *allocation = fio_malloc(FRAME_BYTES + 128 + 512);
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
    /* fio_malloc hands out the uncached alias but does not touch the cache.
     * Write back dirty lines of a previous cached owner now, so a later
     * eviction cannot overwrite the header, pixels or padding after EDMAC
     * and the CPU have written them uncached (as fhd_allocate does). */
    dma_clean_range(frame - 64, FRAME_BYTES + 64 + 512);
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
    return take_kbps(write_bytes,audio_block_bytes,write_us_total);
}

/* Same decimal MB/s and tenths as Last take. Logs stay in kB/s. */
#define WRITE_RATE_MB (write_kbps()/1000u), (write_kbps()/100u%10u)
#include "take_ui.h"
#include "clip_ui.h"
#include "take_result.h"

static void save_session_log(const char *name, struct card_info *card, uint32_t saved,
                             int failures, const uint32_t stats[5], uint64_t pinned,
                             uint32_t skipped, uint32_t first_tick)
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
        clip_log(log,first_tick);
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
    uint32_t audio_frames; /* complete AUDF blocks in this piece */
    int chunk;
    int ok;
};

static void chunk_name(const struct output *out, int chunk, char *name, int size)
{
    snprintf(name, size, "%s", out->base);
    if (chunk <= 0 || chunk > 99) return;
    int len = strlen(name);
    if (len >= 2)
    {
        name[len-2] = '0' + (chunk-1)/10;
        name[len-1] = '0' + (chunk-1)%10;
    }
}

static int open_chunk(struct output *out)
{
    out->frames = out->audio_frames = 0;
    if (out->chunk > 99) return 0;
    chunk_name(out, out->chunk, out->name, sizeof(out->name));
    out->file = FIO_CreateFile(out->name);
    out->written = 0;
    out->ok = out->file && write_headers(out->file, 0, 0, out->chunk);
    if (out->ok)
        out->written = header_bytes();
    return out->ok;
}

/* Once per clip, after its last frame. A torn tail stays the last block. */
static void write_marks(struct output *out)
{
    static mlv_mark_hdr_t blocks[MARKS_MAX];
    if (!out->file || !out->ok || !(out->frames || out->audio_frames) || !mark_count)
        return;
    const int bytes = clip_mark_blocks(blocks);
    const int wrote = FIO_WriteFile(out->file, blocks, bytes);
    if (wrote != bytes)
    {
        out->ok = 0;
        if (wrote > 0 && wrote < bytes)
            cover_torn_block(out->file, &out->written, wrote);
        return;
    }
    out->written += bytes;
}

static void close_chunk(struct output *out)
{
    if (!out->file)
        return;
    /* Rewrite the header even after a short write: both counters cover only
     * complete blocks. A failed rewrite is reported, not ignored. */
    if (FIO_SeekSkipFile(out->file, 0, SEEK_SET) != 0 ||
        !write_headers(out->file, out->frames, out->audio_frames, out->chunk))
    {
        out->ok = 0;
        NotifyBox(4000, "RAW: header rewrite failed, clip may not open");
    }
    FIO_CloseFile(out->file);
    if (!out->frames && !out->audio_frames && FIO_RemoveFile(out->name) != 0)
    {
        out->ok = 0;
        NotifyBox(4000, "RAW: could not remove empty clip piece");
    }
    out->file = 0;
}

/* fileCount is byte 26 of a packed MLVI header. Every piece gets the same total. */
_Static_assert(offsetof(mlv_file_hdr_t, fileCount) == 26, "MLVI fileCount moved");
_Static_assert(offsetof(mlv_file_hdr_t, fileFlags) == 28, "MLVI fileFlags moved");
/* A new split can fail before it contains a frame. Carry the terminal
 * flags back to retained pieces when writing the final count. */
static int patch_file_counts(const struct output *out, int count)
{
    struct __attribute__((packed)) {
        uint16_t count;
        uint32_t flags;
    } final = { (uint16_t)count, (uint32_t)mlv_stop_flags };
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
            FIO_WriteFile(f, &final, sizeof(final)) != (int)sizeof(final))
            ok = 0;
        FIO_CloseFile(f);
    }
    return ok;
}

/* Final close for both uncompressed writers. An empty trailing piece is
 * removed by close_chunk. A failed rollover can leave one retained piece. */
static void finish_uncompressed(struct output *out, int *failures)
{
    write_marks(out);
    int count = out->chunk + !!out->frames;
    if (!out->ok) mlv_stop_flags |= 8;
    close_chunk(out);
    if (!out->ok) mlv_stop_flags |= 8;
    if (count > 0 && (count > 1 || !out->ok) && !patch_file_counts(out, count))
    {
        out->ok = 0;
        NotifyBox(4000, "RAW: clip count not written to every piece");
    }
    if (!out->ok && !*failures) (*failures)++;
}

/* Crop, then write one frame, starting a new chunk when this one is full. */
static int save_frame(struct output *out, const struct frame *frame, uint32_t number,
                      uint32_t first_tick, int pending, int live)
{
    if (!out->ok)
        return 0;
    if (out->written + OUT_BLOCK > FILE_LIMIT)
    {
        close_chunk(out);
        if (!out->ok) return 0;
        out->chunk++;
        if (!open_chunk(out))
        {
            out->ok = 0;
            return 0;
        }
    }
    uint32_t before = copy_us_total;
    compact_frame(frame->address);
    if (!write_frame(out->file, frame, number, first_tick, &out->written, pending, live,
                     copy_us_total - before))
    {
        /* Part of the block may be on the card: a later block would land
         * behind it and every reader would lose the block boundaries. */
        mlv_stop_flags = 8;
        out->ok = 0;
        return 0;
    }
    clip_frame(&clip,frame->tick);
    out->frames++;
    return 1;
}

#include "meter_delivery.h"
#include "record_erase.h"
#include "record_osd.h"
extern int display_is_on(void);
static int raw_meter_menu;
static struct fhd_meter meter;
enum hdrplus_mode { HDRPLUS_OFF, HDRPLUS_PHOTO, HDRPLUS_VIDEO };
static int hdrplus_mode;

/* Manual movie exposure and a manually selected ISO. Poll changes while
 * capturing and abandon only the derivative if exposure stops matching. */
static uint32_t hdrplus_exposure(void)
{
    if (shooting_mode != SHOOTMODE_M || !lens_info.raw_iso || !lens_info.raw_shutter)
        return 0;
    return ((uint32_t)lens_info.raw_iso << 16) |
           ((uint32_t)lens_info.raw_shutter << 8) | lens_info.raw_aperture;
}

static int hdrplus_filename(char *path, size_t size, const char *original, int mode)
{
    if (snprintf(path, size, "%s", original) >= (int)size)
        return 0;
    char *basename = strrchr(path, '/');
    basename = basename ? basename + 1 : path;
    char *extension = strrchr(basename, '.');
    if (*basename != 'R' || !extension || !streq(extension, ".MLV"))
        return 0;
    *basename = 'H';
    if (mode == HDRPLUS_PHOTO)
        memcpy(extension, ".DNG", sizeof(".DNG"));
    uint32_t exists;
    return FIO_GetFileSize(path, &exists) != 0;
}

static int hdrplus_photo(const char *original)
{
    struct hdrplus_input donor[3];
    unsigned count = 0;
    uint16_t *base = (void *)held[0].address;
    for (int i = 1; i < held_count && i <= (int)COUNT(donor); i++)
    {
        if (!hdrplus_consecutive(held[i-1].tick, held[i].tick))
            break;
        donor[count].pixels = (const void *)held[i].address;
        if (hdrplus_align(base, &donor[count], out_width, out_height))
            count++;
    }
    char name[64];
    if (!count || !hdrplus_filename(name, sizeof(name), original, HDRPLUS_PHOTO))
        return 0;
    struct raw_info info = raw_info;
    info.buffer = base;
    info.width = out_width;
    info.height = out_height;
    info.pitch = OUT_PITCH;
    info.frame_size = OUT_BYTES;
    info.bits_per_pixel = 12;
    info.black_level = out_black;
    info.white_level = out_white;
    info.cfa_pattern = out_cfa;
    info.active_area.x1 = info.active_area.y1 = 0;
    info.active_area.x2 = out_width;
    info.active_area.y2 = out_height;
    info.jpeg.x = info.jpeg.y = 0;
    info.jpeg.width = out_width;
    info.jpeg.height = out_height;
    info.exposure_bias[0] = 0;
    info.exposure_bias[1] = 1;
    dng_set_iso(lens_info.iso);
    dng_set_shutter(1000, get_current_shutter_reciprocal_x1000());
    dng_set_aperture(lens_info.aperture, 10);
    dng_set_focal(lens_info.focal_len, 1);
    hdrplus_merge(base, donor, count, out_width, out_height, out_white);
    uint32_t size;
    if (save_dng(name, &info) && FIO_GetFileSize(name, &size) == 0 && size > (uint32_t)info.frame_size)
        return 1;
    FIO_RemoveFile(name);
    return 0;
}

static int hdrplus_video(const char *original, uint32_t first_tick)
{
    struct hdrplus_input next[MAX_BUFFERS] = {{0}};
    int aligned = 0;
    for (int i = 0; i + 1 < held_count; i++)
    {
        if (!hdrplus_consecutive(held[i].tick, held[i+1].tick))
            continue;
        next[i].pixels = (const void *)held[i+1].address;
        if (hdrplus_align((const void *)held[i].address, &next[i], out_width, out_height))
            aligned++;
        else
            next[i].pixels = NULL;
    }
    struct output out = {0};
    if (!aligned || !hdrplus_filename(out.base, sizeof(out.base), original, HDRPLUS_VIDEO))
        return 0;
    /* A buffered take fits in one piece. Keep the source clip's settings,
     * timestamps and indices, and give the derivative its own GUID. */
    uint64_t guid = session_guid;
    session_guid ^= 1;
    if (open_chunk(&out))
    {
        for (int i = 0; i < held_count; i++)
        {
            if (next[i].pixels)
                hdrplus_merge((void *)held[i].address, &next[i], 1, out_width, out_height, out_white);
            if (!write_frame(out.file, &held[i], i, first_tick, &out.written, held_count - i - 1, 0, 0))
            {
                out.ok = 0;
                break;
            }
            out.frames++;
        }
    }
    close_chunk(&out);
    session_guid = guid;
    if (!out.ok)
        FIO_RemoveFile(out.base);
    return out.ok;
}

static uint32_t meter_time(void)
{
    return (uint32_t)get_us_clock();
}

/* The small striped map is in image coordinates, not registered to Canon LV. */
static void meter_draw(int recording)
{
    static const uint8_t colors[8] = {COLOR_BLACK, COLOR_RED, COLOR_GREEN1, COLOR_YELLOW,
                                     COLOR_BLUE, COLOR_MAGENTA, COLOR_CYAN, COLOR_WHITE};
    int show = recording && meter_fresh(&meter, meter_time());
    uint8_t *vram = bmp_vram();
    if (!vram) return;
#ifdef MODULE
    if (meter.guide>=METER_FULL_ZEBRA)
    {
        static int visible;
        static uint32_t painted;
        static unsigned width,height;
        if (hdmi_code || gui_menu_shown() || !display_is_on()) return;
        if (visible && (!show || painted!=meter.tick))
        {
            /* Retire the old marks on both layers before moving them.
             * A transparent index alone can leave stale RGB on DIGIC 6. */
            if (!rec_unmark(width,height,visible,recording)) return;
            visible=0;
        }
        if (show && !visible)
        {
            scope_paint(vram,BMPPITCH,meter.scope,meter.guide);
            visible=meter.guide;
            width=meter.scope->w; height=meter.scope->h;
            painted=meter.tick;
        }
        ml_refresh_display_needed=1;
        return;
    }
#endif
    if (show) bmp_fill(COLOR_BLACK,40,70,meter.guide ? 524 : 312,58);
    else rec_erase(40,70,meter.guide ? 524 : 312,58);
    if (show)
    {
        for (int y = 0; y < METER_H; y++)
            for (int x = 0; x < METER_W; x++)
            {
                unsigned cell = meter.cells[y][x];
                if (meter.guide == METER_PREVIEW || meter.guide == METER_BANDS)
                {
                    uint8_t ink = meter_preview_ink(cell,meter.guide == METER_BANDS);
                    uint8_t stripe = cell & 128 ? COLOR_RED : ink;
                    bmp_putpixel_fast(vram,40+2*x,70+2*y,stripe);
                    bmp_putpixel_fast(vram,41+2*x,70+2*y,ink);
                    bmp_putpixel_fast(vram,40+2*x,71+2*y,ink);
                    bmp_putpixel_fast(vram,41+2*x,71+2*y,stripe);
                    continue;
                }
                if (meter.guide == METER_PARADE)
                {
                    if (!cell) continue;
                    uint8_t ink = colors[1 << (x/16)];
                    bmp_putpixel_fast(vram,40+2*x,70+2*y,ink);
                    if (cell >= 4) bmp_putpixel_fast(vram,41+2*x,70+2*y,ink);
                    if (cell >= 12) bmp_putpixel_fast(vram,40+2*x,71+2*y,ink);
                    continue;
                }
                if (meter.guide == METER_WAVE)
                {
                    if (!cell) continue;
                    uint8_t ink = cell >= 12 ? COLOR_WHITE :
                                  cell >= 4 ? COLOR_CYAN : COLOR_GREEN1;
                    bmp_putpixel_fast(vram, 40+2*x, 70+2*y, ink);
                    bmp_putpixel_fast(vram, 41+2*x, 70+2*y, ink);
                    continue;
                }
                if (cell & 8)
                {
                    /* Single blue dot on the intervening scanline. */
                    bmp_putpixel_fast(vram, 40+2*x, 71+2*y, COLOR_BLUE);
                    continue;
                }
                uint8_t color = colors[cell & 7];
                bmp_putpixel_fast(vram, 40+2*x, 70+2*y, color);
                bmp_putpixel_fast(vram, 41+2*x, 70+2*y, color);
            }
        unsigned peak = 1;
        for (int c = 0; c < 3; c++)
            for (int i = 0; i < METER_BINS; i++)
                if (meter.bins[c][i] > peak) peak = meter.bins[c][i];
        for (int c = 0; c < 3; c++)
            for (int i = 0; i < METER_BINS; i++)
            {
                unsigned h = (meter.bins[c][i]*54u + peak-1) / peak;
                for (unsigned j = 0; j < h; j++)
                    bmp_putpixel_fast(vram, 144+3*i+c, 123-j, colors[1<<c]);
            }
        bmp_printf(FONT_SMALL, 246, 70, "R %4d\nG %4d\nB %4d",
                   meter.clipped[0], meter.clipped[1], meter.clipped[2]);
        if (meter.guide == METER_PREVIEW || meter.guide == METER_BANDS)
        {
            unsigned total=meter_preview_count(&meter);
            unsigned pct=meter_clip100(meter.clipped_quads,total);
            bmp_printf(FONT_SMALL,350,70,"%s\nClip %u.%02u%%\n%u/%u",
                meter.guide == METER_BANDS ? "G code bands" : "RAW G preview",
                pct/100,pct%100,meter.clipped_quads,total);
        }
        else if (meter.guide>=METER_LEFT && meter.guide<=METER_RIGHT)
        {
            int x=60+24*(meter.guide-METER_LEFT);
            for (int i=0;i<10;i++)
            {
                bmp_putpixel_fast(vram,x-1+i,93,COLOR_WHITE);
                bmp_putpixel_fast(vram,x-1+i,100,COLOR_WHITE);
            }
            for (int i=94;i<100;i++)
            {
                bmp_putpixel_fast(vram,x-1,i,COLOR_WHITE);
                bmp_putpixel_fast(vram,x+8,i,COLOR_WHITE);
            }
            bmp_printf(FONT_SMALL,350,70,"Spot R %5u\nG %5u B %5u\nClip %u/48",
                       meter.spot.r,meter.spot.g,meter.spot.b,meter.spot.clips);
        }
        else if (meter.guide == METER_PARADE)
            bmp_printf(FONT_SMALL,350,70,"RGB parade\nTop 16383\nBottom 0");
        else if (meter.guide == METER_WAVE)
            bmp_printf(FONT_SMALL, 350, 70, "RAW G wave\nTop 16383\nBottom 0");
        else if (meter.guide)
        {
            const struct meter_exposure *e = &meter.exposure;
            if (meter.flat_peak)
                bmp_printf(FONT_SMALL, 350, 70, "Flat peak %d", meter.flat_peak);
            else if (e->room10 == ROOM_CLIPPED)
                bmp_printf(FONT_SMALL, 350, 70, "Room CLIP");
            else if (e->room10 < 0)
                bmp_printf(FONT_SMALL, 350, 70, "Room --");
            else
                bmp_printf(FONT_SMALL, 350, 70, "EV %d.%d  ETTR %s%d/3", e->room10/10, e->room10%10,
                           meter_ettr_clicks(e->room10)>0 ? "+" : "",meter_ettr_clicks(e->room10));
            if (meter.nominal_bits)
                bmp_printf(FONT_SMALL, 350, 88, "Low %d/1296\n%d-bit nominal",
                    e->low, meter.nominal_bits);
            else if (e->black)
                bmp_printf(FONT_SMALL, 350, 88, "Low %d/1296\nOB %d +/- %d.%d",
                    e->low, e->black, e->sigma10/10, e->sigma10%10);
        }
    }
    ml_refresh_display_needed = 1;
}

static void record_session(unsigned stops)
{
    timing_count = 0;
    mlv_stop_flags = 0;
    write_bytes = write_us_total = audio_block_bytes = 0;
    write_us_max = 0;
    copy_us_max = copy_us_total = copy_count = 0;
    held_count = allocation_count = allocation_failures = 0;
    half_count[0] = half_count[1] = wrong_half_strikes = 0;
    set_geometry();
    const int requested_hdrplus = hdrplus_mode;
    const int write_live = raw4k_write_live;
    const int hdrplus = !write_live && !raw4k_half_rate ? requested_hdrplus : HDRPLUS_OFF;
    const uint32_t fixed_exposure = hdrplus ? hdrplus_exposure() : 0;
    int hdrplus_valid = fixed_exposure != 0;
    const int metering = raw_meter_menu;
    const struct meter_raster view = {PITCH,HEIGHT,out_x,out_y,out_width,out_height,12,12};
    meter.valid = 0;
    uint32_t last_meter = get_ms_clock()-500, popped = 0;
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
    clip_info_begin();
    int file_ok = open_chunk(&out);
    uint64_t total_written = 0;

    clip_begin();
    uint32_t saved = 0, first_tick = 0, skipped = 0;
    int have_first = 0, failures = 0;
    uint64_t free_bytes = card_free_bytes(card);
#define CARD_USED (total_written + out.written)

    /* Allocate after Canon starts recording: large standby allocations
     * delayed Canon's own recording start in earlier tests. */
    while (RECORDING_H264_STARTED && canon_stops == stops && raw4k_enabled && out.ok)
    {
        if (hdrplus_valid && hdrplus_exposure() != fixed_exposure)
            hdrplus_valid = 0;
        clip_poll();
        /* Fill the pool quickly at the start so early frames are not missed. */
        for (int burst = 0; burst < 4 && canon_stops == stops; burst++)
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
            int skip = skip_frame(frame.tick, first_tick);
            /* REC_USER until release. Sample before compaction, including
             * deferred writes and half-rate takes. Never meter the drain. */
            popped++;
            if (metering && meter.valid && !meter_fresh(&meter,meter_time()))
            {
                meter.valid = 0;
                meter_draw(0);
            }
            if (metering && (uint32_t)get_ms_clock()-last_meter >= 500 &&
                RECORDING_H264_STARTED && raw4k_enabled)
            {
                uint32_t stats[5];
                raw_5d4_rec_get_stats(stats);
                if (stats[1] == popped && !skip)
                {
                    last_meter = get_ms_clock();
                    meter_scan(&meter,(const volatile uint32_t *)frame.address,
                               frame.tick,meter_time,metering-1,&view);
                    meter_draw(1);
                }
            }
            if (skip)
            {
                skipped++;
                raw_5d4_rec_release(frame.index);
            }
            else if (write_live && out.ok)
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
                {
                    failures++;
                    out.ok = 0;
                }
                raw_5d4_rec_release(frame.index);
                /* A write takes a while: keep growing the pool. */
                if (out.ok && canon_stops == stops &&
                    free_bytes > RESERVE_BYTES + (uint64_t)(allocation_count + 1) * OUT_BYTES + CARD_USED)
                    allocate_one();
            }
            else if (held_count < MAX_BUFFERS)
                held[held_count++] = frame;   /* keep in RAM until Canon stops */
            else
                raw_5d4_rec_release(frame.index);
        }
        if (metering && meter.valid && !meter_fresh(&meter,meter_time()))
        {
            meter.valid = 0;
            meter_draw(0);
        }
        snprintf(status, sizeof(status), "REC %s %dx%d: %d buf, %d saved, %u.%u MB/s",
                 card->type, out_width, out_height, allocation_count, (int)saved,
                 WRITE_RATE_MB);
        msleep(10);
    }

    /* Canon stopped (or module disabled): let in-flight frames finish. */
    raw_5d4_rec_stop_capture();
    if (metering) meter_draw(0);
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
    if (held_count && !saved && (int32_t)(held[0].tick - first_tick) < 0)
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
    finish_uncompressed(&out, &failures);
    clip_info_done(out.base, saved, header_blocks_bytes());

    uint32_t stats[5];
    raw_5d4_rec_get_stats(stats);
    take_finish("4K",saved,stats[0]-stats[1],failures,TAKE_NORMAL);
    save_session_log(file_ok ? out.base : "(no file)", card, saved, failures, stats, pinned,
                     skipped, first_tick);
    uint32_t source_kbps = write_kbps();
    int hdrplus_saved = 0;
    if (requested_hdrplus && raw4k_enabled)
    {
        uint64_t room = (uint64_t)(hdrplus == HDRPLUS_VIDEO ? held_count : 1) * OUT_BLOCK;
        if (hdrplus_valid && hdrplus_exposure() == fixed_exposure && !pinned &&
            out.ok && !failures && saved == (uint32_t)held_count && held_count > 1 &&
            card_free_bytes(card) > RESERVE_BYTES + room)
        {
            snprintf(status, sizeof(status), "HDR+: processing");
            hdrplus_saved = hdrplus == HDRPLUS_PHOTO ? hdrplus_photo(out.base)
                                                     : hdrplus_video(out.base, first_tick);
        }
    }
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
    take_result(status,sizeof(status),&clip,saved,
                raw4k_half_rate ? (stats[0]+1)/2 : stats[0],source_kbps);
    if (requested_hdrplus && !pinned)
        NotifyBox(5000, hdrplus_saved ? "HDR+: %s saved (H prefix)" : "HDR+: no merged output",
                  hdrplus == HDRPLUS_PHOTO ? "photo" : "video");
    else
        NotifyBox(5000, pinned ? "RAM pinned. %s" : "%s", status);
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
#define FHD_STRIDE SECTOR_ALIGN(FHD_BYTES + FHD_SLOT_PAD)   /* 2,823,680, a multiple of 512 */
#define FHD_RUN_MAX 4                   /* frames per card write (about 11 MB) */
#define FHD_POLL_LOG 256

extern void dcache_clean(uint32_t addr, uint32_t size);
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
/* 70D pre-record uses the second REC press as the save trigger. */
enum { RAW_ARMED=3, RAW_TEST_CAPTURE=4, RAW_TEST_ENCODE=5, RAW_USB_ONLY=6 };
static int history_choice,history_trigger;
static volatile int ml_rec_request;     /* ML-only 1080p clip: set/cleared by Record */
static volatile int ml_only;            /* current session runs without Canon recording */
static volatile uint32_t srm_slot[SRM_MAX_GRANTS][2];     /* {buffer, size} from the callback */
static volatile uint32_t srm_done[SRM_MAX_GRANTS][2];     /* release callback */
static int srm_held;                    /* grants 0..srm_held-1 are ours */
static int srm_late = -1;               /* request that timed out (may still be granted) */
static int srm_pending_seen, srm_abandoned, srm_release_errors;
/* all lost frames, including those in memory that Canon took back */
#define FHD_LOST (fhd_stats[2] + fhd_stats[3] + fhd_stats[4] + srm_abandoned)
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

#include "fhd_witness.h"
static struct copy_report fhd_report;
static int fhd_witness_menu, fhd_witness;
static struct fhd_ring fhd_ring;
static void *fhd_alloc[FHD_MAX_BUFFERS];
static int fhd_alloc_count;
static volatile int fhd_capture_run, fhd_capture_alive;
static volatile int fhd_copy_slot = -1;
static volatile int fhd_copy_waiting, fhd_retiring;
static volatile uint32_t fhd_copy_started_ms;
static volatile int lj_engine_dead; /* A failed DMA handoff pins the pools until restart. */

/* Single-core DryOS. Publish the claim before the writer can withdraw
 * its grant. Never mask interrupts around a blocking Canon operation. */
static int fhd_begin_copy(void)
{
    uint32_t irq = cli();
    int slot = fhd_capture_run ? fhd_ring_claim(&fhd_ring) : -1;
    fhd_copy_slot = slot;
    sei(irq);
    return slot;
}

static int fhd_copy_pending(void)
{
    int slot = fhd_copy_slot;
    return slot >= 0 && fhd_ring.group[slot] != 0;
}

/* Reserve and copy are synchronous firmware calls. A stuck worker must
 * not trap the writer or allow a new session to reuse its storage. */
static int fhd_stalled(uint32_t now)
{
    uint32_t irq = cli();
    int stalled = fhd_copy_waiting && now - fhd_copy_started_ms >= 250 &&
                  now - fhd_copy_started_ms < 0x80000000u;
    if (stalled) fhd_capture_run = 0;
    sei(irq);
    return stalled;
}

/* periods seen, copied, missed or no free buffer, torn, DMA errors */
static volatile uint32_t fhd_stats[5];
static uint32_t fhd_bases[2];
static int fhd_base_count;
static struct { uint32_t us, shadow, live; } fhd_poll[FHD_POLL_LOG];
static int fhd_poll_count;
static uint32_t fhd_dma_us_max, fhd_dma_us_total;
static uint32_t fhd_runs, fhd_run_frames;

static int movie_is_fhd25(void)
{
    return is_movie_mode() && video_mode_resolution == 0 && video_mode_fps == 25 &&
           video_mode_hdr == 0 && video_mode_hdr_request < 0;
}

static void fhd_capture_task(void)
{
    fhd_capture_alive = 1;
    uint32_t last_done = 0, last_tick = 0, last_poll = 0;
    int left_boundary = 0;
    while (fhd_capture_run)
    {
        /* The writer can be asleep inside FIO for seconds. Respect REC
         * and a Canon start at the producer, even during a blocked write. */
        if (!ml_only && !RECORDING_H264_STARTED)
        {
            /* Companion capture follows Canon independently of card writes.
             * Keep queued buffers intact for the writer to drain. */
            fhd_capture_run = 0;
            break;
        }
        if (ml_only && (!ml_rec_request || RECORDING_H264))
        {
            ml_rec_request = 0;
            break;
        }
        if ((policy.ms || policy.threshold) && ml_rec_request==1 &&
            take_stop(&policy,policy.ms ? get_ms_clock() : 0,
                      FHD_LOST))
        {
            ml_rec_request=0;
            break;
        }
        uint32_t tick = (uint32_t)get_us_clock();
        uint32_t shadow = shamem_read(FHD_EDMAC + 8) & 0x3fffffff;
        uint32_t live = *(const volatile uint32_t *)(FHD_EDMAC + 8) & 0x3fffffff;
        if (fhd_poll_count < FHD_POLL_LOG)
            fhd_poll[fhd_poll_count++] = (typeof(fhd_poll[0])){ (uint32_t)get_us_clock(), shadow, live };

        /* Learn Canon's two buffers from the shadow register. */
        if (srm_valid_ram(shadow, FHD_BYTES) && fhd_base_count < 2 && (fhd_base_count == 0 || fhd_bases[0] != shadow))
            fhd_bases[fhd_base_count++] = shadow;

        uint32_t done = 0;
        for (int i = 0; i < fhd_base_count; i++)
            if (live >= fhd_bases[i] + FHD_LAST_ROW && live <= fhd_bases[i] + FHD_BYTES)
                done = fhd_bases[i];

        /* A long scheduling gap can hide an entire A-B-A transition.
         * A stationary cursor seen by continuous polling is still one frame. */
        if (!done || tick - last_poll >= FHD_PERIOD_US) left_boundary = 1;
        last_poll = tick;
        if (done && (done != last_done || left_boundary))
        {
            /* A missed poll can leave the same buffer at the next observed
             * boundary. Estimate lost periods at 25p, preserving half-rate phase. */
            unsigned periods = fhd_periods(last_done, done, tick - last_tick);
            if (!periods) { msleep(2); continue; }
            left_boundary = 0;
            last_done = done;
            last_tick = tick;
            fhd_stats[2] += fhd_missed(fhd_stats[0], periods, raw4k_half_rate);
            fhd_stats[0] += periods;
            /* "Frame rate: 12.5 fps" keeps every other frame (half the data
             * rate, about 35 MB/s, which slower cards can sustain). */
            if (raw4k_half_rate && !(fhd_stats[0] & 1))
            {
                msleep(2);
                continue;
            }
            /* Slots fill in ring order; if the next one is still queued the
             * card is behind and this frame is dropped. */
            if (fhd_ring_claim(&fhd_ring) < 0)
            {
                fhd_stats[2]++;
                msleep(2);
                continue;
            }
            /* Never pin a grant while waiting for a channel. Reclaim the
             * slot under the IRQ mask only once the reservation returns. */
            fhd_copy_started_ms = get_ms_clock();
            fhd_copy_waiting = 1;
            int channel = -1;
            uint64_t started = get_us_clock();
            int error = hpcopy_reserve(&channel);
            int slot = error ? -1 : fhd_begin_copy();
            if (slot < 0)
            {
                if (!error) hpcopy_release(channel);
                fhd_stats[error ? 4 : 2]++;
            }
            else
            {
                uint32_t dst = fhd_ring.addr[slot];
                int probe = fhd_witness && srm_valid_ram(done, FHD_BYTES) &&
                            srm_valid_ram(dst, FHD_BYTES) && fhd_ring.usable[slot];
                const volatile uint16_t *src = (const volatile uint16_t *)(done | 0x40000000);
                struct copy_sample before;
                if (probe) before = copy_probe(src, FHD_WIDTH, FHD_HEIGHT);
                int expired = (uint32_t)get_us_clock() - tick >= FHD_PERIOD_US;
                if (!expired && fhd_ring.usable[slot])
                    error = xdmac_copy_sync(channel, (void *)dst,
                                            (void *)(done | 0x40000000), FHD_BYTES);
                hpcopy_release(channel);
                uint32_t elapsed = (uint32_t)(get_us_clock() - started);
                fhd_dma_us_total += elapsed;
                fhd_dma_us_max = MAX(fhd_dma_us_max, elapsed);
                /* Reject an unfinished last row and any copy long enough
                 * to hide a complete pass through the other buffer. */
                uint32_t after = *(const volatile uint32_t *)(FHD_EDMAC + 8) & 0x3fffffff;
                uint32_t other = fhd_base_count == 2
                    ? fhd_bases[done == fhd_bases[0]] : shamem_read(FHD_EDMAC + 8) & 0x3fffffff;
                if (!srm_valid_ram(other, FHD_BYTES) || other == done) other = 0;
                int torn = expired || !fhd_copy_valid(done, other, after, FHD_BYTES,
                                                       (uint32_t)get_us_clock() - tick);
                if (shamem_read(FHD_EDMAC + 0x10) != FHD_GEOMETRY)
                {
                    fhd_capture_run = 0;
                    ml_rec_request = 0;
                    torn = 1;
                }
                if (probe && !error && !expired && fhd_ring.usable[slot])
                {
                    struct copy_sample post = copy_probe(src, FHD_WIDTH, FHD_HEIGHT);
                    struct copy_sample copied = copy_probe(
                        (const volatile uint16_t *)(dst | 0x40000000), FHD_WIDTH, FHD_HEIGHT);
                    copy_compare(&fhd_report, fhd_stats[0], &before, &post, &copied);
                }
                else if (fhd_witness) fhd_report.skipped++;
                if (error)
                    fhd_stats[4]++;
                else if (torn)
                    fhd_stats[3]++;
                else if (!fhd_capture_run || !fhd_ring.usable[slot])
                    fhd_stats[2]++;     /* withdrawn during the copy */
                else
                {
                    fhd_ring_commit(&fhd_ring, slot, tick);
                    fhd_stats[1]++;
                }
                fhd_copy_slot = -1;
            }
            fhd_copy_waiting = 0;
        }
        msleep(2);
    }
    fhd_capture_alive = 0;
}

/* Limit the range of each Canon cache operation. Only clean complete
 * cache lines inside our allocations, before handing them to DMA. */
static void dma_clean_range(uint32_t addr, uint32_t size)
{
    uint32_t start = addr & 0x3fffffffu;
    uint32_t end = (start + size) & ~63u;
    start = (start + 63) & ~63u;
    while (start < end)
    {
        uint32_t bytes = MIN(end - start, 256u * 1024);
        dcache_clean(start, bytes);
        start += bytes;
    }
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
        dma_clean_range(frame - FHD_SLOT_PAD, FHD_STRIDE);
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
        /* Clean previous cached owners before the first DMA. All later
         * header, meter, witness and file access uses the uncached alias. */
        dma_clean_range(base, SRM_GRANT_BYTES);
        for (uint32_t slot = (base + 63) & ~63u; slot + FHD_STRIDE <= end; slot += FHD_STRIDE)
            if (fhd_ring_add(&fhd_ring, (slot + FHD_SLOT_PAD) | 0x40000000u, i + 1))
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
    /* Only the capture task can acknowledge a completed synchronous
     * copy. Withdrawal prevents it from claiming another SRM slot. */
    if (fhd_copy_pending()) return; /* writer retries while draining */
    /* Queued frames stay in FIFO order; the writer skips withdrawn ones. */
    srm_release_all();
}

#include "fhd_settings.h"
extern volatile int video_mode_fps_x1000;
static int settings_menu;
static struct settings_trace settings;

static void settings_read(uint32_t ms)
{
    settings_note(&settings, ms, (struct fhd_settings) {
        shooting_mode, video_mode_resolution, video_mode_fps_x1000, video_mode_crop,
        af_mode, lens_info.IS, metering_mode, lens_info.raw_shutter, lens_info.raw_aperture,
        lens_info.raw_iso, lens_info.raw_iso_auto, lens_info.wb_mode, lens_info.kelvin
    });
}

static void settings_begin(void)
{
    settings.count = settings.dropped = 0;
    if (settings_menu) settings_read(0);
}

static void settings_flush(FILE *log)
{
    if (!settings.count) return;
    my_fprintf(log, "  settings_v1 count=%d dropped=%d\n", settings.count, settings.dropped);
    for (unsigned i = 0; i < settings.count; i++)
    {
        const struct settings_event *event = &settings.changes[i];
        const struct fhd_settings *s = &event->value;
        my_fprintf(log, "  cfg %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n",
                   event->ms, s->mode, s->resolution, s->fps, s->crop, s->af,
                   s->stabilizer, s->metering, s->tv, s->av, s->iso, s->auto_iso,
                   s->wb, s->kelvin);
    }
}

/* Dual-card display inspired by Asintes 7b1e4cc. Canon's free-space
 * properties can lag writes, so cap them by the session balance. */
#include "fhd_remaining.h"
static int show_remaining;

static uint64_t draw_remaining(struct remaining_window *window, struct card_info *card,
                           uint32_t now, uint32_t saved, uint64_t initial,
                           uint64_t used, int recording, int reliable)
{
    uint64_t current = 0;
    int known = get_card_free_bytes(card, &current);
    int seconds = remaining_seconds(window, now, write_bytes, saved, fps_nom,
        initial, current, used, RESERVE_BYTES + 16u*1024*1024, known && recording && reliable);
    bmp_fill(COLOR_EMPTY, 40, 12, 210, 22);
    if (recording)
    {
        if (seconds < 0)
            bmp_printf(FONT_SMALL, 40, 12, "%s left --:--", card->type);
        else
            bmp_printf(FONT_SMALL, 40, 12, "%s left ~%02d:%02d", card->type, seconds/60, seconds%60);
    }
    ml_refresh_display_needed = 1;
    uint64_t left=initial>used ? initial-used : 0;
    if (current<left) left=current;
    uint64_t reserve=RESERVE_BYTES+16u*1024*1024;
    return seconds>=0 && left>reserve ? left-reserve : 0;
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
        if (!out->ok) return 0;
        out->chunk++;
        if (!open_chunk(out))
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
        vidf->timestamp = clip_time_us(fhd_ring.tick[slot], first_tick);
        vidf->frameNumber = number + k;
    }
    void *start = (void *)(fhd_ring.addr[fhd_ring_peek(&fhd_ring, 0)] - FHD_SLOT_PAD);
    uint64_t started = get_us_clock();
    int wrote = FIO_WriteFile(out->file, start, bytes);
    uint32_t elapsed = (uint32_t)(get_us_clock() - started);
    for (int k = 0; k < n && timing_count < TIMING_MAX; k++)
        timings[timing_count++] = (struct timing){
            .tick_ms = (fhd_ring.tick[fhd_ring_peek(&fhd_ring, k)] - first_tick) / 1000,
            .write_us = elapsed / n, .copy_us = n,
            .pending = (uint16_t)MIN(MAX(pending - k, 0), 0xffff), .live = (uint16_t)live };
    int complete = n;
    if (wrote != (int)bytes)
    {
        uint32_t landed = wrote > 0 && (uint32_t)wrote < bytes ? (uint32_t)wrote : 0;
        complete = landed / FHD_STRIDE;
        out->written += (uint32_t)complete * FHD_STRIDE;
        cover_torn_block(out->file, &out->written, landed % FHD_STRIDE);
        mlv_stop_flags = 8;
        out->ok = 0;
    }
    else
    {
        write_bytes += bytes;
        write_us_total += elapsed;
        write_us_max = MAX(write_us_max, elapsed);
        out->written += bytes;
        fhd_runs++;
        fhd_run_frames += n;
    }
    out->frames += complete;
    for (int j=0;j<complete;j++) clip_frame(&clip,fhd_ring.tick[fhd_ring_peek(&fhd_ring,j)]);
    return complete;
}

static void fhd_save_logs(const char *name, struct card_info *card, uint32_t saved, int failures, uint32_t first_tick)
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
        if (fhd_witness)
            my_fprintf(log, "FHDCOPY checked=%d moved=%d mismatch=%d skipped=%d last=%d moved_mask=%x mismatch_mask=%x\n",
                fhd_report.count, fhd_report.moved, fhd_report.mismatch, fhd_report.skipped,
                fhd_report.last_event, fhd_report.moved_mask, fhd_report.mismatch_mask);
        settings_flush(log);
        clip_log(log,first_tick);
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

#include "take_review_ui.h"

static void record_fhd_session(void)
{
    if (lj_engine_dead)
    {
        NotifyBox(5000, "RAW DMA fault: restart camera");
        return;
    }
    timing_count = 0;
    mlv_stop_flags = 0;
    write_bytes = write_us_total = audio_block_bytes = 0;
    write_us_max = 0;
    fhd_alloc_count = fhd_base_count = fhd_poll_count = 0;
    fhd_ring_reset(&fhd_ring);
    fhd_bases[0] = fhd_bases[1] = 0;
    fhd_dma_us_max = fhd_dma_us_total = 0;
    fhd_witness = fhd_witness_menu;
    fhd_report = (struct copy_report){0};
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
    out_lj92 = out_audio_ch = 0;
    fps_nom = raw4k_half_rate ? 12500 : 25000;
    session_guid = ((uint64_t)get_us_clock() << 32) ^ get_ms_clock();
    snprintf(status, sizeof(status), "1080p: starting");

    struct card_info *card = raw_card();
    struct output out = {0};
    make_file_name(card, out.base, sizeof(out.base));
    clip_info_begin();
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

    policy = take_begin(ml_only && ml_rec_request==1,timer_choice,loss_choice,get_ms_clock());
    /* Like LJ92, publish only after SRM allocation needs idle state. */
    if (ml_only) set_recording_custom(CUSTOM_RECORDING_RAW);
    fhd_copy_waiting = 0;
    fhd_capture_alive = fhd_capture_run = 1;
    uint32_t task = task_create("raw_fhd_cap", 0x17, 0x1000, fhd_capture_task, 0);
    if (!task || (task & 1))
    {
        fhd_capture_alive = fhd_capture_run = 0;
        fhd_stats[4]++;
        ml_rec_request = 0;
    }
    uint32_t osd_start_ms = get_ms_clock(), osd_last_ms = 0;
    struct remaining_window remaining = { .start_ms = osd_start_ms };
    clip_begin();
    settings_begin();
    uint32_t last_settings_ms = osd_start_ms;
    const int estimate_left = ml_only && show_remaining;
    const int metering = raw_meter_menu;
    meter.valid = 0;
    uint32_t last_meter = osd_start_ms - 500;
    if (ml_only)
        REC_LINE(1,0,"REC  RAW (Canon video off)");

    uint32_t saved = 0, first_tick = 0;
    int failures = 0, have_first = 0;
    for (;;)
    {
        /* ML-only clip: runs until Record is pressed again (or Canon starts
         * recording after all, or Live View / 1080p25 is left). */
        int recording = raw4k_enabled &&
            (ml_only ? ml_rec_request && lv && movie_is_fhd25() && !RECORDING_H264
                     : RECORDING_H264_STARTED);
        if (recording) clip_poll();
        if (!recording) fhd_capture_run = 0;
        if (fhd_stalled(get_ms_clock()))
        {
            fhd_retiring = 1;
            ml_rec_request = 0;
            recording = 0;
        }
        /* Once withdrawn, finish the return even if the request clears. */
        if (srm_held && (srm_pending_seen || srm_pending()))
        {
            srm_pending_seen = 1;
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
            if (metering && recording && !pending && (!fhd_ring.group[slot] || !srm_pending()) &&
                (uint32_t)get_ms_clock() - last_meter >= 500)
            {
                last_meter = get_ms_clock();
                meter_read(&meter, (const volatile uint32_t *)fhd_ring.addr[slot],
                             fhd_ring.tick[slot], meter_time, metering-1);
            }
            int complete = 0;
            if (free_bytes <= RESERVE_BYTES + total_written + out.written + (uint64_t)n * FHD_STRIDE)
                out.ok = 0;
            else
                complete = fhd_write_run(&out, n, saved, first_tick, pending, recording);
            saved += complete;
            failures += n - complete;
            if (out.chunk != chunk)
                total_written += before;
            fhd_ring_pop(&fhd_ring, n);
        }
        if (!out.ok)
        {
            fhd_capture_run = 0;
            ml_rec_request = 0;
            recording = 0;
        }
        snprintf(status, sizeof(status), "1080p %s: %d seen, %d saved, %d drop, %u.%u MB/s",
                 card->type, (int)fhd_stats[0], (int)saved,
                 (int)FHD_LOST, WRITE_RATE_MB);
        if (settings.count && recording && (uint32_t)get_ms_clock() - last_settings_ms >= 500)
        {
            last_settings_ms = get_ms_clock();
            settings_read(last_settings_ms - osd_start_ms);
        }
        if (!ml_only && metering && (uint32_t)get_ms_clock()-osd_last_ms >= 500)
        {
            osd_last_ms = get_ms_clock();
            meter_draw(recording && !fhd_ring_queued(&fhd_ring));
        }
        /* RAW-only clip: Canon shows no REC timer, so draw our own. */
        if (ml_only && (int)(get_ms_clock() - osd_last_ms) >= 500)
        {
            osd_last_ms = get_ms_clock();
            int seconds = recording && policy.ms ? (int)take_left(&policy,osd_last_ms)
                                                : (int)((osd_last_ms-osd_start_ms)/1000);
            if (metering) meter_draw(recording && !fhd_ring_queued(&fhd_ring));
            rec_aux(estimate_left && recording);
            if (estimate_left)
                draw_remaining(&remaining, card, osd_last_ms, saved, free_bytes,
                               total_written + out.written, recording,
                               out.ok && !failures && fhd_ring_queued(&fhd_ring) <= FHD_RUN_MAX);
            int dropped = (int)FHD_LOST;
            REC_LINE(recording,0,
                       "%s %02d:%02d  %d saved  %d lost  %u.%u MB/s%s",
                       recording ? (policy.ms ? "REC left" : "REC") : "SAVING", seconds / 60, seconds % 60,
                       (int)saved, dropped, WRITE_RATE_MB, clip_marks_osd());
        }
        if (!fhd_capture_run && (!fhd_capture_alive || fhd_retiring) && !fhd_ring_queued(&fhd_ring))
            break;
        /* Like the LJ writer, drain a backlog before waiting for input. */
        if (!fhd_ring_queued(&fhd_ring)) msleep(5);
    }
    finish_uncompressed(&out, &failures);
    clip_info_done(out.base, saved, header_blocks_bytes());
    take_finish("16-bit",saved,FHD_LOST,failures,policy.reason);
    if (!fhd_retiring) fhd_save_logs(file_ok ? out.base : "(no file)", card, saved, failures, first_tick);
    if (out.frames && out.ok && !failures)
    {
        snprintf(review_name,sizeof(review_name),"%s",out.name);
        review_guid=session_guid;
        review_count=out.frames;
        review_first=saved-out.frames;
        review_header=header_bytes();
    }
    if (!fhd_retiring) fhd_free_all();
    if (ml_only) set_recording_custom(CUSTOM_RECORDING_NOT_RECORDING);
    if (metering) meter_draw(0);
    if (ml_only)
        rec_clear();

    if (saved)
    {
        const char *base = out.base;
        for (const char *c = out.base; *c; c++)
            if (*c == '/')
                base = c + 1;
        snprintf(last_file, sizeof(last_file), "%s%s", base, out.chunk ? " +" : "");
    }
    take_result(status,sizeof(status),&clip,saved,
                raw4k_half_rate ? (fhd_stats[0]+1)/2 : fhd_stats[0],write_kbps());
    if (fhd_retiring)
        snprintf(status, sizeof(status), "Copy stalled. %u saved. Waiting for DMA.", saved);
    if (ml_only) REC_LINE(0,5000,"RAW: %s",status);
    else NotifyBox(5000, "RAW: %s", status);
}

extern void icache_invalidate(uint32_t addr, uint32_t size);
#include "../../usbplus/remote.h"
/* Publish ownership and start with one store to ml_rec_request. */
#define REMOTE_TAKE_REQUEST 2
#include "clip_info_ui.h"
#include "fhd_lj.h"

/* Canon applies the 2248x1265 ch8 size only when Live View starts, so restart
 * Live View once instead of asking for MENU twice. Limited to three restarts
 * per boot; one try until the size has been right again. */
#define LJ_LVR_MAX 3
static int lj_lvr_tried;          /* lj_lvr_count: fhd_lj.h, logged */
static uint32_t lj_lvr_since;

static int lj_lv_restart_allowed(void)
{
    return raw4k_enabled && raw_lossless && !lj_engine_dead && !fhd_retiring && lv && !lv_paused &&
           movie_is_fhd25() && !RECORDING_H264 && !session_active &&
           !gui_menu_shown() && gui_state == GUISTATE_IDLE;
}

/* Only these explicit menu actions request a discard test. REC never
 * selects a discard mode. Recheck after the menu closes and at dispatch. */
static int ram_test_ready(void)
{
    return task_running && lj_lv_restart_allowed() && lj_geom_ready() &&
           raw_lossless==1 && !raw_sound && !RECORDING && !history_choice;
}
/* REC can arrive while the menu or remote task checks readiness.
 * Claim the idle slot only after all potentially blocking checks. */
static int claim_test_request(int request)
{
    uint32_t irq = cli();
    int idle = !usb_pending && !session_active && !ml_rec_request;
    if (idle)
    {
        if (request == REMOTE_TAKE_REQUEST) rp_request(1);
        ml_rec_request = request;
    }
    sei(irq);
    return idle;
}

static void ram_test_request(int request)
{
    msleep(500);
    if (!ram_test_ready() || !claim_test_request(request))
    {
        NotifyBox(3500,"RAM test: 1080p25 Canon 14, sound/PRE off");
        return;
    }
}
static void capture_bench(int delta) { (void)delta; ram_test_request(RAW_TEST_CAPTURE); }
static void encode_bench(int delta) { (void)delta; ram_test_request(RAW_TEST_ENCODE); }

/* Only the existing ML-only recorder task can start this test. Never
 * synthesize the multifunction Record key or fall through to Canon. */
ml_cbr_action mlv_lite_5d4_remote(const char *event, void *data)
{
    struct remote_raw *r = data;
    if (usb_pending || !r || !task_running || !raw_video_enabled_ptr || !raw_lossless_ptr)
        return ML_CBR_CONTINUE;
    if (r->action == TEST_STOP)
    {
        uint32_t irq = cli();
        int owned = ml_rec_request == REMOTE_TAKE_REQUEST;
        if (owned) ml_rec_request = 0;
        sei(irq);
        if (!owned) return ML_CBR_STOP;
    }
    else if (r->action != REMOTE_STATUS)
    {
        if (session_active || ml_rec_request || RECORDING || gui_menu_shown())
            return ML_CBR_STOP;
        switch (r->action)
        {
            case VERIFY_ON: case VERIFY_OFF: lj_verify_menu = r->action == VERIFY_ON; break;
            case SOUND_ON: case SOUND_OFF: raw_sound = r->action == SOUND_ON; break;
            case TEST_TAKE:
                if (raw_lossless != 1 || !lj_lv_restart_allowed() || !lj_geom_ready() ||
                    card_free_bytes(raw_card()) < 2ull * 1024 * 1024 * 1024)
                    return ML_CBR_STOP;
                if (!claim_test_request(REMOTE_TAKE_REQUEST)) return ML_CBR_STOP;
                break;
            default: return ML_CBR_STOP;
        }
    }
    r->accepted = 1;
    r->enabled = raw4k_enabled;
    r->format = raw_lossless;
    r->verify = lj_verify_menu;
    r->sound = raw_sound;
    r->pending = !!ml_rec_request;
    r->busy = session_active;
    return ML_CBR_STOP;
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

/* The recorder draws its OSD inside an active recording session. A
 * cache miss also runs the font rasterizer on this same task stack. */
#define RAW4K_STACK_BYTES 0x2000
#include "recorder_restart.h"
#include "jp_dispatch.h"

/* The recorder task owns standby. Never start DMA, allocate shooting
 * buffers or cycle Live View here. After a take we still stop channel 8
 * and disable redirection before releasing the ring. Re-arm on fresh LV. */
static void lj_standby_poll(void)
{
    if (ml_rec_request || session_active) return;
    if (!lv || lv_paused || !movie_is_fhd25() || lv_movie_select != 2 ||
        RECORDING || ml_shutdown_requested || sensor_cleaning)
    {
        lj_preview_reset();
        lj_save_raw_on = 0;
        return;
    }
    if (!lj_standby || !lj_lv_restart_allowed() || review_mode || browse_request ||
        lj_cap_alive || lj_enc_alive || srm_held || srm_late >= 0 || srm_release_errors ||
        lens_info.job_state || !lj_geom_ready() || LJ_P0[1] != LJ_SEL_REC)
    {
        lj_preview_reset();
        if (lj_save_raw_on && !ml_rec_request && !RECORDING && !lj_engine_dead &&
            !lj_cap_alive && !lj_enc_alive && !lens_info.job_state)
            lj_disable_save_raw();
        return;
    }
    uint32_t sb = lj_shadow_base();
    /* Sample preview buffer swaps, not the moving byte cursor. */
    uint32_t cur = sb ? LJ_W(sb+0x58c08) : 0;
    if (lj_save_raw_on && LJ_W(0xb7f8) != 1)
    {
        lj_save_raw_on = 0;
        lj_preview_reset();
    }
    if (!lj_preview_step(&lj_preview,sb,cur,get_ms_clock()) || lj_save_raw_on) return;
    /* Don't fight another owner or repeatedly poke a rejected enable. */
    if (LJ_W(0xb7f8) || !sb || sb != lj_shadow_base() || !LJ_W(0xd0058c08) ||
        LJ_W(sb+0x26410) != LJ_GEOM_REC || LJ_P0[1] != LJ_SEL_REC ||
        ml_rec_request || !lj_lv_restart_allowed())
        return;
    if ((uint32_t)(get_ms_clock()-lj_enabled_ms) < 400) return;
    lj_enable_save_raw();
    lj_preview_reset();
}

/* A second card is a destination, never consent to start a second
 * recorder. Only the explicitly selected uncompressed proxy uses Canon. */
static int fhd_canon_proxy(void)
{
    return raw_canon_video && !raw_lossless;
}

#ifdef USB_LJ_MIRROR
/* Reserve only a parked supervisor. Do not inject REC or alter saved presets. */
static void usb_claim(struct usb_only_request *r)
{
    if (!r || r->abi != USB_ONLY_ABI || !r->publish) return;
    unsigned irq = cli();
    if (restart_parked && restart_phase != RR_QUEUED && restart_phase != RR_STARTING &&
        task_running && !usb_pending && !session_active && !ml_rec_request)
    {
        usb_take = *r;
        usb_pending = r->accepted = 1;
    }
    sei(irq);
}

static int usb_ready(void)
{
    return restart_idle() && lj_lv_restart_allowed() && raw_lossless == LJ_CANON14 &&
           !history_choice && !fhd_retiring;
}

ml_cbr_action mlv_lite_5d4_usb(const char *event, void *data)
{
    if (usb_ready()) usb_claim(data);
    return ML_CBR_STOP;
}

static void usb_done(int ok)
{
    usb_take.publish(ok ? 4 : 5, NULL, ok ? 0 : usb_reason, 0);
    unsigned irq = cli();
    ml_rec_request = ml_only = session_active = usb_running = usb_pending = 0;
    sei(irq);
}

static void usb_record(void)
{
    usb_success = 0;
    usb_reason = 1u << 15;          /* nothing recorded */
    if (usb_ready() && lj_geom_ready())
    {
        usb_running = session_active = ml_only = 1;
        ml_rec_request = RAW_USB_ONLY;
        rp_mode = RP_DISK;
        review_reset();
        record_lj_session();
        rp_end();
        set_recording_custom(CUSTOM_RECORDING_NOT_RECORDING);
        rec_clear();
    }
    usb_done(usb_success);
}
#endif

static void raw4k_task(void)
{
    while (task_running)
    {
#ifdef USB_LJ_MIRROR
        if (usb_pending) { usb_record(); continue; }
#endif
        if (jp_dispatch()) continue;
        if (fhd_retiring)
        {
            /* No timeout is permission to free a DMA target. Reap a late
             * worker outside the take, before reusing any recorder state. */
            if (fhd_capture_alive) { msleep(20); continue; }
            fhd_free_all();
            fhd_retiring = 0;
            snprintf(status, sizeof(status), "Copy stopped. Ready.");
        }
        /* Refresh Canon composition after a timed result disappears.
         * Never request a redraw inside a take or while starting one. */
        if (rec_expire() && !ml_rec_request && !session_active && lv && !RECORDING &&
            !ml_shutdown_requested && !gui_menu_shown() && display_is_on())
            redraw();
        if (rec_osd.visible && (ml_rec_request || RECORDING_H264 || review_mode || browse_request || gui_menu_shown() || !lv))
            rec_clear();
        /* A start from a remote or Canon UI can race the ML key hook.
         * Never attach a RAW session or replay a stale request after it. */
        if (ml_rec_request && (!raw4k_enabled || !lv || !movie_is_fhd25() || RECORDING_H264))
            ml_rec_request = 0;
        if ((ml_rec_request==RAW_TEST_CAPTURE || ml_rec_request==RAW_TEST_ENCODE) && !ram_test_ready())
            ml_rec_request=0;
        if (ml_rec_request == REMOTE_TAKE_REQUEST && (!lj_lv_restart_allowed() || raw_lossless != 1))
        {
            ml_rec_request = 0;
        }
        /* A warm restart never retries geometry by cycling Live View.
         * Only a subsequent external exit ends this inhibition. */
        if (!lv && !lv_paused) restart_hold_lv = 0;
        if (!restart_hold_lv && (!ml_rec_request || (movie_is_fhd25() && lv && !RECORDING_H264)))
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
            review_reset();
            ml_only = 1;
            if (raw_lossless)
            {
                int request=ml_rec_request;
                rp_mode=request==RAW_TEST_CAPTURE ? RP_CAPTURE_ONLY :
                        request==RAW_TEST_ENCODE ? RP_ENCODE_ONLY : RP_DISK;
                if (rp_mode) rp_request(1);
                if (request) record_lj_session();
                rp_end();  /* includes cancellation and all early returns */
                set_recording_custom(CUSTOM_RECORDING_NOT_RECORDING);
            }
            else
                record_fhd_session();
            /* Includes cancellation before the first frame. */
            if (!rec_osd.timed) rec_clear();
            ml_only = 0;
            ml_rec_request = 0;
            session_active = 0;
        }
        else if (raw4k_enabled && RECORDING_H264_STARTED && movie_is_fhd25() && fhd_canon_proxy() && !lj_engine_dead)
        {
            unsigned stops = canon_stops;
            session_active = 1;
            review_reset();
            record_fhd_session();
            session_active = 0;
            canon_take_wait(stops);
        }
        else if (raw4k_enabled && RECORDING_H264_STARTED && movie_is_4k25())
        {
            unsigned stops = canon_stops;
            session_active = 1;
            review_reset();
            record_session(stops);
            session_active = 0;
            canon_take_wait(stops);
        }
        /* A grant that arrived after its request timed out belongs to no
         * take and was never a DMA target. Return it as soon as it shows
         * up, between takes: until then Canon is 52 MB short, and 1080p
         * standby and every later SRM grab stay blocked on srm_late. */
        if (srm_late >= 0 && !ml_rec_request && srm_slot[srm_late][0] != SRM_EMPTY)
        {
            srm_release(srm_late);
            srm_late = -1;
        }
        lj_standby_poll();
        if (browse_request) browse_poll();
        if (review_mode || review_drawn) review_poll();
        restart_parked = 1;
        msleep(20);
        restart_parked = 0;
        if (restart_handoff()) return; /* successor owns all recorder state */
    }
    rec_clear();
    review_reset();
}

static MENU_UPDATE_FUNC(buffers_update)
{
    MENU_SET_HELP("%d MB of RAM. At most this many frames are held before Canon stops.",
                  raw4k_buffers * (FRAME_BYTES >> 20));
}

static MENU_SELECT_FUNC(hdrplus_select)
{
    if (!session_active && !RECORDING && delta)
        hdrplus_mode = (hdrplus_mode + (delta > 0 ? 1 : 2)) % 3;
}

/* RAW+JPEG makes Canon keep a larger still buffer, leaving about 155 MB
 * of shooting memory instead of about 485 MB (HW, 2026-12-23). */
static MENU_UPDATE_FUNC(shoot_buffer_update)
{
    if (raw_5d4_shoot_mode && (((unsigned)pic_quality >> 16) & 0xff) != 0x06)
        MENU_SET_WARNING(MENU_WARN_ADVICE, "Canon photo quality has JPEG: ~330 MB less buffer. Set RAW.");
}

static MENU_UPDATE_FUNC(hdrplus_update)
{
    if (hdrplus_mode && (!movie_is_4k25() || raw4k_write_live || raw4k_half_rate))
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Use 4K25 and turn Write while recording off.");
    else if (hdrplus_mode && !hdrplus_exposure())
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Use movie M and set ISO and shutter manually.");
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
    if (entry->selected)
    {
        char space[2][16];
        for (int i = 0; i < 2; i++)
        {
            uint64_t bytes;
            if (get_card_free_bytes(get_card(i ? CARD_B : CARD_A), &bytes))
                snprintf(space[i], sizeof(space[i]), "%d MiB", (int)(bytes >> 20));
            else
                snprintf(space[i], sizeof(space[i]), "--");
        }
        MENU_SET_HELP("Free space   CF %s   SD %s", space[0], space[1]);
    }
}

static int budget_valid(void)
{
    if (!budget_to || !raw_lossless_ptr || session_active || ml_rec_request || !movie_is_fhd25() ||
        raw_lossless!=budget_from || !lj_area_ptr || raw_card()!=budget_card) return 0;
    const struct lj_window *w=lj_window_for(*lj_area_ptr);
    return budget_crop==w->width*65536u+w->height;
}
static MENU_UPDATE_FUNC(budget_show)
{
    if (!budget_valid()) { MENU_SET_VALUE("Need 50 frames"); return; }
    if (budget_to==budget_from) MENU_SET_VALUE("Keep %u-bit",lj_depth(budget_to));
    else MENU_SET_VALUE("Q: %u-bit Canon",lj_depth(budget_to));
}
static MENU_SELECT_FUNC(budget_apply)
{
    if (budget_valid() && !RECORDING && budget_to!=budget_from)
    {
        set_config_var_ptr(raw_lossless_ptr,budget_to);
        budget_to=0;
    }
}

static MENU_SELECT_FUNC(lossless_select)
{
    if (session_active || ml_rec_request || !delta)
        return;
    /* Use config setter so module .cfg actually persists across reboot. */
    int was = raw_lossless;
    int next = lj_next_format(was, delta);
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

static struct menu_entry warmup_rows[] = {
    {
        .name = "Before LJ92 take", .max = 1,
        .choices = CHOICES("OFF", "Prewrite"),
        .help = "Prewrite moves early SD stalls before capture when possible.",
        .help2 = "Adds up to 64 MiB and may delay REC by seconds. OFF skips it.",
    },
    {
        .name = "At startup", .max = 7,
        .choices = CHOICES("OFF", "16 MB", "32 MB", "64 MB", "128 MB", "256 MB", "512 MB", "1 GB"),
        .help = "Write a temporary file once when the module loads.",
    },
    MENU_EOL
};

/* Keep the indexed bindings in mlv_lite_5d4_init in sync. */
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
        .help2 = "4K only. FHD writes live independently of this setting.",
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
        .choices = CHOICES("16-bit", "14-bit lossless", "12-bit lossless", "12-bit lossless", "10-bit lossless", "14-bit lossless", "10-bit lossless"),
        .select = lossless_select,
        .help = "Canon tables. 12 and 10 bits reduce precision. 10-bit experimental.",
        .help2 = "MENU twice after enabling, then Record.",
    },
    {
        .name = "RAW standby", .priv=&lj_standby, .max=1,
        .help = "Prepare lossless RAW while 1080p25 Live View is idle.",
        .help2 = "No recording buffers held. Turn off for a cold start.",
    },
    {
        .name = "Huffman advice", .priv=&lj_table_advice, .max=1,
        .help = "Log a table estimate on Canon 14/12-bit LJ92.",
        .help2 = "Advice only. Never changes the recording table.",
    },
    {
        .name = "Card warm-up", .children = warmup_rows,
        .help = "Prewrite before LJ92 capture can reduce drops from SD stalls.",
    },
    {
        .name = "Sound",
        .priv = &raw_sound,
        .max = 2,
        .choices = CHOICES("OFF", "Mono", "Stereo"),
        .help = "1080p lossless PCM, 48 kHz. Stereo is experimental. Use a stereo mic.",
        .help2 = "After a mono take, restart before choosing Stereo.",
    },
    {
        .name = "Canon video",
        .priv = &raw_canon_video,
        .max = 1,
        .choices = CHOICES("RAW only", "16-bit + Canon"),
        .help = "1080p25 defaults to RAW only on either card. LJ92 is always RAW only.",
        .help2 = "4K requires Canon movie recording. Dual recording adds card load.",
    },
    {
        .name = "Adaptive writes", .priv=&adaptive_io, .max=2,
        .choices=CHOICES("Off","Queue depth","Ring pressure"),
        .help="Ring pressure caps batches as capture slots fill.",
        .help2="Ring pressure also applies to profiled disk takes.",
    },
    {
        .name = "LJ next take", .update=budget_show, .select_Q=budget_apply, .icon_type=IT_ACTION,
        .help="Q applies lower precision if last clip strained the card.",
        .help2="Same card and crop. 10-bit is experimental.",
    },
    {
        .name = "Pre-record",
        .priv = &history_choice, .max = 4,
        .choices = CHOICES("OFF","8 frames","16 frames","32 frames","Auto"),
        .help = "LJ92 only. REC arms, REC saves, REC stops.",
        .help2 = "Auto: up to 96 frames, 64 with sound. RAM dependent.",
    },
    {
        .name = "Pre trigger", .priv = &history_trigger, .max = 3,
        .choices = CHOICES("REC only","Motion","Focus return","Lightning"),
        .help = "LJ92 auto-save on motion, refocus or a sudden flash.",
        .help2 = "REC overrides trigger. Stop with REC after saving starts.",
    },
    {
        .name = "Profile LJ92",
        .priv = &rp_menu,
        .max = 1,
        .help = "1080p lossless. Trace first 384 frames and write batches.",
        .help2 = "Appends timing data to RAW4K.LOG after the take.",
    },
    {
        .name = "Profile batch", .priv=&rp_batch_menu, .max=4,
        .choices=CHOICES("Default","1 frame","2 frames","4 frames","6 frames"),
        .help="Profiled LJ92 takes only. Cap frames per card write.",
        .help2="Still limited by available frames, memory boundaries and 16 MiB.",
    },
    {
        .name = "Test capture RAM", .select=run_in_separate_task, .priv=capture_bench,
        .help = "10 s capture only. No clip. REC stops. Writes timing log.",
        .help2 = "1080p25, Canon 14-bit, Sound and PRE off.",
    },
    {
        .name = "Test LJ92 RAM", .select=run_in_separate_task, .priv=encode_bench,
        .help = "10 s capture + encode. Discards video. REC stops.",
        .help2 = "1080p25, Canon 14-bit, Sound and PRE off.",
    },
    {
        .name = "Log settings",
        .priv = &settings_menu,
        .max = 1,
        .help = "1080p RAW. Save exposure and mode changes to RAW4K.LOG.",
        .help2 = "Reads cached settings twice a second. Logs after the take.",
    },
    {
        .name = "Time left",
        .priv = &show_remaining,
        .max = 1,
        .help = "1080p RAW only. Estimated card time in minutes and seconds.",
        .help2 = "Based on recent frame sizes. Changes with scene and noise.",
    },
    {
        .name = "RAW histogram",
        .priv = &raw_meter_menu,
        .max = METER_FULL_PEAK+1,
        .choices = CHOICES("OFF", "RGB", "Guide", "Guide 0.1%", "Waveform",
                           "Preview", "RGB parade", "Code bands",
                           "Spot left", "Spot center", "Spot right",
                           "Wide zebra", "Wide color", "Wide peak"),
        .help = "Guide: EV room and ETTR change with 1/3 stop reserve.",
        .help2 = "Wide zebra: clipped stripes. Wide color: dots. LCD, 2 Hz.",
    },
    {
        .name = "Clip timing", .children = clip_rows, .icon_type = IT_ALWAYS_ON,
        .help = "Q for RAW cadence, frame gaps and lens change logging.",
    },
    {
        .name = "FHD review", .priv=&review_mode, .max=2,
        .choices=CHOICES("OFF","Still","Replay"),
        .help="Close menu in FHD25. Half-press exits. Q for options.",
        .help2="LJ92 all chunks or 16-bit last. Cache skips disk decode.",
        .children=(struct menu_entry[]){
            { .name="Folder", .priv=&browse_dir,.max=2,.choices=CHOICES("DCIM","A RAW4K","B RAW4K") },
            { .name="Folder page",.priv=&browse_page,.min=1,.max=128,
              .help="32 names per page. Scan after changing page." },
            { .name="Scan clips",.select_Q=b_scan,.icon_type=IT_ACTION,
              .help="Q then close menu. Lists this page of MLV names." },
            { .name="Clip",.priv=&browse_slot,.min=1,.max=32,.update=browse_label },
            { .name="Thumbnail",.select_Q=b_thumb,.icon_type=IT_ACTION,
              .help="Q then close menu for first frame and metadata." },
            { .name="Open clip",.select_Q=b_open,.icon_type=IT_ACTION,
              .help="Q then close menu. Only complete 5D4 LJ92 FHD25." },
            { .name="Previous frame",.select_Q=b_prev,.icon_type=IT_ACTION },
            { .name="Next frame",.select_Q=b_next,.icon_type=IT_ACTION },
            { .name="Replay step",.priv=&play_stride,.max=3,
              .choices=CHOICES("Every frame","Every 2","Every 4","Every 8"),
              .help="LJ92 disk replay only. Skipped frames are not decoded." },
            { .name="Replay rate",.priv=&play_rate,.max=3,
              .choices=CHOICES("5 fps","1 fps","2 fps","Fastest"),
              .help="Upper limit. Actual rate depends on decoding." },
            { .name="Still position", .priv=&review_percent, .max=100, .unit=UNIT_PERCENT },
            { .name="Seek to position",.select_Q=b_seek,.icon_type=IT_ACTION,
              .help="Q then close menu. Overrides frame stepping." },
            { .name="LJ disk preview", .priv=&play_color, .max=1,
              .choices=CHOICES("Green","Color"),
              .help="Sampled RGGB, fixed WB. Turn cache off before REC." },
            { .name="Preview EV",.priv=&play_settings.ev,.min=-2,.max=2 },
            { .name="Preview WB",.priv=&play_settings.wb,.max=3,
              .choices=CHOICES("Daylight","Tungsten","Shade","Custom") },
            { .name="Custom red",.priv=&play_settings.red,.min=-8,.max=8 },
            { .name="Custom blue",.priv=&play_settings.blue,.min=-8,.max=8 },
            { .name="Color look",.priv=&play_settings.look,.max=3,
              .choices=CHOICES("Off","Mono grain","Warm","Cool"),
              .help="Color disk preview only. Recorded data unchanged." },
            { .name="Cache LJ previews", .priv=&cache_lj, .max=1,
              .help="Before REC. Keep 16 tiny frames at 5 fps in RAM." },
            MENU_EOL
        },
    },
    {
        .name = "Audio monitor", .children = sound_rows, .icon_type = IT_ALWAYS_ON,
        .help = "Q for optional LJ92 sound levels and take diagnostics.",
    },
    {
        .name = "Slate and markers", .children = slate_rows, .icon_type = IT_ALWAYS_ON,
        .help = "Scene, shot and take numbers, good take, and markers in RAW clips.",
    },
    {
        .name = "Take controls", .children = take_rows, .icon_type = IT_ALWAYS_ON,
        .help = "Q for local RAW-only stop limits and last recording stats.",
    },
    {
        .name = "Verify RAW copy",
        .priv = &fhd_witness_menu,
        .max = 1,
        .help = "1080p 16-bit only. Compare three rows across the DMA copy.",
        .help2 = "Log source changes and sample mismatches in RAW4K.LOG.",
    },
    {
        .name = "Verify LJ92",
        .priv = &lj_verify_menu,
        .max = 1,
        .help = "Check held RAW samples and discard changed frames.",
        .help2 = "Log launch timing, samples and repeated rows to RAW4K.LOG.",
    },
    {
        .name = "HDR+ output",
        .priv = &hdrplus_mode,
        .max = HDRPLUS_VIDEO,
        .choices = CHOICES("Off", "Photo", "Video"),
        .select = hdrplus_select,
        .update = hdrplus_update,
        .help = "Merge fixed-exposure frames after a buffered 4K25 take.",
        .help2 = "Photo: a burst DNG. Video: a second MLV at the original cadence.",
    },
    {
        .name = "Extra RAW buffer", .priv = &raw_5d4_shoot_mode, .max = LJ_SHOOT_MAX_MODE,
        .choices = CHOICES("OFF", "64 MiB", "128 MiB", "256 MiB", "384 MiB", "Max"),
        .update = shoot_buffer_update,
        .help = "Buffer frames during SD stalls. Max default. OFF saves RAM.",
        .help2 = "Needs Canon photo quality RAW only. RAW+JPEG costs ~330 MB.",
    },
};

/* Raw GUI event code of the Live View / movie START/STOP button
 * (platform/5D4.133/gui.h: BGMT_LV = BGMT_REC = 0x1E). */
#define RAW_5D4_REC_BUTTON 0x1E

/* Called from mlv_lite's raw keypress hook (GUI task). 0 = swallow. */
int mlv_lite_5d4_keypress(unsigned int raw_param)
{
    if (usb_pending && raw_param == RAW_5D4_REC_BUTTON)
    {
        if (ml_rec_request == RAW_USB_ONLY) ml_rec_request = 0;
        return 0;
    }
    if (raw4k_enabled && clip_mark_key(raw_param)) return 0;
    if (raw_param != RAW_5D4_REC_BUTTON || !raw4k_enabled)
        return 1;
    uint32_t irq = cli();
    int pending = ml_rec_request;
    if (pending) ml_rec_request = pending == RAW_ARMED ? 1 : 0;
    sei(irq);
    if (pending) return 0;
    if (session_active && ml_only)
        return 0;                       /* still saving the last clip */
    if (!lv || !movie_is_fhd25() || RECORDING_H264 || session_active || gui_menu_shown())
        return 1;
    if (fhd_canon_proxy()) return 1; /* Canon can still record without RAW. */
    if (lj_engine_dead || fhd_retiring)
    {
        NotifyBox(5000, "RAW: %s", fhd_retiring ? "waiting for DMA" : "restart camera");
        return 0;
    }
    if (history_choice && !raw_lossless)
    {
        NotifyBox(3000,"PRE needs LJ92 or disable PRE");
        return 0;
    }
    if (history_choice && (timer_choice || loss_choice))
    {
        NotifyBox(3000,"PRE: disable take limits");
        return 0;
    }
    /* A remote or benchmark task may have claimed the slot during validation. */
    irq = cli();
    if (!usb_pending && !ml_rec_request && !session_active)
    {
        if (raw_lossless) rp_request(0);
        ml_rec_request = history_choice ? RAW_ARMED : 1;
    }
    sei(irq);
    return 0;
}

void mlv_lite_5d4_update(struct menu_entry *entry, struct menu_display_info *info)
{
    MENU_SET_RINFO("%s", status);
    if (!movie_is_4k25() && !movie_is_fhd25())
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "5D4: set Canon movie size to 4K 25p or 1080p 25p.");
    else if (movie_is_fhd25() && (lj_engine_dead || fhd_retiring))
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "%s", fhd_retiring ?
                         "RAW waiting for DMA" : "Restart camera for RAW");
    else if (movie_is_fhd25() && raw_lossless)
    {
        if (lj_geom_ready())
        {
            /* Standby preparation belongs to the supervisor, never a menu redraw. */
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
    return usb_pending || session_active;
}

void mlv_lite_5d4_init(volatile int *raw_video_enabled, int *buffers, int *write_live,
                       int *card_mode, int *half_rate, int *lossless, int *prewrite, int *startup_warmup)
{
#ifdef USB_LJ_MIRROR
    mirror_send(0, NULL, 0, 0);
#endif
    raw4k_card_ptr = card_mode;
    raw4k_menu[2].priv = card_mode;
    raw4k_half_rate_ptr = half_rate;
    raw4k_menu[3].priv = half_rate;
    raw_lossless_ptr = lossless;
    *lossless = lj_record_format(*lossless);
    raw4k_menu[5].priv = lossless;  /* "1080p format" */
    if (raw_5d4_shoot_mode < 0 || raw_5d4_shoot_mode > LJ_SHOOT_MAX_MODE)
        raw_5d4_shoot_mode = 0;
    lj_prewrite_ptr = prewrite;
    warmup_rows[0].priv = prewrite;
    warmup_rows[1].priv = startup_warmup;
    raw_video_enabled_ptr = raw_video_enabled;
    raw4k_buffers_ptr = buffers;
    raw4k_write_live_ptr = write_live;
    raw4k_menu[0].priv = buffers;
    raw4k_menu[1].priv = write_live;
    /* Do not poke save_raw at init — geom not sticky yet; wrong early enable wedged kicks. */
    if (raw_lossless && lv && movie_is_fhd25())
        lj_arm();
    task_running = 1;
    task_create("raw4k_task", 0x1c, RAW4K_STACK_BYTES, raw4k_task, 0);
    menu_add("RAW video", raw4k_menu, COUNT(raw4k_menu));
}
