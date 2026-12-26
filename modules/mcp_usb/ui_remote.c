/* The camera's own screen, buttons and touch over USB, for the menus. 5D4 1.3.3 only.
 *
 * Buttons take the path of the real ones: Canon's switch binder calls
 * GUI_Control(code, 0, 1) for a press (FE10A1AA). A tap takes the path of Canon's touch
 * dispatcher (FE337188), which calls GUI_Control(0x67 + type, {0, event, 0}, 12) with the
 * point already scaled to 720 x 480. */
#ifndef MCP_HOST
#define ML_5D4_GUI_CONTROL
#include "mcp_priv.h"
#include "dryos.h"
#include "menu.h"
#include "module.h"
#include "bmp.h"
#include "vram.h"
#include "powersave.h"
#include "property.h"
#include "shoot.h"

extern struct semaphore *winsys_sem;
extern int icu_uilock;
#define UI_CONTROL(code, object, argument) GUI_Control(code, (void *)(object), argument)

/* struct MARV of DIGIC 7 */
struct ui_surface {
    uint32_t signature;
    uint8_t *bitmap_data, *opacity_data;
    uint32_t flags, width, height;
    void *pmem;
};

#define CANON_TAB_CURRENT (*(volatile uint32_t *) 0x468B4)  /* type of the open tab */
#define CANON_MENU_MODE   2                                 /* get_gui_mode() */
#define SCREEN_X 120                                        /* the LCD's part of the 960 x 540 surface */
#define SCREEN_Y 30

/* What Canon's dispatcher fills in, after its scaling. */
struct ui_touch {
    uint32_t type;                  /* 0 down, 1 up, 2 move */
    int16_t start_x, start_y;
    int32_t start_id;
    uint32_t start_time;
    int16_t x, y;
    int32_t id;
    uint32_t time;
    uint32_t taps;
    uint32_t extra;
};
_Static_assert(sizeof(struct ui_touch) == 36, "Canon touch event");

static int ui_last_ms;
static int ui_used;

int plat_ui_recent(void) { return ui_used && get_ms_clock() - ui_last_ms < 3000; }

const char *plat_ui_refused(void)
{
    if (RECORDING || RECORDING_RAW) return "the camera is recording";
    if (ml_shutdown_requested) return "the camera is switching off";
    if (icu_uilock & 0xFFFF & ~UILOCK_SHUTTER) return "Canon has locked the camera's buttons";
    return 0;
}

void plat_ui_state(struct mcp_ui_state *s)
{
    s->gui_mode = get_gui_mode();
    s->ml = gui_menu_shown() ? 1 : 0;
    s->menu = s->ml || s->gui_mode == CANON_MENU_MODE;
    s->tab = (int)CANON_TAB_CURRENT;
    s->display = display_is_on() ? 1 : 0;
}

static void ui_mark(void)
{
    ui_last_ms = get_ms_clock();
    ui_used = 1;
}

int plat_ui_button(int press, int release)
{
    if (plat_ui_refused()) return -1;
    ui_mark();
    UI_CONTROL(press, 0, 1);
    msleep(40);
    if (release >= 0) {
        UI_CONTROL(release, 0, 1);
        msleep(20);
    }
    ui_mark();
    return 0;
}

int plat_ui_tap(int x, int y)
{
    static struct ui_touch ring[8];         /* Canon keeps the pointers in its queue */
    static uint32_t box[8][3];
    static int next;
    int t;
    if (plat_ui_refused()) return -1;
    ui_mark();
    t = get_ms_clock();
    for (int up = 0; up < 2; up++) {
        struct ui_touch *e = &ring[next];
        uint32_t *b = box[next];
        next = (next + 1) & 7;
        memset(e, 0, sizeof(*e));
        e->type = (uint32_t)up;
        e->start_x = e->x = (int16_t)x;
        e->start_y = e->y = (int16_t)y;
        e->start_time = (uint32_t)t;
        e->time = (uint32_t)get_ms_clock();
        e->taps = 1;
        b[0] = b[2] = 0;                    /* one finger */
        b[1] = (uint32_t)e;
        UI_CONTROL(0x67 + up, b, 12);
        msleep(up ? 20 : 80);
    }
    ui_mark();
    return 0;
}

/* Uncached memory gives eight words at a time as fast as one. */
static void ui_copy(uint32_t *to, const uint32_t *from, int words)
{
    for (; words > 0; words -= 8)
        asm volatile("ldmia %0!, {r3-r6, r8-r10, r12}\n stmia %1!, {r3-r6, r8-r10, r12}\n"
                     : "+r"(from), "+r"(to) : : "r3", "r4", "r5", "r6", "r8", "r9", "r10", "r12", "memory");
}

/* Runs of equal pixels, one word each: blue, green, red, length - 1. Never more than one word a pixel.
 * With out == 0 this only measures and hashes. Returns the words needed, or -1. */
int plat_ui_screen(uint32_t *out, int cap, uint32_t *hash)
{
    static uint32_t row[MCP_UI_W];
    struct semaphore *sem = winsys_sem;
    const struct ui_surface *surface;
    const uint32_t *pixels;
    uint32_t h = 2166136261u;
    int n = 0;
    if (!sem || take_semaphore(sem, 200)) return -1;
    surface = *(const struct ui_surface *volatile *)0xfdf8;       /* _rgb_vram_info */
    if (!surface || ((uint32_t)surface & 3) || surface->signature != 0x5652414d || !surface->bitmap_data ||
        surface->width != 960 || surface->height != 540) {
        give_semaphore(sem);
        return -1;
    }
    pixels = (const uint32_t *)UNCACHEABLE(surface->bitmap_data) + SCREEN_Y * 960 + SCREEN_X;
    for (int y = 0; y < MCP_UI_H; y++) {
        ui_copy(row, pixels + y * 960, MCP_UI_W);
        for (int x = 0; x < MCP_UI_W; ) {
            uint32_t p = row[x], word;
            int run = 1;
            while (x + run < MCP_UI_W && run < 256 && row[x + run] == p) run++;
            x += run;
            if ((p >> 24) < 0x80) p = 0;                    /* Live View shows through here */
            word = (p & 0xFFFFFF) | (uint32_t)(run - 1) << 24;
            if (out && n < cap) out[n] = word;
            n++;
            h = (h ^ word) * 16777619u;
        }
    }
    give_semaphore(sem);
    if (hash) *hash = h;
    return n;
}
#endif
