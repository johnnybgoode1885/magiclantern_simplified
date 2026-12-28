/* Movie rec quality as a list (5D4 1.3.3): codec, bit depth, size, destination, frame rate, compression,
 * crop factor, aspect ratio and bandwidth. Each row opens Canon's list, the sizes a page of their own.
 *
 * Canon's sizes come from the tables of its Movie rec. size screen and are set with the call that its OK
 * button makes, so that screen is not needed. The recorder module owns the RAW sizes. They are looked up by
 * name in its Resolution entry, so a size this module does not have is not shown.
 *
 * A choice is used at once, but not before the last one has settled: size_task() does that. */

#include "menu_moviecard_5d4.h"
#define MU_CORE
#include "movie_usb_5d4.h"
#include "h264_depth_5d4.h"
#include "mjpeg_heights.h"

struct canon_size { uint32_t kind[4], size, rate, gop, info; };
_Static_assert(sizeof(struct canon_size) == 32, "Canon size table");
struct canon_sizes { uint32_t system, mp4, p24, hfr; const struct canon_size * table; uint32_t other[3]; };
_Static_assert(sizeof(struct canon_sizes) == 32, "Canon size tables");
#define CANON_SIZE_TABLES ((const struct canon_sizes *) 0xFEEB49E8)
#define canon_video_system()            FN(0xFE4AEC8E)(5)
#define canon_24p()                     FN(0xFE4B14A4)()
#define canon_hfr_set(on)               FN(0xFE4B14AA)(on)
#define canon_hfr()                     FN(0xFE4B14BA)()
#define canon_movie_block(b)            FN(0xFE4B147A)(b)
#define canon_kind_block(kind, b)       FN(0xFE5F5452)(kind, b)
#define canon_set_kind(kind, mp4)       FN(0xFE5F5AD6)(kind, canon_video_system(), mp4, canon_24p(), 0)   /* as FE6870D0 does */
#define KIND_4K25   6           /* PAL; NTSC has no 25 fps */
#define KIND_FHD25A 17
#define KIND_FHD25B 18
#define SIZE_PLACES 12          /* in one table */
#define PLACE_HFR   (2 * SIZE_PLACES)           /* High Frame Rate, a setting of its own at Canon */
#define PLACES      (PLACE_HFR + 1)             /* MOV, MP4, High Frame Rate */
#define CUTS        8                           /* the places again for each size of mjpeg_heights.h (4K MJPG) or part of h264_depth_5d4.h (1080p H.264); the first is Canon's */
_Static_assert(CUTS >= sizeof(h264_cuts) / sizeof(h264_cuts[0]), "parts");
#define PLACE_CUT(place) ((place) / PLACES)

enum { SIZE_4K, SIZE_FHD, SIZE_HFR };           /* what Canon must be set to */
struct raw_size { uint16_t w, h; uint8_t mode, format, merged; };
/* format: value of "1080p format", or 12 / 14 bits as fixed by the size */
static const struct raw_size raw_sizes[] = {
    /* parts of the 4K picture, and the plain 1080p format */
    { 4104, 2166, SIZE_4K, 12, 0 }, { 4096, 2160, SIZE_4K, 12, 0 }, { 2560, 1440, SIZE_4K, 12, 0 }, { 2064, 2160, SIZE_4K, 12, 0 },
    { 1920, 1080, SIZE_4K, 12, 0 }, { 1280, 720, SIZE_4K, 12, 0 }, { 1824, 774, SIZE_FHD, 16, 0 },
    /* every pixel */
    { 6656, 2000, SIZE_4K, 14, 0 }, { 6144, 2128, SIZE_4K, 14, 0 }, { 5760, 2128, SIZE_4K, 14, 0 }, { 5120, 2128, SIZE_4K, 14, 0 },
    { 4608, 2128, SIZE_4K, 14, 0 }, { 4096, 2128, SIZE_4K, 14, 0 }, { 3840, 2128, SIZE_4K, 14, 0 }, { 3072, 2128, SIZE_4K, 14, 0 },
    { 2560, 1440, SIZE_4K, 14, 0 }, { 1920, 1088, SIZE_4K, 14, 0 },
    /* two rows merged, and open gate */
    { 6656, 2000, SIZE_4K, 14, 1 }, { 6656, 1872, SIZE_4K, 14, 1 }, { 5120, 2128, SIZE_4K, 14, 1 }, { 4096, 2128, SIZE_4K, 14, 1 },
    { 3840, 2128, SIZE_4K, 14, 1 }, { 2240, 4464, SIZE_HFR, 14, 0 }, { 2240, 3780, SIZE_HFR, 14, 0 }, { 2240, 2812, SIZE_HFR, 14, 0 },
    /* the whole sensor, every pixel, to a computer */
    { 6656, 4472, SIZE_4K, 14, 0 },
    { 6656, 2232, SIZE_4K, 14, 0 }, { 6656, 2232, SIZE_4K, 14, 1 },
    /* 1080p lossless: one column for each depth */
    { 2232, 1261, SIZE_FHD, 14, 0 }, { 1920, 1080, SIZE_FHD, 14, 0 }, { 1280, 720, SIZE_FHD, 14, 0 }, { 2232, 936, SIZE_FHD, 14, 0 },
    { 2232, 1261, SIZE_FHD, 12, 0 }, { 1920, 1080, SIZE_FHD, 12, 0 }, { 1280, 720, SIZE_FHD, 12, 0 }, { 2232, 936, SIZE_FHD, 12, 0 },
    { 2232, 1261, SIZE_FHD, 10, 0 }, { 1920, 1080, SIZE_FHD, 10, 0 }, { 1280, 720, SIZE_FHD, 10, 0 }, { 2232, 936, SIZE_FHD, 10, 0 },
};
static char * menu_get_str_value_from_script_do(const char * name, const char * entry_name, struct menu_display_info * info);

/* the sizes with every third column of the whole width are named by the shape of the picture */
static const char * size_shape(const struct raw_size * s)
{
    return s->mode != SIZE_HFR ? 0 : s->h == 4464 ? "3:2" : s->h == 3780 ? "16:9" : "2.39:1";
}

/* Canon's table for the video system and 24.00p that are set now */
static const struct canon_size * size_canon(int place)
{
    static const struct canon_size none;
    uint32_t system = canon_video_system(), p24 = canon_24p();
    place %= PLACES;
    for (int i = 0; i < 10 && place < PLACE_HFR; i++)
    {
        const struct canon_sizes * t = &CANON_SIZE_TABLES[i];
        if ((t->system == 2 || t->system == system) && t->mp4 == (uint32_t) place / SIZE_PLACES && t->p24 == p24 && !t->hfr)
            return t->table + place % SIZE_PLACES;
    }
    return &none;
}

/* 1080p H.264: h264_depth_5d4.h can record a part of it, and 10 bits */
static int size_has_parts(const struct canon_size * c) { return c->size && c->size != 1 && c->gop != 0x21B; }

