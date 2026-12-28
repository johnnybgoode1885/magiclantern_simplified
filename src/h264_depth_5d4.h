#include "rom_guard_5d4.h"
/* 10 bits, and parts of the picture, for Canon's 1080p H.264 (5D4 1.3.3, RAM only).
 *
 * Canon's encoder start (FE3B4B24) then runs from a changed copy in RAM. It is called at the message Canon logs just
 * before its own start, which then finds the encoder started.
 * - 10 bits: depth code 1, profile High 10, CAVLC for IPB too (its CABAC cannot be decoded with 10 bits), frames in
 *   Canon's 10 bit format and room for them. The picture probably has 8 bits:
 *   the frame it is made from has rows of 3840 bytes, 8 bit 4:2:2.
 * - A part of the picture: the encoder codes from the first column and row of the unchanged 1920x1080 frame to the end
 *   of the part, and the crop fields of the stream (in the movie header, Canon keeps them nowhere else) hide what is
 *   left of the part and above it. The movie header gets the size too.
 * The full size with 8 bits changes nothing: no hook, no write.
 */
#include "mjpeg_heights.h"
#include "mmu_utils.h"
#include "h264_reloc_5d4.h"

/* the first is Canon's. The others are in the middle; the free columns and rows must divide by 4 */
struct h264_cut { uint16_t w, h; };
static const struct h264_cut h264_cuts[] = {
    { 1920, 1080 }, { 1920, 960 }, { 1920, 800 }, { 1440, 1080 }, { 1088, 1080 }, { 1600, 900 }, { 1280, 720 },
};
#define H264_CUTS ((int) (sizeof(h264_cuts) / sizeof(h264_cuts[0])))

static CONFIG_INT("movie.depth", movie_depth, 8);       /* 8 or 10 */
static CONFIG_INT("movie.h264.cut", movie_cut, 0);      /* one of h264_cuts */

#define H264_RAM(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define H264_ROM_CODE 0xFE3B2000        /* where h264_code comes from */
static int h264_ram(uint32_t a) { return a >= 0x4000 && a < 0x1f000000 && !(a & 3); }

static uint32_t h264_ctx;                               /* the encoder of a clip with a part of the picture, or 0 */
static struct h264_cut h264_now;
static uint8_t h264_sps[64] __attribute__((aligned(32)));       /* length and stream description, as Canon keeps them */
static volatile uint32_t h264_count[2];                 /* headers changed, description not as expected */

static void h264_put_code(const struct h264_cut * cut, int deep)
{
    static const uint16_t change[][2] = {               /* offset, replacement for 10 bits */
        { 0x0F0C, 0xF04F }, { 0x0F0E, 0x7080 }, { 0x100A, 0xB040 }, { 0x1130, 0x4648 },
        { 0x1262, 0x226E }, { 0x24F4, 0x7140 }, { 0x28EE, 0x010A },
    };
    volatile uint16_t * code = (volatile uint16_t *) h264_code;
    for (int i = 0; i < (int) (sizeof(change) / sizeof(change[0])); i++)
        code[change[i][0] / 2] = deep ? change[i][1] :
            *(const volatile uint16_t *)(uintptr_t)(H264_ROM_CODE + change[i][0]);
    for (int i = 0; i < 2; i++)                         /* movw r0, #width; movw r0, #height */
    {
        uint32_t v = i ? (1080 + cut->h) / 2 : (1920 + cut->w) / 2, at = (i ? 0x1140 : 0x113A) / 2;
        code[at] = 0xF240 | (v >> 11 & 1) << 10 | v >> 12;
        code[at + 1] = (v >> 8 & 7) << 12 | (v & 0xFF);
    }
    dcache_clean((uint32_t) h264_code, sizeof(h264_code));
    icache_invalidate((uint32_t) h264_code, sizeof(h264_code));
}

