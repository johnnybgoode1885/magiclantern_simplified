#include "../../src/rom_guard_5d4.h"
/* Movie > Long movies: no 29:59 stop for Canon movies on the 5D4 1.3.3.
 *
 * Canon's recorder reports the length every 100 ms through a function pointer in RAM. The
 * screen code that receives it stops the movie when the length is exactly 1799000 ms
 * (FE401E0E, limit from FE4130CC). We put our function in that pointer and leave that one
 * report out. Canon sets the pointer again at every start (FE5CC3FE).
 *
 * The writer's index has room for 216000 frames per file (FE389434) and is not checked when
 * it fills up (FE64C64E, FE64C504). So we start a new file in time, the way Canon does it at
 * 4 GB on FAT32: the write callback (FE5E2512) closes the file at the next keyframe and goes
 * on in a new one when the size gets near a limit in the recorder's memory. On exFAT Canon
 * sets that limit to -1 (FE5E3084) and its file writer has a second lock: it ignores the
 * change of file when it is marked exFAT (FE387284). The recorder would then wait for a file
 * that never comes. We lower the limit for a moment and clear the mark, whose only other use
 * is to choose that limit at the start (FE5E3076). Canon sets both again at every start.
 * If no new file comes, Canon does its normal stop.
 *
 * High frame rate stops at 7:29 as before. RAM only. */
#include "dryos.h"
#include "module.h"
#include "menu.h"
#include "config.h"
#include "property.h"
#include "propvalues.h"

#define WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))
#ifndef RECORDER_PTR
#define RECORDER_PTR 0x8630u
#endif
#define CALLBACK     0x24u
#define CANON_REPORT 0xFE4001EFu
/* called when a movie has ended, with its number of files (FE5E3B58) */
#define ENDED        0x28u
#define CANON_ENDED  0xFE400163u
#ifndef WRITER
#define WRITER WORD(WRITER_PTR)
#endif
#ifndef CALL_CANON
#define CALL_CANON(arg, ms, notice) ((void (*)(uint32_t, uint32_t, uint32_t)) CANON_REPORT)(arg, ms, notice)
#endif

#ifndef CALL_ENDED
#define CALL_ENDED(arg, movies, count) ((void (*)(uint32_t, uint32_t, uint32_t)) CANON_ENDED)(arg, movies, count)
#endif

/* in the recorder, all in bytes: size of this file and its limit (64 bit), data per second,
 * and how far before the limit the new file starts */
#define FILE_SIZE    0x20B0u
#define SIZE_LIMIT   0x20D8u
#define PER_SECOND   0x20E4u
#define MARGIN       0x20E8u

/* the file writer: marked exFAT, and a change of file it still has to do (FE389136) */
#define WRITER_PTR   0xEEF4u
#define WRITER_EXFAT 0x84u
#define WRITER_NEXT  0x19Cu

enum { CANON_LIMIT = 1799000, PREPARE = 1000, GIVE_UP = 20000, STOP_AGAIN = 2000 };

static CONFIG_INT("movie.long", long_movies, 0);
static CONFIG_INT("movie.long.file", file_length, 0);
static const uint32_t file_minutes[] = { 29, 10, 1 };

static volatile uint32_t length_ms, file_ms, asked_ms, files, canon_files;
static uint64_t last_size, canon_limit;
static volatile int asked;

static uint64_t get64(uint32_t a)
{
    return WORD(a) | (uint64_t) WORD(a + 4) << 32;
}

static void set64(uint32_t a, uint64_t v)
{
    uint32_t old = cli();
    WORD(a) = (uint32_t) v;
    WORD(a + 4) = (uint32_t)(v >> 32);
    sei(old);
}

static int lowered;     /* the limit is ours, not Canon's */

static void lower_limit(uint32_t rec, uint64_t limit)
{
    if (limit < canon_limit)
    {
        set64(rec + SIZE_LIMIT, limit);
        lowered = 1;
    }
}

/* Starts a new file when this one is long enough. Returns 0 when that did not work. */
static int next_file(uint32_t rec, uint32_t ms)
{
    uint64_t size = get64(rec + FILE_SIZE);
    if (size < last_size)               /* also Canon's own new file at 4 GB */
    {
        file_ms = asked_ms = ms;
        files++;
        if (asked == 1 || asked == 2)
            set64(rec + SIZE_LIMIT, canon_limit);
        if (!lowered || (asked != 1 && asked != 2))
            canon_files++;              /* not asked for: this one is Canon's */
        lowered = 0;
        asked = WORD(WRITER + WRITER_NEXT) ? 3 : 0;
    }
    last_size = size;
    if (asked == 3 && !WORD(WRITER + WRITER_NEXT))
        asked = 0;                      /* the writer has changed files too */
    if (!asked)
    {
        uint32_t writer = WRITER;
        if (ms - file_ms < file_minutes[file_length == 1 || file_length == 2 ? file_length : 0] * 60000)
            return 1;
        canon_limit = get64(rec + SIZE_LIMIT);
        asked_ms = ms;
        asked = 1;
        if (WORD(writer + WRITER_EXFAT) == 1)
            WORD(writer + WRITER_EXFAT) = 0;
        /* with the next write Canon prepares the new file, as it does half a second before */
        lower_limit(rec, size + WORD(rec + MARGIN) + WORD(rec + PER_SECOND) / 2);
    }
    else if (asked == 1 && ms - asked_ms >= PREPARE)
    {
        asked = 2;
        /* and with the next write it changes files. Not left to the data rate, which can be low */
        lower_limit(rec, size + WORD(rec + MARGIN));
    }
    return ms - asked_ms < GIVE_UP;
}

