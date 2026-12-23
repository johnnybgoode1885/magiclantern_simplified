#define SHARP_STOCK_SUM 0x2b7784d5u
/* PC test: the real module source against made-up camera memory. */
#define _GNU_SOURCE
#include <stdlib.h>
#include <sys/mman.h>
#include "../mv_sharp.c"

int __recording, __recording_custom, shooting_mode, lv, ml_movie, irq_off;
static int menus, right_camera = 1;
int is_camera(const char *m, const char *f) { return right_camera && !strcmp(m, "5D4") && !strcmp(f, "1.3.3"); }
void menu_add(const char *t, struct menu_entry *e, int n) { menus += !strcmp(t, "Movie") && e && n == 1; }
void menu_remove(const char *t, struct menu_entry *e, int n) { menus -= !strcmp(t, "Movie") && e && n == 1; }

#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
#define WORK 0x40010000u
static void wr32(uint32_t a, uint32_t v) { *(volatile uint32_t *)(uintptr_t) a = v; }
static void page(uint32_t a, int pages)
{
    void *want = (void *)(uintptr_t)(a & ~0xFFFu);
    CHECK(mmap(want, pages * 4096, PROT_READ | PROT_WRITE,
               MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == want);
}
static void camera(void)
{
    __recording = __recording_custom = shooting_mode = lv = 0;
    ml_movie = 1; movie_select = -1; stopping = 0; sharpening_off = 0;
    wr32(ROM_MARK_ADDR, ROM_MARK); wr32(CTRL_ADDR, ROM_MARK);
    wr32(TUNING_PTR_ADDR, TUNING_BASE); wr32(FACTORY_FLAGS, 0);
    wr32(CTRL_WORK_ADDR, WORK);
    for (int i = 0; i < TABLE_LEN; i++) wr16(TABLE_ADDR + 2 * i, i + 1);
    wr16(TABLE_ADDR - 2, 0x1234); wr16(TABLE_ADDR + 160, 0x5678);
    for (int i = 0; i < LIVE_BLOCKS; i++) {
        wr32(WORK + LIVE_ROOTS + 4 * i, WORK + 0x2000 + 0x2000 * i);
        wr16(WORK + 0x2000 + 0x2000 * i + 0x49C, 25);
        wr16(WORK + 0x2000 + 0x2000 * i + 0x177C, 25);
    }
}
static void live(int v)
{
    for (int i = 0; i < LIVE_BLOCKS; i++) {
        wr16(WORK + 0x2000 + 0x2000 * i + 0x49C, v);
        wr16(WORK + 0x2000 + 0x2000 * i + 0x177C, v);
    }
}
static enum table_state tick(void)
{
    tick_(0);
    CHECK(irq_off == 0);
    CHECK(rd16(TABLE_ADDR - 2) == 0x1234 && rd16(TABLE_ADDR + 160) == 0x5678);
    return table_check();
}
static const char *menu_says(void)
{
    static struct menu_display_info info;
    memset(&info, 0, sizeof info);
    sharpening_menu[0].update(sharpening_menu, &info);
    CHECK(strlen(info.warning) <= 60);
    return info.warning;
}
#define SAYS(x) CHECK(strstr(menu_says(), x))

int main(void)
{
    page(ROM_MARK_ADDR, 1); page(CTRL_ADDR, 1); page(TUNING_PTR_ADDR, 1);
    page(TUNING_BASE, 8); page(WORK, 20);

    /* off, back, off again; default is Canon */
    camera(); CHECK(tick() == TABLE_STOCK); CHECK(!*menu_says());
    sharpening_off = 1; CHECK(tick() == TABLE_OFF); CHECK(tick() == TABLE_OFF);
    sharpening_off = 0; CHECK(tick() == TABLE_STOCK);

    /* saved Off is applied by init; unload restores */
    sharpening_off = 1; CHECK(init_() == 0 && menus == 1); CHECK(table_check() == TABLE_OFF);
    CHECK(deinit_() == 0 && menus == 0); CHECK(table_check() == TABLE_STOCK);
    CHECK(tick() == TABLE_STOCK);

    /* wrong camera: nothing happens */
    camera(); right_camera = 0; sharpening_off = 1; CHECK(init_() != 0 && !menus);
    CHECK(table_check() == TABLE_STOCK); right_camera = 1;

    /* no writes while recording, H.264 or RAW, in either direction */
    for (int raw = 0; raw < 2; raw++) {
        int *rec = raw ? &__recording_custom : &__recording;
        camera(); sharpening_off = 1; *rec = 1;
        CHECK(tick() == TABLE_STOCK); SAYS("Recording");
        *rec = 0; CHECK(tick() == TABLE_OFF);
        sharpening_off = 0; *rec = 1; CHECK(tick() == TABLE_OFF); SAYS("Recording");
        *rec = 0; CHECK(tick() == TABLE_STOCK);
    }

    /* photo mode keeps stock; the mode switch acts at once */
    camera(); sharpening_off = 1; ml_movie = 0; CHECK(tick() == TABLE_STOCK); SAYS("Photo mode");
    uint32_t v = 2; prop_PROP_LV_MOVIE_SELECT(&v); CHECK(table_check() == TABLE_OFF);
    v = 0; prop_PROP_LV_MOVIE_SELECT(&v); CHECK(table_check() == TABLE_STOCK);
    shooting_mode = SHOOTMODE_MOVIE; CHECK(tick() == TABLE_OFF);

    /* started before Canon loaded its data */
    for (int which = 0; which < 2; which++) {
        camera(); sharpening_off = 1;
        wr32(which ? CTRL_ADDR : TUNING_PTR_ADDR, 0);
        CHECK(tick() == TABLE_NOT_LOADED); SAYS("Waiting"); CHECK(rd16(TABLE_ADDR) == 1);
        wr32(which ? CTRL_ADDR : TUNING_PTR_ADDR, which ? ROM_MARK : TUNING_BASE);
        CHECK(tick() == TABLE_OFF);
        /* Canon reloads its table: applied again */
        for (int i = 0; i < TABLE_LEN; i++) wr16(TABLE_ADDR + 2 * i, i + 1);
        CHECK(tick() == TABLE_OFF);
    }

    /* one entry differs, from stock or from off: hands off */
    for (int i = 0; i < TABLE_LEN; i++) for (int off = 0; off < 2; off++) {
        camera(); sharpening_off = off; tick(); sharpening_off = !off;
        uint16_t was = rd16(TABLE_ADDR + 2 * i);
        wr16(TABLE_ADDR + 2 * i, was + 1);
        CHECK(tick() == TABLE_CHANGED); CHECK(rd16(TABLE_ADDR + 2 * i) == was + 1);
        CHECK(rd16(TABLE_ADDR + 2 * ((i + 1) % 80)) == (off ? 0 : stock_table[(i + 1) % 80]));
        SAYS("changed by something else");
    }

    /* wrong pointers, wrong firmware, factory mode */
    uint32_t bad[][2] = {{ROM_MARK_ADDR, 1}, {CTRL_ADDR, 1}, {TUNING_PTR_ADDR, TUNING_BASE + 4}, {FACTORY_FLAGS, 0x100}};
    for (int i = 0; i < 4; i++) {
        camera(); sharpening_off = 1; wr32(bad[i][0], bad[i][1]);
        CHECK(tick() == (i == 3 ? TABLE_FACTORY_MODE : TABLE_WRONG_FIRMWARE));
        SAYS("Unavailable"); CHECK(rd16(TABLE_ADDR) == 1);
    }

    /* running picture */
    camera(); lv = 1; sharpening_off = 1; tick(); SAYS("Restart Live View");
    live(0); SAYS("Active now");
    wr16(WORK + 0x2000 * 8 + 0x177C, 25); SAYS("Restart Live View");
    live(0); sharpening_off = 0; tick(); SAYS("Restart Live View");
    live(25); CHECK(!*menu_says());
    sharpening_off = 1; tick(); live(0);
    wr32(WORK + LIVE_ROOTS + 28, 0); CHECK(live_is_off() == -1); CHECK(!*menu_says());
    wr32(CTRL_WORK_ADDR, 0); CHECK(live_is_off() == -1);

    CHECK(strlen(sharpening_menu[0].help) <= 65 && strlen(sharpening_menu[0].help2) <= 65);
    CHECK(strstr(sharpening_menu[0].help, "whatever the Picture Style"));
    puts("mv_sharp: all tests passed");
    return 0;
}
