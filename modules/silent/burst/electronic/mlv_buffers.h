#include "raw.h"
#include "lens.h"
#include "fps.h"
#include "../../../raw_video/mlv_rec/mlv.h"
struct memSuite;
struct memChunk;
extern struct memSuite *shoot_malloc_suite(size_t);
extern void shoot_free_suite(struct memSuite *);
extern struct memChunk *GetFirstChunkFromSuite(struct memSuite *);
extern struct memChunk *GetNextMemoryChunk(struct memSuite *, struct memChunk *);
extern int GetSizeOfMemoryChunk(struct memChunk *);
extern void *GetMemoryAddressOfMemoryChunk(struct memChunk *);
#define CPTR(a) ((void *)(uintptr_t)(a))
#define T4(s) {s[0], s[1], s[2], s[3]}
enum
{
    CTOP = 46,
    CHEAD = 4096,
    CBINY = 1
};
#define CSTEP ((pitch * rows + 64 + 511) & ~511u)
#define HFREE ((144u + 4104 + 2 * WIDE_D) * 14 / 8) /* first byte after the picture columns of a row */
#define HJOIN 1024u /* nothing is cut in place, so a frame may lie across the header */
#define FRAME_US (LVS * LCLK * 20u / (KHZ / 50u))
_Static_assert(HFREE + 16 + 64 <= WLONG * 14 / 8, "whole sensor burst");
static struct memSuite *suite;
static uint32_t clip_n, room[2];
/* Adjacent photo buffers may have a 16-byte heap header between them.
 * Save it before capture and keep it outside the active image. */
enum
{
    HMAX = 16
};
static uint32_t hdr[HMAX], hkeep[HMAX][4], hnum;
static uint32_t anum;            /* pieces of memory without a gap */
static int header_ok(uint32_t x) /* no header under picture columns of a frame at x */
{
    for (unsigned i = 0; i < hnum; i++)
        if (hdr[i] + 16 > x && hdr[i] < x + pitch * rows)
        {
            uint32_t c = (hdr[i] - x) % pitch;
            if (c < HFREE || c + 16 > pitch)
                return 0; /* whole rows are kept: only the 88 filler columns at the end of a row may hold it
                           */
        }
    return 1;
}
static void headers_back(void)
{
    for (unsigned i = 0; i < hnum; i++)
        for (unsigned j = 0; j < 4; j++)
            W32(hdr[i] + 4 * j) = hkeep[i][j];
    WIDE_SYNC();
}
static void find_room(void)
{
    uint32_t a = 0, end = 0;
    cnum[0] = cnum[1] = hnum = anum = 0;
    for (struct memChunk *k = GetFirstChunkFromSuite(suite);; k = GetNextMemoryChunk(suite, k))
    {
        uint32_t b = k ? (uint32_t)(uintptr_t)GetMemoryAddressOfMemoryChunk(k) | 0x40000000 : 0,
                 n = k ? (uint32_t)GetSizeOfMemoryChunk(k) : 0;
        if (k && b == end)
        {
            end += n;
            continue;
        } /* chunks that touch are one */
        if (k && end && b == end + 16 && hnum < HMAX && !(end & 3) && end - a >= HJOIN)
        {
            hdr[hnum] = end;
            for (unsigned j = 0; j < 4; j++)
                hkeep[hnum][j] = W32(end + 4 * j);
            hnum++;
            end = b + n;
            continue;
        }
        if (a < end && anum < HMAX)
            anum++;
        while (a < end)
        { /* cut at the middle of the memory */
            uint32_t bank = a & 0x20000000, stop = end < 0x5ff00000 + bank ? end : 0x5ff00000 + bank,
                     x = a < 0x40010000 + bank ? 0x40010000 + bank : a;
            unsigned h = bank ? 1 : 0;
            x = (x + 511) & ~511u;
            for (; x < stop && stop - x >= CSTEP && cnum[h] < CMAX; x += CSTEP)
            {
                while (!header_ok(x) && x < stop)
                    x += 512;
                if (x >= stop || stop - x < CSTEP)
                    break;
                cfr[h][cnum[h]++] = x;
            }
            room[h] += stop > a ? stop - a : 0;
            a = end > 0x60000000 && !bank ? 0x60000000 : end;
        }
        if (!k)
            break;
        a = b;
        end = b + n;
    }
}
static void times_back(void)
{
    chead = 2;
    WIDE_SYNC();
    for (uint32_t w = us(); chead && us() - w < 500000;)
        msleep(5);
}
static uint32_t nguid, nfiles,
    nlens_us; /* the same in every file of a series, number of this file, real exposure */