/* the place of what Canon is set to, or -1 (time-lapse movies and such) */
static int size_canon_now()
{
    if (canon_hfr())
        return PLACE_HFR;
    uint32_t now[8] = { 0 }, b[8];
    canon_movie_block(now);
    for (int i = 0; i < PLACE_HFR; i++)
    {
        const struct canon_size * c = size_canon(i);
        if (!c->size || now[6] != (uint32_t) i / SIZE_PLACES)
            continue;
        memset(b, 0, sizeof(b));
        canon_kind_block(c->kind[0], b);
        if (b[0] == now[0] && b[1] == now[1] && b[2] == now[2] && b[4] == now[4] && b[5] == now[5] && b[7] == now[7])    /* 7: Light */
        {
            if (size_has_parts(c))
                return i + (movie_cut > 0 && movie_cut < H264_CUTS ? movie_cut : 0) * PLACES;
            for (int k = 1; c->gop == 0x21B && k < MIN(CUTS, mjpeg_size_count()); k++)
            {
                int w, h, w0, h0;
                mjpeg_size_get(&w, &h);
                if (mjpeg_size_at(k, &w0, &h0) == 0 && w == w0 && h == h0)
                    return i + k * PLACES;
            }
            return i;
        }
    }
    return -1;
}

/* the MOV size that the recorder needs */
static int size_canon_place(int mode)
{
    for (int i = 0; i < SIZE_PLACES; i++)
    {
        const struct canon_size * c = size_canon(i);
        if (c->size && (mode == SIZE_4K ? c->kind[0] == KIND_4K25 : c->kind[0] == KIND_FHD25A || c->kind[0] == KIND_FHD25B))
            return i;
    }
    return -1;
}

/* ---- the recorder's entries ---- */

static int size_slow(const struct raw_size * s) { return s->h == 4472; }
static int size_usb_only(const struct raw_size * s) { return s->h == 4472 || s->h == 2232; }

static void size_name(const struct raw_size * s, char * out, int n)
{
    snprintf(out, n, "%dx%d%s", s->w, s->h, size_slow(s) ? " slow" : s->merged ? " M" : "");
}

/* place in the recorder's present list of sizes, or -1. Two sizes have the same name in it
 * twice (2560x1440 of the 4K picture, and of every pixel): those with 14 bits come last. */
static int size_find(struct menu_entry * entry, const struct raw_size * s, int count)
{
    char name[16], wide[24] = "";
    size_name(s, name, sizeof(name));
    if (size_shape(s))
        snprintf(wide, sizeof(wide), "Full width %s", size_shape(s));
    int found = -1;
    for (int i = 0; entry->choices && i < count; i++)
        if (entry->choices[i] && (streq(entry->choices[i], name) || (wide[0] && streq(entry->choices[i], wide))))
        {
            found = i;
            if (s->format == 12)
                break;
        }
    return found;
}

#define SIZE_4K_CHOICES 6                       /* parts of the 4K picture, before the others */

static int size_known(const struct raw_size * s)
{
    struct menu_entry * entry = entry_find_by_name("RAW video", "Resolution");
    if (!entry)
        return 0;
    if (size_canon_place(s->mode == SIZE_FHD ? SIZE_FHD : SIZE_4K) < 0)
        return 0;                               /* not with this video system or container */
    if (s->mode == SIZE_FHD || s->format == 12)
        return 1;
    /* every pixel and open gate: only a recorder that has them. In the 1080p 16-bit format its list has one entry. */
    int count = entry->max + 1;
    return count > 1 ? size_find(entry, s, count) >= (s->w == 2560 ? 2 : 0) && count > SIZE_4K_CHOICES + 4 : entry_find_by_name("RAW video", "RAW card") && size_find(entry, s, SIZE_4K_CHOICES + 18) >= 0;
}

/* the format's label starts with its bits; several values share a label */
static int size_format_bits(struct menu_entry * e)
{
    int v = e && e->priv ? *(int *) e->priv : -1;
    if (v < 0 || v > e->max || !e->choices)
        return 0;
    return (e->choices[v][0] - '0') * 10 + e->choices[v][1] - '0';
}

/* the RAW size in use, or -1 */
static int size_current(int locked)
{
    if (menu_get_value_from_script("Movie", "RAW video") != 1)
        return -1;
    int fhd = is_movie_mode() && video_mode_resolution == 0 && video_mode_fps == 25;
    static struct menu_display_info info;
    /* brings its list up to date */
    (locked ? menu_get_str_value_from_script_do : menu_get_str_value_from_script)("RAW video", "Resolution", &info);
    struct menu_entry * entry = entry_find_by_name("RAW video", "Resolution");
    if (!entry || !entry->priv || !entry->choices)
        return -1;
    int bits = size_format_bits(entry_find_by_name("RAW video", "1080p format"));
    int at = *(int *) entry->priv;
    for (int i = 0; i < COUNT(raw_sizes); i++)
    {
        const struct raw_size * s = &raw_sizes[i];
        if (s->mode == SIZE_FHD)
        {
            if (fhd && bits == s->format && (bits == 16 || size_find(entry, s, 4) == at))
                return i;
        }
        else if (!(fhd && (bits == 16 || s->format == 12)) && size_find(entry, s, entry->max + 1) == at && (s->format == 14) == (at >= (fhd ? 4 : SIZE_4K_CHOICES)))
            return i;
    }
    return -1;
}

/* ---- what is chosen ---- */

enum { CODEC_ALLI, CODEC_IPB, CODEC_MJPG, CODEC_RAW, CODECS };
enum { DEST_SD, DEST_CF, DEST_BOTH, DEST_USB };
enum { COMP_OFF, COMP_ON, COMP_HUFFMAN };
#define CANON_CHOICE(place) (-1 - (place))      /* a choice is a RAW size, or below 0 one of Canon's places */
#define CANON_PLACE(choice) (-1 - (choice))

static struct { int codec, comp, depth, choice, half, dest, deep, canon_table; } sel;        /* depth in bits; half: every second RAW frame; deep: 10 bits for H.264 */
static int sel_other;                           /* the camera is set to something that is not in the lists */
static int raw_last = -1, raw_last_half;        /* for the way back to RAW */

/* tenths; the sizes are put in the nearest */
static const uint8_t crop_factor[] = { 10, 11, 12, 13, 15, 16, 18, 22, 26, 33, 35, 53 };

static int size_canon_codec(int place)
{
    if (place == PLACE_HFR)
        return canon_24p() || !size_canon(0)->size ? -1 : CODEC_ALLI;
    const struct canon_size * c = size_canon(place);
    if (PLACE_CUT(place) && PLACE_CUT(place) >= (c->gop == 0x21B ? mjpeg_size_count() : size_has_parts(c) ? H264_CUTS : 0))
        return -1;
    return !c->size ? -1 : c->gop == 0x21B ? CODEC_MJPG : c->gop == 0x215 ? CODEC_ALLI : CODEC_IPB;
}

/* from the whole sensor, always lossless; Canon's modes are only the start of it */
static int size_is_full(const struct raw_size * s) { return s->format == 14 && s->mode != SIZE_FHD; }

/* what is in the file: the sizes of every pixel have 12-bit steps, only the full width ones have 14 (measured by the RAW recorder's thread) */
static int size_depth(const struct raw_size * s) { return s->mode == SIZE_4K && s->format == 14 ? 12 : s->format; }