/* bits of the description, without the 03 that keeps 00 00 0x out of it */
struct h264_bits { uint8_t b[64]; int at, end; };
static uint32_t h264_get(struct h264_bits * s, int n)
{
    uint32_t v = 0;
    for (; n--; s->at++)
        v = v << 1 | (s->at < s->end ? s->b[s->at / 8] >> (7 - s->at % 8) & 1 : 0);
    return v;
}
static uint32_t h264_get_ue(struct h264_bits * s)
{
    int n = 0;
    while (n < 24 && s->at < s->end && !h264_get(s, 1))
        n++;
    return (1u << n) - 1 + h264_get(s, n);
}
static void h264_put(struct h264_bits * s, uint32_t v, int n)
{
    for (; n--; s->at++)
        if (s->at < (int) sizeof(s->b) * 8 && (v >> n & 1))
            s->b[s->at / 8] |= 0x80 >> s->at % 8;
}
static void h264_put_ue(struct h264_bits * s, uint32_t v)
{
    int n = 0;
    while ((v + 1) >> (n + 1))
        n++;
    h264_put(s, 0, n);
    h264_put(s, v + 1, n + 1);
}

/* Canon's description (big endian length, then the bytes) with more columns and rows left out, to h264_sps */
static int h264_describe(const uint8_t * from, int left, int top)
{
    static struct h264_bits in, out;
    int len = from[0] << 8 | from[1], n = 0, zeros = 0;
    if (len < 12 || len > 48 || (from[2] & 31) != 7 || (from[3] != 100 && from[3] != 110))
        return 0;
    memset(&in, 0, sizeof(in));
    memset(&out, 0, sizeof(out));
    for (int i = 0; i < len; i++)
    {
        uint8_t c = from[2 + i];
        if (zeros >= 2 && c == 3) { zeros = 0; continue; }
        zeros = c ? 0 : zeros + 1;
        in.b[n++] = c;
    }
    in.end = n * 8;
    while (in.end && !(in.b[(in.end - 1) / 8] >> (7 - (in.end - 1) % 8) & 1))
        in.end--;                                       /* up to the stop bit */
    in.at = 32;
    h264_get_ue(&in);                                   /* number */
    if (h264_get_ue(&in) != 1)                          /* 4:2:0 */
        return 0;
    h264_get_ue(&in); h264_get_ue(&in);                 /* depths */
    uint32_t lists = h264_get(&in, 2);                  /* lossless; scaling lists, all 8 empty in Canon's */
    if (lists > 1 || (lists && h264_get(&in, 8)))
        return 0;
    h264_get_ue(&in);
    if (h264_get_ue(&in))                               /* kind of picture order */
        return 0;
    h264_get_ue(&in);
    h264_get_ue(&in); h264_get(&in, 1);                 /* reference frames */
    uint32_t w = (h264_get_ue(&in) + 1) * 16, h = (h264_get_ue(&in) + 1) * 16;
    if (h264_get(&in, 2) >> 1 != 1)                     /* whole frames */
        return 0;
    int head = in.at;
    uint32_t c[4] = { 0, 0, 0, 0 };                     /* left, right, top, bottom, in steps of 2 */
    if (h264_get(&in, 1))
        for (int i = 0; i < 4; i++)
            c[i] = h264_get_ue(&in);
    if (c[0] || c[2] || w - 2 * c[1] != (uint32_t) left + h264_now.w || h - 2 * c[3] != (uint32_t) top + h264_now.h || in.at >= in.end)
        return 0;
    c[0] = left / 2;
    c[2] = top / 2;
    int tail = in.at;
    for (in.at = 0; in.at < head; )
        h264_put(&out, h264_get(&in, 1), 1);
    h264_put(&out, 1, 1);
    for (int i = 0; i < 4; i++)
        h264_put_ue(&out, c[i]);
    for (in.at = tail; in.at < in.end; )
        h264_put(&out, h264_get(&in, 1), 1);
    n = 2;
    zeros = 0;
    for (int i = 0; i < (out.at + 7) / 8; i++)
    {
        if (zeros >= 2 && out.b[i] <= 3) { h264_sps[n++] = 3; zeros = 0; }
        zeros = out.b[i] ? 0 : zeros + 1;
        h264_sps[n++] = out.b[i];
        if (n > (int) sizeof(h264_sps) - 2)
            return 0;
    }
    h264_sps[0] = 0;
    h264_sps[1] = n - 2;
    dcache_clean((uint32_t) h264_sps, sizeof(h264_sps));
    return 1;
}