static uint32_t clip_header(uint8_t *b)
{
    /* values of ML's RAW video for this camera */
    static const int32_t matrix[18] = {6446,  10000, -366,  10000, -864,  10000, -4436, 10000, 12204,
                                       10000, 2513,  10000, -952,  10000, 2496,  10000, 6348,  10000};
    uint8_t *p = b;
    /* Whole rows as the sensor input gives them: 144 dark columns, 6696 picture columns, 88 filler; 46 dark
     * rows on top. The picture is the active area. */
    mlv_file_hdr_t file = {.fileMagic = T4("MLVI"),
                           .blockSize = sizeof(file),
                           .versionString = "v2.0",
                           .fileGuid = us(),
                           .fileCount = 1,
                           .videoClass = 1,
                           .videoFrameCount = clip_n,
                           .sourceFpsNom = KHZ * 1000u / (LVS * LCLK / 1000u),
                           .sourceFpsDenom = 1000};
    memcpy(p, &file, sizeof(file));
    p += sizeof(file);
    ((mlv_file_hdr_t *)(void *)b)->fileGuid = nguid;
    ((mlv_file_hdr_t *)(void *)b)->fileNum = nfiles;
    ((mlv_file_hdr_t *)(void *)b)->fileCount = 0;
    int32_t raw[40] = {1,
                       0,
                       TROWS_,
                       WLONG,
                       WLONG * 14 / 8,
                       WLONG * 14 / 8 * TROWS_,
                       14,
                       2048,
                       16383,
                       144,
                       CTOP,
                       4104 + 2 * WIDE_D,
                       TROWS_ - CTOP,
                       CTOP,
                       144,
                       TROWS_,
                       144 + 4104 + 2 * WIDE_D,
                       0,
                       1,
                       0x02010100,
                       21};
    memcpy(raw + 21, matrix, sizeof(matrix));
    raw[39] = 1100;
    struct
    {
        mlv_hdr_t h;
        uint16_t w, hh;
    } __attribute__((packed)) rawi = {{T4("RAWI"), 180, 1}, WLONG, TROWS_};
    memcpy(p, &rawi, 20);
    memcpy(p + 20, raw, 160);
    p += 180;
    struct
    {
        mlv_hdr_t h;
        uint16_t v[4];
        uint8_t bin[4];
        int16_t off[2];
    } __attribute__((packed)) rawc = {{T4("RAWC"), 32, 2}, {6720, 4480, 100, 0}, {1, 0, CBINY, 0}, {0, 0}};
    memcpy(p, &rawc, 32);
    p += 32;
    mlv_idnt_hdr_t idnt = {
        .blockType = T4("IDNT"), .blockSize = sizeof(idnt), .timestamp = 3, .cameraModel = camera_model_id};
    memcpy(idnt.cameraName, camera_model, 32);
    memcpy(idnt.cameraSerial, camera_serial, 32);
    memcpy(p, &idnt, sizeof(idnt));
    p += sizeof(idnt);
    mlv_expo_hdr_t expo = {.blockType = T4("EXPO"),
                           .blockSize = sizeof(expo),
                           .timestamp = 4,
                           .isoMode = !lens_info.iso,
                           .isoValue = lens_info.iso ? lens_info.iso : lens_info.iso_auto,
                           .isoAnalog = lens_info.iso_analog_raw,
                           .digitalGain = lens_info.iso_digital_ev};
    int x1000 = get_current_shutter_reciprocal_x1000();
    if (x1000 > 0)
        expo.shutterValue = 1000000000u / x1000;
    expo.shutterValue = nlens_us;
    memcpy(p, &expo, sizeof(expo));
    p += sizeof(expo);
    mlv_wbal_hdr_t wbal = {.blockType = T4("WBAL"),
                           .blockSize = sizeof(wbal),
                           .timestamp = 5,
                           .wb_mode = lens_info.wb_mode,
                           .kelvin = lens_info.kelvin,
                           .wbgain_r = lens_info.WBGain_R,
                           .wbgain_g = lens_info.WBGain_G,
                           .wbgain_b = lens_info.WBGain_B,
                           .wbs_gm = lens_info.wbs_gm,
                           .wbs_ba = lens_info.wbs_ba};
    memcpy(p, &wbal, sizeof(wbal));
    p += sizeof(wbal);
    mlv_lens_hdr_t lens = {.blockType = T4("LENS"),
                           .blockSize = sizeof(lens),
                           .timestamp = 6,
                           .focalLength = lens_info.focal_len,
                           .focalDist = lens_info.focus_dist,
                           .aperture = lens_info.aperture * 10,
                           .lensID = lens_info.lens_id};
    memcpy(lens.lensName, lens_info.name, sizeof(lens.lensName));
    memcpy(p, &lens, sizeof(lens));
    p += sizeof(lens);
    mlv_hdr_t pad = {T4("NULL"), CHEAD - (p - b), 6};
    memcpy(p, &pad, sizeof(pad));
    return CHEAD;
}
#include "card_writer.h"