/* the sizes from Canon's own 4K picture and the 16-bit format are stored as they are */
static int size_packed(const struct raw_size * s) { return s->mode == SIZE_FHD ? s->format != 16 : s->format != 12; }

/* the recorder can leave out every second frame when it does not compress */
static int size_can_half(int choice) { return choice >= 0 && !size_packed(&raw_sizes[choice]); }

/* the RAW recorder's own Huffman tables: its setting is 0 for the smaller one of both, 1 for Canon's. A recorder without them has no such setting */
static struct menu_entry * size_table_entry()
{
    struct menu_entry * e = entry_find_by_name("RAW video", "Huffman table");
    return e && e->priv && e->select ? e : 0;
}

/* how much smaller the clips are at most, in per cent, at ISO 800; 0: only Canon's table for this size. The recorder's own functions, from
 * module.c; they count its sizes after the ones from Canon's picture */
void * raw_table_has, * raw_table_saves;
static int size_table_saves(int choice)
{
    if (choice < 0 || !size_is_full(&raw_sizes[choice]) || !size_table_entry() || !raw_table_has || !raw_table_saves)
        return 0;
    struct menu_entry * entry = entry_find_by_name("RAW video", "Resolution");
    int first = is_movie_mode() && video_mode_resolution == 0 && video_mode_fps == 25 ? 4 : SIZE_4K_CHOICES;
    int mode = entry ? size_find(entry, &raw_sizes[choice], entry->max + 1) - first : -1;
    return mode < 0 || !((int (*)(unsigned)) raw_table_has)(mode) ? 0 : ((int (*)(unsigned)) raw_table_saves)(mode);
}

static int size_codec(int choice) { return choice >= 0 ? CODEC_RAW : size_canon_codec(CANON_PLACE(choice)); }

static void size_pixels(int choice, int * w, int * h)
{
    int place = CANON_PLACE(choice), hfr = place == PLACE_HFR, uhd = choice < 0 && !hfr && size_canon(place)->size == 1;
    const struct h264_cut * part = &h264_cuts[choice < 0 && !hfr && PLACE_CUT(place) < H264_CUTS ? PLACE_CUT(place) : 0];
    if (uhd)
    {
        mjpeg_size_at(PLACE_CUT(place), w, h);
        return;
    }
    *w = choice >= 0 ? raw_sizes[choice].w : hfr ? 1280 : part->w;
    *h = choice >= 0 ? raw_sizes[choice].h : hfr ? 720 : part->h;
}

/* the part of the sensor's width, in tenths: 6720 columns, and 1080p and the full width sizes use every third */
static int size_crop(int choice)
{
    int w, h, best = 0;
    size_pixels(choice, &w, &h);
    int span = choice < 0 ? w > 1920 ? w : CANON_PLACE(choice) == PLACE_HFR ? 6720 : w * 7 / 2 : raw_sizes[choice].mode == SIZE_4K ? w : 3 * w;
    int factor = (67200 + span / 2) / span;
    for (int i = 1; i < COUNT(crop_factor); i++)
        if (ABS(crop_factor[i] - factor) < ABS(crop_factor[best] - factor))
            best = i;
    return crop_factor[best];
}

/* the shape of the picture as it is meant to be seen, in hundredths */
static int size_aspect(int choice)
{
    int w, h;
    size_pixels(choice, &w, &h);
    if (choice >= 0 && raw_sizes[choice].mode == SIZE_HFR)
        w *= 3;
    int r = (100 * w + h / 2) / h;
    static const uint8_t usual[] = { 100, 133, 150, 178, 190, 239 };
    for (int i = 0; i < COUNT(usual); i++)
        if (ABS(r - usual[i]) * 100 <= 3 * usual[i])    /* a few rows more or less are the same shape */
            return usual[i];
    return r;
}

static void size_aspect_text(int r, char * out, int n)
{
    const char * name = r == 100 ? "1:1" : r == 133 ? "4:3" : r == 150 ? "3:2" : r == 178 ? "16:9" : 0;
    if (name)
        snprintf(out, n, "%s", name);
    else
        snprintf(out, n, "%d.%02d:1", r / 100, r % 100);
}

/* hundredths of a frame a second */
static int size_fps(int choice, int half)
{
    static const uint16_t rate[] = { 5994, 5000, 2997, 2500, 2400, 2398 };
    int place = CANON_PLACE(choice);
    if (choice < 0)
        return place == PLACE_HFR ? canon_video_system() == 1 ? 10000 : 11988 : rate[COERCE((int) size_canon(place)->rate, 3, 8) - 3];
    const struct raw_size * s = &raw_sizes[choice];
    return (size_slow(s) ? 1135 : size_is_full(s) ? 2398 : 2500) >> half;
}

static void size_fps_text(int fps, char * out, int n)
{
    if (fps % 100 == 0)
        snprintf(out, n, "%d", fps / 100);
    else if (fps % 10 == 0)
        snprintf(out, n, "%d.%d", fps / 100, fps / 10 % 10);
    else
        snprintf(out, n, "%d.%02d", fps / 100, fps % 100);
}

/* H.264 from the 1080p picture */
static int size_can_deep(int choice)
{
    return choice < 0 && CANON_PLACE(choice) != PLACE_HFR && size_has_parts(size_canon(CANON_PLACE(choice)));
}

static void size_text(int choice, char * out, int n)
{
    int w, h, place = CANON_PLACE(choice);
    size_pixels(choice, &w, &h);
    if (choice >= 0 && size_shape(&raw_sizes[choice]))
        snprintf(out, n, "Full width %s", size_shape(&raw_sizes[choice]));
    else
        snprintf(out, n, "%dx%d%s", w, h, choice >= 0 ? raw_sizes[choice].merged ? " M" : ""
            : PLACE_CUT(place) && w > 1920 ? size_fps(choice, 0) == 2500 ? "" : " test"     /* recorded with this core at 25 (3840 too: MJPEG thread, 2026-12-27), not at the others */
             : place == PLACE_HFR || place % PLACES < SIZE_PLACES ? "" : size_canon(place)->gop == 0x217 ? " Lite" : " MP4");
}

/* only the frame rate differs */
static int size_same(int a, int b)
{
    if (a >= 0 || b >= 0)
        return a == b;
    const struct canon_size * x = size_canon(CANON_PLACE(a)), * y = size_canon(CANON_PLACE(b));
    return a == b || (PLACE_CUT(CANON_PLACE(a)) == PLACE_CUT(CANON_PLACE(b)) && CANON_PLACE(a) != PLACE_HFR && CANON_PLACE(b) != PLACE_HFR && x->size == y->size && x->gop == y->gop
        && CANON_PLACE(a) % PLACES / SIZE_PLACES == CANON_PLACE(b) % PLACES / SIZE_PLACES);
}

static int size_exists(int choice)
{
    return choice >= 0 ? size_known(&raw_sizes[choice]) : size_canon_codec(CANON_PLACE(choice)) >= 0;
}