/* the header of the file being written: Canon makes it when the clip, or its next file, begins */
static void h264_header()
{
    uint32_t m = H264_RAM(0xEEF4), info = h264_ram(m) ? H264_RAM(m + 0xA4) : 0;
    if (!h264_ram(info) || H264_RAM(m + 0x1DC) != 0x31637661)           /* avc1 */
        return;
    if (H264_RAM(info + 0x14) != 1920 || H264_RAM(info + 0x18) != 1080 || H264_RAM(m + 0x1CC) != 1920 || H264_RAM(m + 0x1D0) != 1080)
        return;
    uint32_t sps = H264_RAM(m + 0x1C0);
    if (sps != (uint32_t) h264_sps)
    {
        if (sps < 0x4000 || sps >= 0x80000000 || H264_RAM(info + 0x48) != sps
            || !h264_describe((const uint8_t *) (uintptr_t) sps, (1920 - h264_now.w) / 2, (1080 - h264_now.h) / 2))
        {
            h264_count[1]++;                            /* not there yet: the next frame tries again */
            return;
        }
        H264_RAM(m + 0x1C0) = (uint32_t) h264_sps;
    }
    H264_RAM(info + 0x48) = (uint32_t) h264_sps;
    H264_RAM(m + 0x1CC) = H264_RAM(info + 0x14) = h264_now.w;
    H264_RAM(m + 0x1D0) = H264_RAM(info + 0x18) = h264_now.h;
    h264_count[0]++;
}

static void h264_filter(uint32_t lr, uint32_t fmt, uint32_t r5)
{
    if (lr == 0xFE3B4B4B)                               /* Canon is about to start its encoder */
    {
        uint32_t c = H264_RAM(0xEF28);
        const struct h264_cut * cut = &h264_cuts[movie_cut > 0 && movie_cut < H264_CUTS ? movie_cut : 0];
        h264_ctx = 0;
        if ((movie_depth != 10 && cut == h264_cuts) || !h264_ram(c) || H264_RAM(c + 0x310) || H264_RAM(c + 0xF08) || H264_RAM(c + 0xF10) == 4)
            return;                                     /* started already, not 1920x1080, or MJPG */
        h264_count[0] = h264_count[1] = 0;
        h264_now = *cut;
        h264_put_code(cut, movie_depth == 10);
        if (cut != h264_cuts)
            h264_ctx = c;
        ((void (*)(void)) ((uintptr_t) h264_code + H264_CODE_ENTRY + 1))();
    }
    else if (lr == 0xFE3B561D && h264_ctx && h264_ctx == H264_RAM(0xEF28))      /* ENCDRWRAP_StartEncode */
        h264_header();
}

static int h264_rom_good()
{
    return ML5D4_CHECK(0xfe3b4b24, 0xd92d47feu) &&
           ML5D4_CHECK(0xfe3b2f0c, 0x18b19555u) &&
           ML5D4_CHECK(0xfe3b5618, 0x2de317d8u);
}

#ifndef H264_TEST
static void h264_depth_task(void * unused)
{
    int on = 0;
    while (1)
    {
        msleep(300);
        movie_depth = 8;        /* 10 was a choice in earlier versions: 10 bit files with an 8 bit picture */
        int want = (movie_depth == 10 || movie_cut) && is_movie_mode();
        if (want == on || RECORDING)
            continue;
        if (!want)
        {
            dm5d4_remove(h264_filter);
            on = 0;
        }
        else if (h264_rom_good() && h264_relocate((const void *)H264_ROM_CODE, H264_ROM_CODE))
            on = dm5d4_add(h264_filter) == 0;           /* later, when a USB probe has the place */
    }
}
TASK_CREATE("h264_depth", h264_depth_task, 0, 0x1c, 0x1000);
#endif
