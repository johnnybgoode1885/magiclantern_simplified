#define ML5D4_CHECK(addr, expected) (R(addr) == fixture_mark(addr))
static unsigned fixture_mark(unsigned);
/* Whole clip in a model: Canon's readout switch, per-frame requests with one frame of delay, memory in both banks, the MLV file.
 * It checks the file byte by byte, and that every fault leaves the table, the state and the memory as they were. */
#include <stdarg.h>
#include <sys/mman.h>
#undef FILE
#include "dryos.h"
uint8_t *mem; int fault, lv = 1, RECORDING, raw_lv, irq, half, ui; uint32_t now_us;
struct menu_entry; struct menu_entry *menu;
#include "../hfr_clip.c"
int pic_quality;
struct li lens_info = { 400, 0, 72, 0, 9, 5200, 1024, 1024, 1024, 0, 0 };
char camera_model[32] = "Canon EOS 5D Mark IV", camera_serial[32] = "0"; int camera_model_id = 0x349;
#define DIE(...) do { printf(__VA_ARGS__); printf(" (line %d)\n", __LINE__); exit(1); } while (0)
#define CHECK(x) do { if (!(x)) DIE("fault %d: %s", fault, #x); } while (0)
enum { G = 0x20000, ST = 0x21000, MV = 0x22000, Q = 0x23000, ARG = 0x24000 };
static int skipped;
static uint32_t due, target, previous, number, save_raw, freed, held, chunk[][2] = { { 0x4C213D70, 3850240 }, { 0x59740870, 33554432 },
    { 0x5B740880, 21348352 }, { 0x668BF870, 16000000 }, { 0, 0 } };