/* everything there is, Canon's first: a choice for i, or the end */
#define SIZE_ALL            (CUTS * PLACES + COUNT(raw_sizes))
#define SIZE_NTH(i)         ((i) < CUTS * PLACES ? CANON_CHOICE(i) : (i) - CUTS * PLACES)

/* fits the codec, and for RAW the bits and the compression that are chosen */
static int size_fits(int choice)
{
    if (!size_exists(choice) || size_codec(choice) != sel.codec)
        return 0;
    return choice < 0 || (size_depth(&raw_sizes[choice]) == sel.depth && size_packed(&raw_sizes[choice]) == sel.comp);
}

static int size_has_codec(int codec)
{
    for (int i = 0; i < SIZE_ALL; i++)
        if (size_exists(SIZE_NTH(i)) && size_codec(SIZE_NTH(i)) == codec)
            return 1;
    return 0;
}

static int size_has_format(int depth, int comp)
{
    for (int i = 0; i < COUNT(raw_sizes); i++)
        if ((!depth || size_depth(&raw_sizes[i]) == depth) && (comp < 0 || size_packed(&raw_sizes[i]) == comp) && size_known(&raw_sizes[i]))
            return 1;
    return 0;
}

/* RAW goes to a computer only with the lossless sizes from the whole sensor, most of them 12 bit: is there one? */
static int size_usb_raw()
{
    for (int i = 0; i < COUNT(raw_sizes); i++)
        if (size_is_full(&raw_sizes[i]) && size_depth(&raw_sizes[i]) == 12 && size_exists(i))
            return 1;
    return 0;
}

static int size_has_card(int dest)
{
    uint64_t bytes;
    return get_card_free_bytes(get_card(dest == DEST_CF ? CARD_A : CARD_B), &bytes);
}

static int size_canon_card() { return streq(get_shooting_card()->type, "CF") ? DEST_CF : DEST_SD; }

/* the card for ALL-I, IPB and MJPG: the one chosen here, or Canon's */
static int size_movie_card()
{
    if (movie_card == 3)
        return DEST_USB;
    int dest = movie_card == 1 ? DEST_CF : DEST_SD;
    return movie_card && size_has_card(dest) && movie_card_hook() ? dest : size_canon_card();
}

static int size_has_dest(int choice, int dest)
{
    if (choice < 0)
        return dest == DEST_USB || dest == size_canon_card() || (dest < DEST_BOTH && size_has_card(dest) && movie_card_hook());
    if (size_usb_only(&raw_sizes[choice]))
        return dest == DEST_USB;
    if (dest == DEST_USB)
        return size_is_full(&raw_sizes[choice]);
    if (dest == DEST_BOTH)
        return size_is_full(&raw_sizes[choice]) && size_has_card(DEST_SD) && size_has_card(DEST_CF);
    return size_has_card(dest);
}

/* ---- bandwidth and length, in kB a second. RAW depends on the picture, so these are typical ---- */

/* Estimate throughput from measured card and USB write speeds. */
static int size_speed(int choice, int dest)
{
    static const int speed[4] = { 60000, 120000, 173000, 350000 };
    /* the SD card gets more when the camera does not work on a 4K picture */
    return dest == DEST_SD && (choice < 0 || raw_sizes[choice].mode == SIZE_FHD) ? 72000 : speed[dest];
}

static const char * const dest_names[] = { "SD", "CF", "SD+CF", "USB" };
static const char * const codec_names[] = { "ALL-I", "IPB", "MJPG", "RAW" };

static int size_rate(int choice, int half)
{
    if (choice < 0)
    {
        const struct canon_size * c = size_canon(CANON_PLACE(choice));
        int w, h;
        size_pixels(choice, &w, &h);
        int fast = c->rate == 3 || c->rate == 4;        /* 59.94 and 50 */
        return CANON_PLACE(choice) == PLACE_HFR ? 20000 : c->gop == 0x21B ? 62500 * (w / 16) / 256 * h / 2160 : c->gop == 0x215 ? fast ? 22500 : 11250 : c->gop == 0x217 ? 1500 : fast ? 7500 : 3750;
    }
    const struct raw_size * s = &raw_sizes[choice];
    /* tenths of a bit for each pixel: 1080p lossless, sizes from the whole sensor, not compressed */
    int bits = s->format == 16 ? 160 : s->mode == SIZE_4K && s->format == 12 ? 120 : s->mode != SIZE_FHD ? 75 : s->format == 14 ? 100 : s->format == 12 ? 70 : 53;
    return (int) ((uint64_t) s->w * s->h * bits * size_fps(choice, 0) / 8000000) >> half;
}

/* seconds that fit, or -1 when a computer takes it */
static int size_seconds()
{
    uint64_t sum = 0, bytes;
    if (sel.dest == DEST_USB)
        return -1;
    if (sel.dest != DEST_CF && get_card_free_bytes(get_card(CARD_B), &bytes))
        sum += bytes;
    if (sel.dest != DEST_SD && get_card_free_bytes(get_card(CARD_A), &bytes))
        sum += bytes;
    int t = (int) (sum / 1000 / size_rate(sel.choice, sel.half));
    return sel.choice < 0 && menu_get_value_from_script("Movie", "Long movies") != 1 ? MIN(t, 29 * 60 + 59) : t;
}

static int size_too_fast() { return size_rate(sel.choice, sel.half) > size_speed(sel.choice, sel.dest); }

/* ---- choosing: what does not go with the new choice moves to the nearest that does ---- */

static enum { FIT_ANY, FIT_CROP, FIT_ASPECT, FIT_USB } fit_by;
static int fit_value;

static void size_nearest()
{
    int keep = sel.choice, half = sel.half, best = 0, best_score = -1, kw, kh;
    size_pixels(keep, &kw, &kh);
    for (int i = 0; i < SIZE_ALL; i++)
    {
        int c = SIZE_NTH(i), w, h;
        if (!size_fits(c) || (fit_by == FIT_CROP && size_crop(c) != fit_value) || (fit_by == FIT_ASPECT && size_aspect(c) != fit_value)
            || (fit_by == FIT_USB && !size_has_dest(c, DEST_USB)))
            continue;
        size_pixels(c, &w, &h);
        int score = ABS(w - kw) + ABS(h - kh) + 50 * ABS(size_crop(c) - size_crop(keep)) + ABS(size_fps(c, 0) - size_fps(keep, 0)) / 10;
        if (c < 0)                              /* High Frame Rate, MP4 and Light only when they are meant */
            score += (CANON_PLACE(c) == PLACE_HFR ? 5000 : 0) + (PLACE_CUT(CANON_PLACE(c)) ? 1500 : 0) + (c == keep ? 0 : 1)
                + (CANON_PLACE(c) % PLACES >= SIZE_PLACES ? 20 : 0) + (size_canon(CANON_PLACE(c))->gop == 0x217 ? 20 : 0);
        else
            score += 2 * (c != keep) + raw_sizes[c].merged;
        if (c == keep)
            score = 0;
        if (best_score < 0 || score < best_score)
        {
            best = c;
            best_score = score;
        }
    }
    if (best_score < 0)
        return;
    sel.choice = best;
    sel.half = half && size_can_half(best);
    for (int i = 0; i < 4 && !size_has_dest(best, sel.dest); i++)
        if (size_has_dest(best, i))
            sel.dest = i;
}

