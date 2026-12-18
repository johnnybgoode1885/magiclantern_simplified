#include <assert.h>
#include <stdint.h>
#define UI_TEST
#define RAWUSB_PROBE_ABI 1
#define PHOTO_LV_KEY 0x1e
static int lv_movie_select=1, lv, gui_state, sensor_cleaning, ml_shutdown_requested;
static int RECORDING, menu, clicks, change;
static int get_halfshutter_pressed(void) {return 0;}
static int is_movie_mode(void) {return lv_movie_select == 2;}
static int gui_menu_shown(void) {return menu;}
static void gui_open_menu(void) {menu=1;}
static void gui_stop_menu(void) {menu=0;}
static void fake_simple_button(int key) {assert(key==PHOTO_LV_KEY && !is_movie_mode()); clicks++; lv=!lv;}
static void msleep(int ms) {if (change && ms==2200) lv_movie_select=2;}
#include "remote_ui.c"
int main(void)
{
    uint32_t r[4];
    RECORDING=1; rawprobe_run(r); assert(!clicks && !r[1]);
    RECORDING=0; lv_movie_select=2; rawprobe_run(r); assert(!clicks && !r[1]);
    lv_movie_select=1; rawprobe_run(r); assert(clicks==2 && r[1]==15 && !r[2]);
    rawprobe_run(r); assert(clicks==2 && !r[1]);
    attempted=0; change=1; rawprobe_run(r); assert(clicks==3 && r[1]==1 && lv);
}