static uint8_t *file; static size_t file_len; static int removed, open_files; static char said[200];
static uint32_t word(uint32_t n, uint32_t i) { return (n * 2654435761u) ^ (i * 40503u) ^ 0x1234567; }
static void fill(uint32_t a, uint32_t n) { for (uint32_t i = 0; i < SIZE / 4; i++) R((a | 0x40000000) + 4 * i) = word(n, i); if (fault == 6 && n == 40) R((a | 0x40000000) + SIZE) = 1; }
void PUBLISH(uint32_t g, uint32_t rate, uint32_t scan, uint32_t index) { CHECK(g == G && rate == 10 && scan == 6 && index == 2); }
void POST(uint32_t g, uint32_t event) { CHECK(g == G && event == 9); R(ST + 0x1C) = 5; due = now_us + 250000; }
int CANON_REQUEST(void *arg) { target = ((uint32_t *) arg)[0x7C / 4]; return 7; }
int raw_lv_is_enabled(void) { return raw_lv; }
void *lv_raw_get_buffer(void) { return (void *)(uintptr_t) CANON_BUF; }
void call(const char *n, int v) { if (!strcmp(n, "lv_save_raw")) save_raw = v; }
static void vsync(void)
{
    if (!save_raw || fault == 2) return;
    /* the frame asked for last time is complete now */
    if (previous) { if (fault != 5 || number != 30) fill(previous, number); R(LIVE) = (previous & 0x3FFFFFFF) + (previous == CANON_BUF ? 4 * (number & 7) : 0); }
    number++;
    previous = target;
    R(ARG + 0x7C) = CANON_BUF;
    if (R(SLOT) == TABLE) CANON_REQUEST(PTR(ARG)); else CHECK(R(SLOT) == (uint32_t)(uintptr_t) table && request(PTR(ARG)) == 7);
    CHECK(R(ARG + 0x7C) == CANON_BUF);
    R(SHADOW + 0x26408) = fault == 8 && number > 40 ? 0x12340000 : target & 0x3FFFFFFF;
}
void msleep(int ms)
{
    for (; ms > 0; ms--)
    {
        now_us += 1000;
        if (due && now_us >= due)
        {
            due = 0; R(ST + 0x1C) = 6;
            if (R(G + RATE) == 10) { if (fault != 1) R(PATH) = 0x10002; }
            else if (fault != 7) R(PATH) = 0x10003;
        }
        if (R(PATH) == 0x10002 && !(now_us / 1000 % 10) && !(fault == 4 && number == 30 && !skipped++)) vsync();
    }
}
struct memSuite *shoot_malloc_suite(size_t n) { CHECK(!n); if (fault == 3) return 0; held++; return (struct memSuite *) chunk; }
void shoot_free_suite(struct memSuite *s) { CHECK(held); held--; freed++; CHECK(!((R(SHADOW + 0x26408) ^ CANON_BUF) & 0x3FFFFFFF)); }
struct memChunk *GetFirstChunkFromSuite(struct memSuite *s) { return (struct memChunk *) chunk; }
struct memChunk *GetNextMemoryChunk(struct memSuite *s, struct memChunk *c) { uint32_t (*k)[2] = (void *) c; return k[1][0] ? (void *) &k[1] : 0; }
int GetSizeOfMemoryChunk(struct memChunk *c) { return (*(uint32_t (*)[2]) c)[1]; }
void *GetMemoryAddressOfMemoryChunk(struct memChunk *c) { return (void *)(uintptr_t)(*(uint32_t (*)[2]) c)[0]; }
int get_numbered_file_name(const char *p, int n, char *out, int len) { return snprintf(out, len, p, 7); }
void *FIO_CreateFile(const char *n) { CHECK(!strcmp(n, "B:/DCIM/100EOS5D/HFR_0007.MLV")); open_files++; return &file; }
int FIO_WriteFile(void *f, const void *p, size_t n) { CHECK(held); if (fault == 9 && file_len > 9000000) return 5; file = realloc(file, file_len + n); memcpy(file + file_len, p, n); file_len += n; msleep(10); return n; }
void FIO_CloseFile(void *f) { open_files--; }
int FIO_RemoveFile(const char *n) { removed++; return 0; }
void NotifyBox(int t, char *fmt, ...) { va_list a; va_start(a, fmt); vsnprintf(said, sizeof(said), fmt, a); va_end(a); }
void task_create(const char *n, int p, int s, void (*f)(void *), void *a) { f(a); }
static uint32_t at(size_t o) { uint32_t v; memcpy(&v, file + o, 4); return v; }
static void check_file(void)
{
    size_t o = 0; int seen = 0, first = -1; uint64_t last = 0;
    CHECK(!memcmp(file, "MLVI", 4) && at(4) == 52 && at(36) == frames && at(44) == 100 && at(48) == 1);
    while (o < file_len)
    {
        uint32_t len = at(o + 4);
        CHECK(len >= 16 && o + len <= file_len && (!seen || !(o & 4095)));
        if (!memcmp(file + o, "RAWI", 4)) CHECK(len == 180 && at(o + 16) == (H << 16 | W) && at(o + 28) == H && at(o + 32) == W && at(o + 36) == OUT_PITCH);
        if (!memcmp(file + o, "EXPO", 4)) CHECK(at(o + 32) == 5000);
        if (!memcmp(file + o, "VIDF", 4))
        {
            CHECK(len == FRAME && at(o + 16) == (uint32_t) seen);
            uint64_t t; memcpy(&t, file + o + 8, 8);
            CHECK(!seen || t - last == 10000);
            last = t;
            if (first < 0) for (first = 0; first < 1000 && word(first, (TOP * PITCH + LEFT) / 4) != at(o + 32); first++);
            for (int y = 0; y < H; y++) for (int x = 0; x < OUT_PITCH / 4; x++)
                CHECK(at(o + 32 + y * OUT_PITCH + 4 * x) == word(first + seen, ((TOP + y) * PITCH + LEFT) / 4 + x));
            seen++;
        }
        o += len;
    }
    CHECK(seen == (int) frames && seen > 20);
}
int main(void)
{
    static const int want[] = { OK, E_SWITCH, E_RAW, E_MEMORY, E_FRAMES, E_FRAMES, E_FRAMES, E_BACK, E_STUCK, E_FILE };
    mem = mmap(0, 1ull << 32, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    CHECK(mem != MAP_FAILED);
    static const uint32_t rom[][2] = { { 0xFE2470AC, GMTP }, { 0xFE417C60, 0xabc00u }, { 0xFE43515C, 0xabc01u }, { 0xFE435160, 0x235B },
        { 0xFEB63044, 0xFEF24A73 }, { 0xFEB67480, 0xFEF24C08 }, { TABLE + 48, 0xFE20B0D1 }, { GMTP, G }, { G, Q }, { G + 8, ST }, { G + 12, MV },
        { ST + 4, 0xFEF24A73 }, { ST + 0x18, 23 }, { MV + 4, 0xFEF24C08 }, { MV + 0x18, 9 }, { ST + 0x1C, 6 }, { G + REQUEST, 10 }, { G + SCAN, 6 },
        { G + INDEX, 2 }, { G + READY, 0x31 }, { G + MODE, 1 }, { PATH, 0x10003 }, { SLOT, TABLE }, { SHADOW + 0x26410, (ROWS - 1) << 16 | PITCH },
        { SHADOW + 0x26408, 0x06201988 }, { 0x9FE8, SHADOW }, { 0x47BF0, 555 }, { 0x47BF4, 900 } };
    CHECK(test_init());                 /* other firmware: refused */
    for (int i = 0; i < COUNT(rom); i++) R(rom[i][0]) = rom[i][1];
    CHECK(!test_init() && menu);
    menu->update(menu, 0);
    for (int f = 0; f < COUNT(want); f++)
    {
        if (f == 8) continue;           /* last, it blocks further clips */
        fault = f;
again:
        R(PATH) = 0x10003; R(ST + 0x1C) = 6; R(G + RATE) = 0; R(SHADOW + 0x26408) = 0x06201988; R(LIVE) = 0x06201988;
        target = previous = CANON_BUF; number = due = removed = said[0] = 0; file_len = 0; busy = 0;
        CHECK(!not_ready());
        *test_config = f == 1;
        menu->select(0, 0);
        printf("fault %d: %s\n", fault, said);
        CHECK(want[fault] == OK ? !strncmp(said, "Clip saved, ", 12) : !strcmp(said, message[want[fault]]));
        CHECK(!busy && !ui && !irq && !save_raw && !open_files && R(SLOT) == TABLE && R(G + RATE) == 0);
        CHECK(held == (fault == 8) && (fault == 7 || fault == 1 || R(PATH) == 0x10003));
        if (!fault || fault == 7) check_file();
        CHECK(removed == (fault == 9));
        if (fault == 9) { fault = 8; goto again; }
        if (fault == 8) { CHECK(not_ready() == message[E_STUCK]); break; }
    }
    raw_lv = 1; stuck = 0; CHECK(strstr(not_ready(), "RAW video")); raw_lv = 0;
    R(G + REQUEST) = 0; CHECK(strstr(not_ready(), "High Frame Rate"));
    test_deinit(); CHECK(!menu);
    puts("all passed");
    return 0;
}

static unsigned fixture_mark(unsigned addr)
{
    switch (addr) {
        case 0xfe417c60: return 0xabc00u;
        case 0xfe43515c: return 0xabc01u;
        default: abort();
    }
}