/* the bit depth and the compression go together: changed is the one that stays */
static void size_fit_format(int comp_stays)
{
    static const uint8_t depths[] = { 14, 12, 16, 10 };
    if (sel.codec != CODEC_RAW || size_has_format(sel.depth, sel.comp))
        return;
    if (!comp_stays && size_has_format(sel.depth, !sel.comp))
    {
        sel.comp = !sel.comp;
        return;
    }
    for (int i = 0; i < COUNT(depths); i++)
        if (size_has_format(depths[i], sel.comp))
        {
            sel.depth = depths[i];
            return;
        }
}

/* what the settings are now; with menu_sem taken */
static volatile int size_busy;
static void size_load()
{
    if (size_busy)
        return;                                 /* still on the way to what was chosen */
    int raw = size_current(1), place = size_canon_now();
    int canon = size_canon_card();
    sel_other = raw < 0 && (place < 0 || menu_get_value_from_script("Movie", "RAW video") == 1);
    if (raw >= 0)
    {
        const struct raw_size * s = &raw_sizes[raw];
        static struct menu_display_info info;
        menu_get_str_value_from_script_do("RAW video", "RAW card", &info);     /* its choices follow the size */
        struct menu_entry * card = entry_find_by_name("RAW video", "RAW card"), * half = entry_find_by_name("RAW video", "Frame rate");
        int v = card && card->priv ? *(int *) card->priv : 0;
        static const uint8_t places[] = { DEST_BOTH, DEST_CF, DEST_SD, DEST_USB };
        sel.codec = CODEC_RAW;
        sel.comp = size_packed(s);
        struct menu_entry * table = size_table_entry();
        sel.canon_table = table && *(int *) table->priv == 1;
        sel.depth = size_depth(s);
        sel.choice = raw;
        sel.half = size_can_half(raw) && half && half->priv && *(int *) half->priv;
        sel.dest = size_usb_only(s) ? DEST_USB : size_is_full(s) ? places[v & 3] : v ? canon : canon == DEST_SD ? DEST_CF : DEST_SD;
        raw_last = raw;
        raw_last_half = sel.half;
        return;
    }
    if (!sel.depth)
    {
        sel.depth = 12;
        sel.comp = COMP_ON;
    }
    for (int i = 0; place < 0 && i < PLACE_HFR; i++)
        if (size_canon_codec(i) >= 0)
            place = i;
    if (place < 0)
        place = 0;
    sel.choice = CANON_CHOICE(place);
    sel.codec = MAX(size_canon_codec(place), 0);
    sel.half = 0;
    sel.dest = size_movie_card();
    sel.deep = 0;       /* no 10 bits for H.264: the files get them, the picture does not (tested 2026-12-27) */
}

/* ---- the rows ---- */

enum { Q_CODEC, Q_DEPTH, Q_SIZE, Q_DEST, Q_FPS, Q_COMP, Q_CROP, Q_ASPECT, Q_BANDWIDTH };
_Static_assert(Q_BANDWIDTH + 1 == QUALITY_ROWS, "rows");
enum { Q_NORMAL, Q_GRAY };
#define Q_LINES 16
static char q_line[QUALITY_ROWS][Q_LINES][24];
static const char * q_lines[QUALITY_ROWS][Q_LINES];
static int q_code[QUALITY_ROWS][Q_LINES], q_count[QUALITY_ROWS], q_at[QUALITY_ROWS];
static char q_value[QUALITY_ROWS][32];
static uint8_t q_look[QUALITY_ROWS];

static int q_row(struct menu_entry * entry)
{
    return entry >= pg_quality && entry < pg_quality + QUALITY_ROWS ? entry - pg_quality : -1;
}

static void q_add(int row, int code, int chosen, const char * text)
{
    int n = q_count[row];
    if (n >= Q_LINES)
        return;
    snprintf(q_line[row][n], sizeof(q_line[row][n]), "%s", text);
    q_lines[row][n] = q_line[row][n];
    q_code[row][n] = code;
    if (chosen)
    {
        q_at[row] = n;
        snprintf(q_value[row], sizeof(q_value[row]), "%s", text);
    }
    q_count[row]++;
}

/* the lists of all rows for what is chosen; with menu_sem taken */
static void q_make()
{
    char text[32];
    memset(q_count, 0, sizeof(q_count));
    memset(q_at, 0, sizeof(q_at));
    memset(q_look, 0, sizeof(q_look));
    int raw = sel.codec == CODEC_RAW;

    for (int i = 0; i < CODECS; i++)
        if (size_has_codec(i))
            q_add(Q_CODEC, i, sel.codec == i, codec_names[i]);
    if (sel_other)
        snprintf(q_value[Q_CODEC], sizeof(q_value[0]), "Other format");

    snprintf(q_value[Q_DEPTH], sizeof(q_value[0]), "8 bit");        /* what Canon does */
    snprintf(q_value[Q_COMP], sizeof(q_value[0]), "n/a (RAW only)");
    if (raw)
    {
        for (int bits = 10; bits <= 16; bits += 2)
            if (size_has_format(bits, -1))
            {
                snprintf(text, sizeof(text), "%d bit", bits);
                q_add(Q_DEPTH, bits, sel.depth == bits, text);
            }
        int saves = size_table_saves(sel.choice), ours = saves && sel.comp && !sel.canon_table;
        if (size_has_format(0, COMP_OFF))
            q_add(Q_COMP, COMP_OFF, !sel.comp, "Off");
        if (size_has_format(0, COMP_ON))
            q_add(Q_COMP, COMP_ON, sel.comp && !ours, "On, lossless");
        if (saves)
        {
            snprintf(text, sizeof(text), "Huffman -%d%%", saves);
            q_add(Q_COMP, COMP_HUFFMAN, ours, text);
        }
    }
    else
    {
        q_look[Q_COMP] = Q_GRAY;
        q_look[Q_DEPTH] = Q_GRAY;
    }

    size_text(sel.choice, q_value[Q_SIZE], sizeof(q_value[0]));

    for (int i = 0; i < 4; i++)
        if (size_has_dest(sel.choice, i) || (i == DEST_USB && raw && size_usb_raw()))     /* USB moves to a size that can */
            q_add(Q_DEST, i, sel.dest == i, dest_names[i]);
    if (!q_count[Q_DEST])
        snprintf(q_value[Q_DEST], sizeof(q_value[0]), "no card");

    for (int i = 0; i < SIZE_ALL; i++)
    {
        int c = SIZE_NTH(i);
        if (!size_fits(c))
            continue;
        if (size_same(c, sel.choice))
            for (int half = 0; half <= size_can_half(c); half++)
            {
                size_fps_text(size_fps(c, half), text, sizeof(text));
                q_add(Q_FPS, half ? SIZE_ALL : c, c == sel.choice && half == sel.half, text);
            }
    }
    for (int i = 0; i < COUNT(crop_factor); i++)
        for (int k = 0; k < SIZE_ALL; k++)
            if (size_fits(SIZE_NTH(k)) && size_crop(SIZE_NTH(k)) == crop_factor[i])
            {
                snprintf(text, sizeof(text), "%d.%dx", crop_factor[i] / 10, crop_factor[i] % 10);
                q_add(Q_CROP, crop_factor[i], size_crop(sel.choice) == crop_factor[i], text);
                break;
            }
    for (int last = 0;;)
    {
        int next = 10000;                       /* the next wider one */
        for (int k = 0; k < SIZE_ALL; k++)
            if (size_fits(SIZE_NTH(k)) && size_aspect(SIZE_NTH(k)) > last)
                next = MIN(next, size_aspect(SIZE_NTH(k)));
        if (next == 10000)
            break;
        size_aspect_text(next, text, sizeof(text));
        q_add(Q_ASPECT, next, size_aspect(sel.choice) == next, text);
        last = next;
    }

    int mb = (size_rate(sel.choice, sel.half) + 500) / 1000, t = size_seconds();
    if (t < 0)
        snprintf(q_value[Q_BANDWIDTH], sizeof(q_value[0]), "%d MB/s", mb);
    else
        snprintf(q_value[Q_BANDWIDTH], sizeof(q_value[0]), t < 3600 ? "%d MB/s  %d:%02d" : "%d MB/s  %d h %02d", mb, t < 3600 ? t / 60 : t / 3600, t < 3600 ? t % 60 : t / 60 % 60);

    for (int r = 0; r < QUALITY_ROWS; r++)
    {
        pg_quality[r].priv = q_count[r] ? &q_at[r] : 0;
        pg_quality[r].choices = q_lines[r];
        pg_quality[r].min = 0;
        pg_quality[r].max = MAX(q_count[r] - 1, 0);
    }
}

