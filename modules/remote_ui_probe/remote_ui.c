/* Bounded photo-mode control self-test. No settings, shutter or record commands. */
#ifndef UI_TEST
#include "dryos.h"
#include "propvalues.h"
#include "menu.h"
#include "debug.h"
#include "tasks.h"
#include "../rawusb/rawprobe.h"
/* 5D4.133 gui.h, BGMT_LV shares the movie record button. */
#define PHOTO_LV_KEY 0x1E
extern void fake_simple_button(int code);
#endif
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
static int attempted;

static int photo_idle(void)
{
    return !RECORDING && !sensor_cleaning && !ml_shutdown_requested &&
           !get_halfshutter_pressed() && !is_movie_mode() && lv_movie_select == 1;
}

void rawprobe_run(uint32_t result[4])
{
    result[0] = 0x55495431;
    result[1] = result[2] = result[3] = 0;
    if (attempted || !photo_idle() || gui_state || lv || gui_menu_shown()) return;
    attempted = 1;
    result[1] = 1;
    fake_simple_button(PHOTO_LV_KEY);
    msleep(2200);
    if (lv && photo_idle() && !gui_menu_shown())
    {
        result[1] |= 2;
        fake_simple_button(PHOTO_LV_KEY);
        msleep(1800);
    }
    if (!lv && !gui_state && photo_idle() && !gui_menu_shown())
    {
        result[1] |= 4;
        gui_open_menu();
        msleep(900);
        if (gui_menu_shown() && photo_idle())
        {
            result[1] |= 8;
            gui_stop_menu();
            msleep(900);
        }
    }
    result[2] = (!!lv) | (!!gui_menu_shown() << 1) | (!!RECORDING << 2);
    result[3] = gui_state;
}
