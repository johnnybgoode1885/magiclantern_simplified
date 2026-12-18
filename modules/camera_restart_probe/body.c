#ifndef MENU_TEST
#include "dryos.h"
#include "propvalues.h"
#include "menu.h"
#include "debug.h"
#include "tasks.h"
#include "lens.h"
#include "mem.h"
#include "ml-cbr.h"
#include "../rawusb/rawprobe.h"
#include "../usbplus/remote.h"
extern int ml_5d4_recovery_request(void);
const uint32_t rawprobe_abi=RAWUSB_PROBE_ABI;
#endif

/* Explicitly authorized 5D4 cold module reload only. Never automatically
 * retry a rejected request, or start a timer or a background task. */
static int consumed;
void rawprobe_run(uint32_t out[4])
{
    out[0]=out[1]=out[2]=out[3]=0;
    if (consumed) return;
    consumed=1;
    struct remote_raw r = {.action=REMOTE_STATUS};
    ml_notify_cbr(REMOTE_RAW_EVENT,&r);
    if (!r.accepted || r.pending || r.busy || RECORDING || !lv ||
        sensor_cleaning || ml_shutdown_requested || lens_info.job_state ||
        get_halfshutter_pressed() || !is_movie_mode() || lv_movie_select!=2 ||
        gui_menu_shown() || gui_state || battery_level_bars<2) return;
    out[0]=1;
    out[1]=ml_5d4_recovery_request();
}