/* changes when a line of a list does */
static uint32_t q_lists()
{
    uint32_t sum = 0;
    for (int r = 0; r < QUALITY_ROWS; r++)
    {
        sum = 31 * sum + q_count[r];
        for (int i = 0; i < q_count[r]; i++)
            for (const char * c = q_line[r][i]; *c; c++)
                sum = 31 * sum + *c;
    }
    return sum;
}

/* the line below the rows */
static void q_note(char * out, int n)
{
    if (size_too_fast())
        snprintf(out, n, "Too fast for %s (about %d MB/s)", dest_names[sel.dest], size_speed(sel.choice, sel.dest) / 1000);
    else if (sel.choice < 0 && sel.dest == DEST_USB && !mu_listening())
        snprintf(out, n, "No computer yet: goes to %s", dest_names[size_canon_card()]);
}

static void q_label(int row, char * out, int n)
{
    if (row == Q_FPS && sel.choice >= 0 && size_is_full(&raw_sizes[sel.choice]))
        snprintf(out, n, "FPS (sensor's max)");
    else
        snprintf(out, n, "%s", pg_quality[row].name);
}

/* the page of the sizes */
static struct menu_entry q_size[COUNT(raw_sizes) + 4];
static char q_size_name[COUNT(q_size)][24], q_size_value[COUNT(q_size)][32];
static int q_size_code[COUNT(q_size)], q_sizes;

static int q_size_row(struct menu_entry * entry)
{
    return entry >= q_size && entry < q_size + COUNT(q_size) ? entry - q_size : -1;
}

static void q_size_text(int k, int c)
{
    int crop = size_crop(c);
    q_size_code[k] = c;
    size_text(c, q_size_name[k], sizeof(q_size_name[k]));
    snprintf(q_size_value[k], sizeof(q_size_value[k]), "%d.%dx  %d MB/s", crop / 10, crop % 10, (size_rate(c, 0) + 500) / 1000);
}

/* returns the line of the chosen one */
static int q_make_sizes()
{
    int at = 0;
    q_sizes = 0;
    for (int i = 0; i < SIZE_ALL && q_sizes < COUNT(q_size); i++)
    {
        int c = SIZE_NTH(i), known = 0, k = q_sizes;
        if (!size_fits(c))
            continue;
        for (int j = 0; j < q_sizes; j++)
            if (size_same(q_size_code[j], c))
            {
                known = 1;
                if (size_fps(c, 0) == size_fps(sel.choice, 0))          /* the row is about the frame rate that is set */
                    q_size_text(j, c);
            }
        if (known)
            continue;
        q_size_text(k, c);
        q_size[k].name = q_size_name[k];
        if (size_same(c, sel.choice))
            at = k;
        q_sizes++;
    }
    return at;
}

/* a list with more lines than Canon's page has opens as a window with pages, like the sizes */
static struct menu_entry q_pick[Q_LINES];
static int q_pick_of;

static int q_long(int row) { return q_count[row] > 7; }

static int q_pick_row(struct menu_entry * entry)
{
    return entry >= q_pick && entry < q_pick + Q_LINES ? entry - q_pick : -1;
}

/* returns the line of the chosen one */
static int q_make_picks(int row)
{
    q_pick_of = row;
    for (int i = 0; i < q_count[row]; i++)
        q_pick[i].name = q_line[row][i];
    return q_at[row];
}

static int size_wait(int mode)
{
    for (int i = 0; i < 100; i++)
    {
        if (is_movie_mode() && (mode == SIZE_4K ? video_mode_resolution == 3 && video_mode_fps == 25 && !canon_hfr()
            : mode == SIZE_FHD ? video_mode_resolution == 0 && video_mode_fps == 25 && !canon_hfr() : canon_hfr() && video_mode_fps >= 100))
            return 1;
        msleep(50);
    }
    return 0;
}

static int size_set_format(int bits)
{
    struct menu_entry * e = entry_find_by_name("RAW video", "1080p format");
    for (int i = 0; e && e->priv && e->select && i < 8; i++)
    {
        if (size_format_bits(e) == bits)
            return 1;
        e->select(e->priv, 1);
    }
    return 0;
}

static void size_set_card(const struct raw_size * s, int dest)
{
    static struct menu_display_info info;
    menu_get_str_value_from_script("RAW video", "RAW card", &info);
    struct menu_entry * e = entry_find_by_name("RAW video", "RAW card");
    static const uint8_t place[] = { 2, 1, 0, 3 };              /* "Both cards", "CF", "SD", "USB" */
    int want = size_is_full(s) ? place[dest] : dest == size_canon_card();       /* or "Other card", "Canon's card" */
    if (size_usb_only(s) || !e || !e->priv || !e->select)
        return;
    for (int i = 0; i < 4 && *(int *) e->priv != want; i++)
        e->select(e->priv, 1);
}

static int size_set_table(int choice, int canon)
{
    struct menu_entry * e = size_table_entry();
    if (size_table_saves(choice) && *(int *) e->priv != canon)
        e->select(e->priv, 1);
    return !size_table_saves(choice) || *(int *) e->priv == canon;
}

static int size_put_hfr(int on)
{
    if (canon_hfr() != on)
    {
        msleep(500);
        canon_hfr_set(on);
#ifdef SIZE_TEST_HFR
        msleep(500);                            /* QEMU: nobody answers */
        video_mode_resolution = on ? 1 : 3;
        video_mode_fps = on ? 100 : 25;
#endif
    }
    for (int i = 0; i < 100; i++)
    {
        if (canon_hfr() == on && (video_mode_fps >= 100) == on)
            return 1;
        msleep(50);
    }
    if (on)
        canon_hfr_set(0);
    return 0;
}

