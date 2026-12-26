#define ML5D4_CHECK(addr, expected) (WORD(addr) == fixture_mark(addr))
static unsigned fixture_mark(unsigned);
/* PC test: the real module source against made-up camera memory. */
#define _GNU_SOURCE
#include <stdlib.h>
#include <stdint.h>
#include <sys/mman.h>
static uint32_t sent[4], sends;
#define CALL_CANON(arg, ms, notice) (sent[0] = (arg), sent[1] = (ms), sent[2] = (notice), sends++)
static uint32_t told_files;
#define CALL_ENDED(arg, movies, count) (told_files = (count))
#define RECORDER_PTR 0x40000630u   /* a PC cannot map 0x8000 */
#define WRITER 0x40020000u
#include "../long_mov.c"

int __recording, __recording_custom, shooting_mode, lv, ml_movie, irq_off;
static int menus, right_camera = 1;
int is_camera(const char *m, const char *f) { return right_camera && !strcmp(m, "5D4") && !strcmp(f, "1.3.3"); }
void menu_add(const char *t, struct menu_entry *e, int n) { menus += !strcmp(t, "Movie") && e && n == 1; }
void menu_remove(const char *t, struct menu_entry *e, int n) { menus -= !strcmp(t, "Movie") && e && n == 1; }
#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
#define REC 0x40010000u
#define SLOT WORD(REC + CALLBACK)
#define ENDSLOT WORD(REC + ENDED)
#define OURS_END ((uint32_t)(uintptr_t) ended)
#define OURS ((uint32_t)(uintptr_t) report)
static void page(uint32_t a)
{
    void *want = (void *)(uintptr_t)(a & ~0xFFFu);
    if (mmap(want, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) != want)
        CHECK(msync(want, 4096, MS_ASYNC) == 0);    /* page shared by two marks */
}
static const uint32_t rom[][2] = {
    {0xFE4131DC, 1799000}, {0xFE4130CC, 0xabc00u}, {0xFE4001F0, 0xabc01u}, {0xFE400748, 0xFE4001EF},
    {0xFE400744, 0xFE400163}, {0xFE400164, 0xabc02u},
    {0xFE401E10, 0xabc03u}, {0xFE389434, 216000}, {0xFE5CC180, RECORDER_PTR - 4},
    {0xFE5E2598, 0xabc04u}, {0xFE5E25A0, 0xabc05u}, {0xFE5E3084, 0xabc06u},
    {0xFE389D24, 0xEEE8}, {0xFE387284, 0xabc07u}};
static void tick(void) { tick_(0); CHECK(!irq_off); }
/* Canon's side of the file change (FE5E2512), and one recording. Returns the ms at which
 * Canon was told 1799000, 0 for never. */
