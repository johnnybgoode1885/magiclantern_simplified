#include "framing.h"

static int framing;
static struct frame_ticks ticks;
static struct menu_entry framing_menu[] = {{
    .name = "Movie framing", .priv = &framing, .max = 6,
    .choices = CHOICES("OFF", "2.39:1", "2:1", "1.85:1", "4:3", "1:1", "9:16"),
    .help = "Corner guides for normal FHD and DCI 4K movie LCD view.",
    .help2 = "Estimates from Canon preview. RAW crop may differ.",
}};

static void framing_poll(void)
{
    if (gui_menu_shown()) return;
    if (!framing && !ticks.mode) return;
    unsigned mode = framing && can_draw() && LV_NON_PAUSED && !hdmi_code &&
        lv_dispsize == 1 && is_movie_mode() && !get_halfshutter_pressed()
        ? frame_mode(framing,video_mode_resolution) : 0;
    if ((mode || ticks.mode) && frame_paint(&ticks,bmp_vram(),BMPPITCH,mode,COLOR_CYAN))
        ml_refresh_display_needed = 1;
}