static int size_put_canon(int place)
{
    if (place == PLACE_HFR)
        return size_put_hfr(1);
    const struct canon_size * c = size_canon(place);
    if (!c->size || !size_put_hfr(0))
        return 0;
    if (size_canon_now() == place)
        return 1;
    if (size_has_parts(c))
    {
        if (RECORDING)
            return 0;
        movie_cut = PLACE_CUT(place);
    }
    int w, h;
    if (c->gop == 0x21B && (mjpeg_size_at(PLACE_CUT(place), &w, &h) || mjpeg_size_set(w, h)))
        return 0;                               /* recording */
    return size_canon_now() == place || canon_set_kind(c->kind[0], place % PLACES / SIZE_PLACES) == 1;
}

static int size_put_raw(const struct raw_size * s, int half, int dest)
{
    int now = size_canon_now(), place = size_canon_place(s->mode == SIZE_FHD ? SIZE_FHD : SIZE_4K);
    uint32_t kind = now >= 0 && now % PLACES < SIZE_PLACES ? size_canon(now)->kind[0] : 0;
    if (s->mode == SIZE_HFR ? !canon_hfr() : s->mode != SIZE_FHD || (kind != KIND_FHD25A && kind != KIND_FHD25B))
        if (place < 0 || !size_put_canon(place))        /* a 1080p 25p that is set already can stay */
            return 0;
    if (s->mode == SIZE_HFR && !size_put_hfr(1))
        return 0;
    if (!size_wait(s->mode))
        return 0;
    if (s->mode == SIZE_FHD && !size_set_format(s->format))
        return 0;
    if (s->mode != SIZE_FHD || s->format != 16)
    {
        static struct menu_display_info info;
        menu_get_str_value_from_script("RAW video", "Resolution", &info);
        struct menu_entry * e = entry_find_by_name("RAW video", "Resolution");
        int want = e ? size_find(e, s, s->mode == SIZE_FHD ? 4 : e->max + 1) : -1;
        if (want < 0 || !e->priv || !e->select)
            return 0;
        for (int i = 0; *(int *) e->priv != want; i++)
        {
            if (i > e->max)
                return 0;
            e->select(e->priv, 1);
        }
    }
    struct menu_entry * rate = entry_find_by_name("RAW video", "Frame rate");
    if (!size_packed(s) && rate && rate->priv && rate->select && *(int *) rate->priv != half)
        rate->select(rate->priv, 1);
    size_set_card(s, dest);
    return menu_set_value_from_script("Movie", "RAW video", 1) == 1;
}

/* opened as help: ML's message box would wipe Canon's menu when it goes away */
static const char * volatile q_say;
static int q_say_row;

static volatile int size_wanted;                /* counts the choices */
static struct { int choice, half, dest, deep, canon_table; } size_want;

static void size_task()
{
    while (1)
    {
        int n;
        do                                      /* several choices in a row are set once */
        {
            n = size_wanted;
            msleep(500);
        }
        while (n != size_wanted);
        int choice = size_want.choice, ok = 1;
        if (choice >= 0)
            ok = size_put_raw(&raw_sizes[choice], size_want.half, size_want.dest) && size_set_table(choice, size_want.canon_table);
        else
        {
            if (menu_get_value_from_script("Movie", "RAW video") == 1)
                menu_set_value_from_script("Movie", "RAW video", 0);
            ok = size_put_canon(CANON_PLACE(choice));
            movie_depth = size_want.deep ? 10 : 8;
            if (size_want.dest != size_movie_card())    /* Canon's own setting stays */
                movie_card = size_want.dest == DEST_USB ? 3 : size_want.dest == DEST_CF ? 1 : 2;
        }
        int old = cli(), done = n == size_wanted;
        if (done)
            size_busy = 0;
        sei(old);
        if (!done)
            continue;
        if (!ok)
        {
            q_say_row = Q_CODEC;
            q_say = "The camera did not take the last choice. The list shows what is set now.";
        }
        fake_simple_button(MLEV_MENU_REDRAW);
        return;
    }
}

static void size_use()
{
    size_want.choice = sel.choice;
    size_want.half = sel.half;
    size_want.dest = sel.dest;
    size_want.deep = sel.deep;
    size_want.canon_table = sel.canon_table;
    if (sel.codec == CODEC_RAW)
    {
        raw_last = sel.choice;
        raw_last_half = sel.half;
    }
    int old = cli(), start = !size_busy;
    size_wanted++;
    size_busy = 1;
    sei(old);
    if (start)
        task_create("movie_quality", 0x1C, 0x2000, size_task, 0);
}

/* a line of a row's list was chosen */
static void q_choose(int row, int line)
{
    if (line < 0 || line >= q_count[row] || line == q_at[row])
        return;
    int code = q_code[row][line];
    fit_by = FIT_ANY;
    switch (row)
    {
        case Q_CODEC:
            sel.codec = code;
            if (code == CODEC_RAW && raw_last >= 0 && size_known(&raw_sizes[raw_last]))
            {
                sel.choice = raw_last;
                sel.half = raw_last_half;
                sel.depth = size_depth(&raw_sizes[raw_last]);
                sel.comp = size_packed(&raw_sizes[raw_last]);
            }
            size_fit_format(0);
            break;
        case Q_DEPTH:
            if (sel.codec != CODEC_RAW)
            {
                sel.deep = code == 10;
                break;
            }
            sel.depth = code;
            size_fit_format(0);
            break;
        case Q_COMP:
            if (code != COMP_OFF && size_table_saves(sel.choice))
                sel.canon_table = code == COMP_ON;
            sel.comp = code != COMP_OFF;
            size_fit_format(1);
            break;
        case Q_FPS:
            sel.half = code == SIZE_ALL;
            if (!sel.half)
                sel.choice = code;
            break;
        case Q_DEST:
            sel.dest = code;
            if (!size_has_dest(sel.choice, code))
            {
                sel.comp = COMP_ON;
                sel.depth = 12;
                fit_by = FIT_USB;
            }
            break;
        case Q_CROP:
        case Q_ASPECT:
            fit_by = row == Q_CROP ? FIT_CROP : FIT_ASPECT;
            fit_value = code;
            break;
        default:
            return;
    }
    size_nearest();
    sel_other = 0;
    size_use();
}

static void q_choose_size(int line)
{
    if (line < 0 || line >= q_sizes)
        return;
    if (size_same(q_size_code[line], sel.choice) && !sel_other)
        return;
    if (q_size_code[line] >= 0)
        sel.choice = q_size_code[line];
    else
    {
        /* Canon's size at the rate nearest to the present one */
        int best = q_size_code[line];
        for (int i = 0; i < CUTS * PLACES; i++)
            if (size_exists(CANON_CHOICE(i)) && size_same(CANON_CHOICE(i), best)
                && ABS(size_fps(CANON_CHOICE(i), 0) - size_fps(sel.choice, 0)) < ABS(size_fps(best, 0) - size_fps(sel.choice, 0)))
                best = CANON_CHOICE(i);
        sel.choice = best;
    }
    fit_by = FIT_ANY;
    size_nearest();
    sel_other = 0;
    size_use();
}