static void report(uint32_t arg, uint32_t ms, uint32_t notice)
{
    static uint32_t stop_ms;
    uint32_t rec = WORD(RECORDER_PTR);
    if (ms < length_ms || !length_ms)   /* a new recording */
    {
        file_ms = asked = files = canon_files = lowered = stop_ms = 0;
        last_size = 0;
    }
    length_ms = ms;
    /* past Canon's limit new files are needed whatever the setting is now */
    if (long_movies || asked || ms > CANON_LIMIT)
    {
        if (!next_file(rec, ms) && ms >= stop_ms)
        {
            stop_ms = ms + STOP_AGAIN;
            ms = CANON_LIMIT;
        }
        else if (ms == CANON_LIMIT && long_movies)
            return;
    }
    CALL_CANON(arg, ms, notice);
}

/* Canon takes two files or more for a movie over 4 GB and says so (FE404210). Not true when
 * all the new files were asked for. If Canon started one at 4 GB, the message stays. The count is used for nothing but that message. */
static void ended(uint32_t arg, uint32_t movies, uint32_t count)
{
    if (files && !canon_files && count > 1)
        count = 1;
    CALL_ENDED(arg, movies, count);
}

static int firmware_ok(void)
{
    return WORD(0xFE4131DC) == CANON_LIMIT && ML5D4_CHECK(0xfe4130cc, 0xe72ac8fcu) &&
           ML5D4_CHECK(0xfe4001f0, 0xbce49a51u) && WORD(0xFE400748) == CANON_REPORT &&
           WORD(0xFE400744) == CANON_ENDED && ML5D4_CHECK(0xfe400164, 0x82701e59u) &&
           ML5D4_CHECK(0xfe401e10, 0x45ccf0adu) && WORD(0xFE389434) == 216000 &&
           WORD(0xFE5CC180) == RECORDER_PTR - 4 &&
           ML5D4_CHECK(0xfe5e2598, 0xd8eb077eu) && ML5D4_CHECK(0xfe5e25a0, 0x80ea1a2du) &&
           ML5D4_CHECK(0xfe5e3084, 0xf5d62332u) && WORD(0xFE389D24) == WRITER_PTR - 12 &&
           ML5D4_CHECK(0xfe387284, 0x1a51b5a9u);
}

/* 0 when Canon has no recorder or uses another function */
static volatile uint32_t *callback(void)
{
    uint32_t rec = WORD(RECORDER_PTR);
    if (rec < 0x1000 || rec >= 0x80000000u || (rec & 3))
        return 0;
    volatile uint32_t *p = &WORD(rec + CALLBACK);
    return *p == CANON_REPORT || *p == (uint32_t)(uintptr_t) report ? p : 0;
}

static void apply(int on)
{
    uint32_t old = cli();
    volatile uint32_t *p = callback();
    if (p)
    {
        if (on && *p == CANON_REPORT)
            *p = (uint32_t)(uintptr_t) report;
        else if (!on && *p != CANON_REPORT && !RECORDING)
            *p = CANON_REPORT;
        volatile uint32_t *e = p + (ENDED - CALLBACK) / 4;
        if (on && *e == CANON_ENDED)
            *e = (uint32_t)(uintptr_t) ended;
        else if (!on && *e == (uint32_t)(uintptr_t) ended && !RECORDING)
            *e = CANON_ENDED;
    }
    sei(old);
}

static unsigned int long_mov_seconds_cbr(unsigned int unused)
{
    apply(long_movies);
    return 0;
}

static MENU_UPDATE_FUNC(long_mov_update)
{
    volatile uint32_t *p = callback();
    if (!RECORDING)
        return;
    if (p && *p != CANON_REPORT && (long_movies || length_ms > CANON_LIMIT))
        MENU_SET_VALUE("No limit, active, file %d", files + 1);
    else if (long_movies)
        MENU_SET_WARNING(MENU_WARN_ADVICE, "Not active in this recording.");
}

static struct menu_entry long_mov_menu[] =
{
    {
        .name    = "Long movies",
        .priv    = &long_movies,
        .max     = 1,
        .choices = CHOICES("Canon 29:59", "No limit"),
        .update  = long_mov_update,
        .help    = "Canon movies run until you stop them or the card is full.",
        .help2   = "Not for high frame rate, which still stops at 7:29.",
        .children = (struct menu_entry[]) {
            {
                .name    = "New file every",
                .priv    = &file_length,
                .max     = 2,
                .choices = CHOICES("29 minutes", "10 minutes", "1 minute"),
                .help    = "Recording goes on in a new file without stopping.",
            },
            MENU_EOL,
        },
    },
};

static unsigned int long_mov_init(void)
{
    if (!is_camera("5D4", "1.3.3") || !firmware_ok()) return 1;
    apply(long_movies);
    menu_add("Movie", long_mov_menu, COUNT(long_mov_menu));
    return 0;
}

static unsigned int long_mov_deinit(void)
{
    long_movies = 0;
    apply(0);
    menu_remove("Movie", long_mov_menu, COUNT(long_mov_menu));
    return 0;
}

MODULE_INFO_START()
    MODULE_INIT(long_mov_init)
    MODULE_DEINIT(long_mov_deinit)
MODULE_INFO_END()

MODULE_CBRS_START()
    MODULE_CBR(CBR_SECONDS_CLOCK, long_mov_seconds_cbr, 0)
MODULE_CBRS_END()

MODULE_CONFIGS_START()
    MODULE_CONFIG(long_movies)
    MODULE_CONFIG(file_length)
MODULE_CONFIGS_END()
