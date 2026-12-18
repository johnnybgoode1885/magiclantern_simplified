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
static int idle(void)
{
    struct remote_raw r = {.action=REMOTE_STATUS};
    ml_notify_cbr(REMOTE_RAW_EVENT,&r);
    return r.accepted && !r.pending && !r.busy && !RECORDING && lv &&
           !sensor_cleaning && !ml_shutdown_requested && !lens_info.job_state &&
           !get_halfshutter_pressed() && is_movie_mode() && lv_movie_select==2 &&
           !gui_menu_shown() && !gui_state;
}
const uint32_t rawprobe_abi=RAWUSB_PROBE_ABI;
static uint32_t word(uint32_t a) {return *(const volatile uint32_t *)(uintptr_t)a;}
#endif

/* 5D4 1.3.3 only. Snapshot event slot eleven after a writer profile.
 * Read only the event name address, generation/occupancy and cached clock.
 * No device registers, string dereferences or changes to controller state. */
void rawprobe_run(uint32_t out[4])
{
    out[0]=out[1]=out[2]=out[3]=0;
    if (!idle()) return;
    uint32_t base=word(0x4a54);
    if (base<0x2e0000 || base>=0x300000 || (base&3)) return;
    uint32_t slot=base+10*24;
    out[0]=word(slot+12);
    out[1]=((word(slot+16)&65535)<<16)|11;
    out[2]=word(slot+20)&255;
    out[3]=word(0xa334);
}