/* ---- help ---- */

static void q_help_size(int c)
{
    char text[200];
    if (c < 0)
    {
        if (PLACE_CUT(CANON_PLACE(c)) && size_can_deep(c))
        {
            help_add("The middle part of Canon's 1080p picture in Canon's own file, with sound. The screen still shows the whole picture while recording.", 0);
            return;
        }
        if (PLACE_CUT(CANON_PLACE(c)))
        {
            help_add(size_fps(c, 0) == 2500 ? "The middle part of Canon's 4K picture in Canon's own MJPG file, with sound. Tested with short clips."
                : "Not tested like this yet. The middle of Canon's 4K picture in Canon's own MJPG file, with sound. Try a short clip first.", 0);
            return;
        }
        help_add(CANON_PLACE(c) == PLACE_HFR ? "Canon's High Frame Rate: 1280x720, for slow motion. No sound, and no continuous autofocus." : "Canon's size for this codec.", 0);
        return;
    }
    const struct raw_size * s = &raw_sizes[c];
    snprintf(text, sizeof(text), "%dx%d, %d-bit RAW video, one MLV file.", s->w, s->h, size_depth(s));
    help_add(text, 0);
    help_add(s->mode == SIZE_FHD ? s->format == 16 ? "1080p picture, not compressed." : "1080p picture, lossless compression."
        : s->format == 12 ? "Middle part of the 4K picture, not compressed." : s->mode == SIZE_HFR ? s->h == 4464 ? "The whole sensor. Three pixels side by side are recorded as one: stretch the clip 3x in width. Lossless compression."
        : "The full width of the sensor. Three pixels side by side are recorded as one: stretch the clip 3x in width. Lossless compression."
        : s->merged ? "Every second row of two frames, merged on the computer. Moving things can show combing." : size_slow(s) ? "Every pixel of the whole sensor, lossless compression." : "Every pixel of this part of the sensor, lossless compression.", 0);
    if (size_is_full(s))
    {
        help_add("No sound.", 0);
        help_add(size_usb_only(s) ? "Goes to a computer over USB, never to the cards. The screen stays black while recording." : s->w == 1920 ? "Fits the speed of the cards." : "Can be faster than the cards: frames may be missing.", 0);
    }
}

static void q_help(int row)
{
    char text[280], fps[16];
    int rate = size_rate(sel.choice, sel.half);
    switch (row)
    {
        case Q_CODEC:
            help_add("ALL-I: H.264, every frame stored by itself. Good for editing, larger files.", 0);
            help_add("IPB: H.264, smaller files.", 0);
            help_add("MJPG: Motion JPEG, Canon's only format for 4K. Very large files.", 0);
            help_add("RAW: the data of the sensor in an MLV file, for Magic Lantern's tools on a computer.", 0);
            help_gap();
            help_add("Rows below that do not go with the new codec move to the nearest choice that does. 24.00p is in Canon's format screen, on the page Special clips.", 0);
            break;
        case Q_DEPTH:
            help_add("ALL-I, IPB, MJPG and High Frame Rate are always 8 bit: Canon makes their picture with 8 bits.", 0);
            help_add("RAW: more bits keep more detail in the shadows and need more bandwidth.", 0);
            help_add("12 bits has the sizes with every pixel of the sensor, and without compression parts of the 4K picture. 14 has the three full width sizes. 10, 12 and 14 also have 1080p. 16 has only 1824x774.", 0);
            break;
        case Q_SIZE:
            help_add("Opens the sizes for this codec and bit depth, each with its crop factor and bandwidth.", 0);
            help_gap();
            q_help_size(sel.choice);
            break;
        case Q_DEST:
            help_add("USB: a computer takes the video. Start its receiving program before the clip. For ALL-I, IPB and MJPG the clip goes to the card when no program is there, and otherwise the card gets only a small index file that does not play.", 0);
            help_add("RAW over USB works only with the lossless sizes from the whole sensor. With another RAW size, choosing USB changes to the nearest one, 12 bit.", 0);
            help_add("Both cards is for RAW from the whole sensor. For ALL-I, IPB and MJPG a card chosen here is only for movies. Photos stay on the card chosen in Canon's Record func+card/folder sel.", 0);
            help_add("Speeds are measured: SD 60 to 72, CF 120, both 173, USB 350 MB/s. Other cards can be slower or faster.", 0);
            break;
        case Q_FPS:
            if (sel.choice >= 0 && size_is_full(&raw_sizes[sel.choice]))
            {
                size_fps_text(size_fps(sel.choice, 0), fps, sizeof(fps));
                snprintf(text, sizeof(text), "%s is the only and highest rate for this size: reading this much of the sensor takes that long.", fps);
                help_add(text, 0);
            }
            help_add("Only the rates of this codec and size are listed. Canon's follow Video system in SET UP3: 50 and 25 for PAL, 59.94, 29.97 and 23.98 for NTSC.", 0);
            help_add("100 or 119.88 is with ALL-I at 1280x720. RAW at 12.5 leaves out every second frame and needs half the bandwidth.", 0);
            break;
        case Q_COMP:
            help_add("Only for RAW. On is lossless: the same picture in half to three quarters of the space. Off stores every bit, for parts of the 4K picture and 1824x774 only.", 0);
            if (size_table_saves(sel.choice))
            {
                snprintf(text, sizeof(text), "Huffman is the same lossless picture with code tables made for this camera, for up to %d%% less data at low ISO. It changes back to Canon's table when that is smaller. With much noise it saves nothing.", size_table_saves(sel.choice));
                help_add(text, 0);
            }
            else
                help_add("This size has only Canon's Huffman table.", 0);
            break;
        case Q_CROP:
            help_add("1.0x uses the full width of the sensor. 1.6x uses the middle part, so a 50 mm lens looks like 80 mm.", 0);
            help_add("H.264 has 1.0x to 1.8x, cut from the 1080p picture. MJPG has 1.6x and 1.8x. RAW has more. A choice here moves Movie rec. size to the nearest size with that crop.", 0);
            break;
        case Q_ASPECT:
            help_add("Shape of the picture, width to height. A choice here moves Movie rec. size to the nearest size with that shape.", 0);
            help_add("The Full width sizes have this shape after stretching the clip 3x in width.", 0);
            break;
        case Q_BANDWIDTH:
            help_add("The data this makes every second, and how long the free space lasts. RAW depends on the picture: noise and fine detail need more.", 0);
            snprintf(text, sizeof(text), "Now %d MB/s. %s takes about %d MB/s.", (rate + 500) / 1000, dest_names[sel.dest], size_speed(sel.choice, sel.dest) / 1000);
            help_add(text, 0);
            if (size_too_fast())
                help_add("That is too fast: frames will be missing, or the clip stops early. Choose a smaller size, fewer bits or another destination.", 0);
            break;
    }
}