enum { RATE = 4000000, EDGE = 14000000 };     /* what Canon plans with; flow is the real rate */
#define EXFAT UINT64_MAX
#define EXFAT_MARK WORD(WRITER + WRITER_EXFAT)
#define NEXT WORD(WRITER + WRITER_NEXT)
static uint32_t rolls, longest, stuck, written, deaf, due, flow = RATE, prepared;
static uint32_t record(uint32_t end, uint64_t card)
{
    uint32_t stop = 0, began = 0;
    uint64_t size = 0;
    rolls = longest = prepared = 0;
    WORD(REC + PER_SECOND) = RATE; WORD(REC + MARGIN) = EDGE;
    set64(REC + FILE_SIZE, 0); set64(REC + SIZE_LIMIT, card);
    written = due = NEXT = 0; EXFAT_MARK = card == EXFAT;
    SLOT = CANON_REPORT; ENDSLOT = CANON_ENDED; __recording = 1;
    for (uint32_t ms = 0; ms <= end; ms += 100) {
        size += flow / 10;
        if (size > get64(REC + SIZE_LIMIT) - EDGE - RATE / 2 && !prepared) prepared = ms;
        if (!stuck && size > get64(REC + SIZE_LIMIT) - EDGE) {
            CHECK(ms - prepared >= 200);        /* prepared first, like Canon */
            size = prepared = 0; rolls++; began = ms; NEXT = 1; due = ms + 700;
        }
        /* the writer follows later, and only when it is not marked exFAT (FE387284) */
        if (NEXT && ms >= due && !EXFAT_MARK && !deaf) { NEXT = 0; written++; }
        set64(REC + FILE_SIZE, size);
        if (ms - began > longest) longest = ms - began;
        if (ms % 1000 == 500) tick();
        uint32_t n = sends;
        if (SLOT == OURS) report(7, ms, 9);
        else CALL_CANON(7, ms, 9);
        CHECK(sent[0] == 7 && sent[2] == 9 && !irq_off);
        if (sends == n) CHECK(ms == 1799000 && long_movies);
        else if (sent[1] == 1799000) { stop = ms; break; }
        else CHECK(sent[1] == ms);
    }
    told_files = 99;
    if (ENDSLOT == OURS_END) ended(7, REC + 0x88, rolls + 1);
    else { CHECK(ENDSLOT == CANON_ENDED && !long_movies); CALL_ENDED(7, REC + 0x88, rolls + 1); }
    /* no 4 GB message, except when Canon started the new files itself */
    CHECK(told_files == (long_movies && card == EXFAT ? 1 : rolls + 1));
    __recording = 0;
    return stop;
}
static struct menu_display_info i;
static const char *says(void)
{
    memset(&i, 0, sizeof i);
    long_mov_menu[0].update(long_mov_menu, &i);
    return i.warning;
}
int main(void)
{
    page(RECORDER_PTR); page(REC); page(REC + 0x2000); page(WRITER);
    for (int i = 0; i < COUNT(rom); i++) { page(rom[i][0]); WORD(rom[i][0]) = rom[i][1]; }
    WORD(RECORDER_PTR) = REC;
    CHECK(OURS != CANON_REPORT && (uintptr_t) report <= 0xFFFFFFFFu);

    CHECK(!init_() && menus == 1);
    CHECK(record(4000000, EXFAT) == 1799000 && SLOT == CANON_REPORT && !rolls);   /* default is stock */
    CHECK(get64(REC + SIZE_LIMIT) == EXFAT);
    long_movies = 1;
    uint32_t day = 24 * 3600 * 1000;
    CHECK(record(day, EXFAT) == 0 && SLOT == OURS && rolls == 49 && written == 49 && longest < 29 * 60000 + 3000);
    CHECK(get64(REC + SIZE_LIMIT) == EXFAT && files == rolls);
    CHECK(record(1000000, EXFAT) == 0 && !rolls && !files);
    /* FAT32: Canon's own new files at 4 GB, none from us */
    CHECK(record(day / 8, 0xFFFFFFFF) == 0 && longest < 1080000 && files == rolls);
    CHECK(get64(REC + SIZE_LIMIT) == 0xFFFFFFFF);
    file_length = 2; CHECK(record(605000, EXFAT) == 0 && rolls == 9);
    flow = 1000; CHECK(record(605000, EXFAT) == 0 && rolls == 9);     /* a still, dark scene */
    flow = 2 * RATE; CHECK(record(605000, EXFAT) == 0 && rolls == 10 && longest < 61000);
    flow = RATE; file_length = 0;

    /* the writer does not follow: stop as well */
    deaf = 1; CHECK(record(day, EXFAT) > 29 * 60000 && rolls == 1 && length_ms < 29 * 60000 + GIVE_UP + 1000); deaf = 0;
    /* no new file comes: Canon stops 20 s later, and is asked again every 2 s */
    stuck = 1; CHECK(record(day, EXFAT) == 29 * 60000 + GIVE_UP);
    unsigned again = 0;
    for (uint32_t ms = 1760100; ms <= 1766000; ms += 100) { report(0, ms, 0); again += sent[1] == 1799000; }
    CHECK(again == 3);
    file_length = 2; CHECK(record(day, EXFAT) == 60000 + GIVE_UP); file_length = 0; stuck = 0;

    /* switched off during the clip: before 29:59 Canon stops, after it new files still come */
    SLOT = CANON_REPORT; set64(REC + FILE_SIZE, 5); __recording = 1; says(); CHECK(!*i.value);
    tick(); CHECK(SLOT == OURS); report(0, 0, 0); says(); CHECK(strstr(i.value, "active, file 1"));
    long_movies = 0; tick(); CHECK(SLOT == OURS);
    report(0, 1799000, 0); CHECK(sent[1] == 1799000 && !asked);
    report(0, 1799100, 0); CHECK(asked && sent[1] == 1799100);
    says(); CHECK(strstr(i.value, "active"));
    __recording = 0; tick(); says(); CHECK(SLOT == CANON_REPORT && !*i.warning && !*i.value);

    /* another function or no recorder: hands off */
    long_movies = 1; SLOT = 0x1235; tick(); CHECK(SLOT == 0x1235);
    __recording = 1; CHECK(strstr(says(), "Not active")); __recording = 0;
    uint32_t bad[] = {0, 0xFE000000, REC + 2};
    for (int i = 0; i < 3; i++) { WORD(RECORDER_PTR) = bad[i]; SLOT = CANON_REPORT; tick(); CHECK(SLOT == CANON_REPORT); }
    WORD(RECORDER_PTR) = REC;

    tick(); CHECK(SLOT == OURS);
    CHECK(!deinit_() && !menus && SLOT == CANON_REPORT);
    long_movies = 1;
    for (int i = 0; i < COUNT(rom); i++) { WORD(rom[i][0]) ^= 1; CHECK(init_() && !menus && SLOT == CANON_REPORT); WORD(rom[i][0]) ^= 1; }
    right_camera = 0; CHECK(init_() && !menus);
    CHECK(strlen(long_mov_menu[0].help) <= 65 && strlen(long_mov_menu[0].help2) <= 65);
    puts("long_mov: all tests passed");
    return 0;
}

static unsigned fixture_mark(unsigned addr)
{
    switch (addr) {
        case 0xfe4130cc: return 0xabc00u;
        case 0xfe4001f0: return 0xabc01u;
        case 0xfe400164: return 0xabc02u;
        case 0xfe401e10: return 0xabc03u;
        case 0xfe5e2598: return 0xabc04u;
        case 0xfe5e25a0: return 0xabc05u;
        case 0xfe5e3084: return 0xabc06u;
        case 0xfe387284: return 0xabc07u;
        default: abort();
    }
}
