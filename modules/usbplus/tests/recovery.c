/* Drive production polling with simulated clock, camera and recorder state.
 * A request only increments a counter. No property operation is linked. */
#include <stdint.h>
#include <assert.h>
#include <stdio.h>
#include "../remote.h"
static unsigned now, calls, owned;
volatile uint32_t ml_5d4_debug_beat, ml_5d4_crash_count;
static unsigned assert_count, assert_hook_installed=1;
static int ml_shutdown_requested, sensor_cleaning, RECORDING, usb_transaction;
static int usb_service, usb_trace_downloading, usb_trace_state, usb_writes;
static int gui_state, battery_level_bars=2, menu, mounted, active, pending, missing;
static struct {int job_state;} lens_info;
enum {USB_PTP,USB_TRACE_IN_RAM,USB_TRACE_ARMED,USB_TRACE_WAITING};
static unsigned get_ms_clock(void) { return now; }
static unsigned cli(void) {return 0;}
static void sei(unsigned i) {(void)i;}
/* rawusb.c includes both visible and pending selector states in this gate. */
static int selector_waiting;
static int usb_extended_busy(void) {return mounted || selector_waiting;}
static int usb_blocked(void) {return RECORDING;}
static int gui_menu_shown(void) {return menu;}
static int get_halfshutter_pressed(void) {return 0;}
static int usb_enter(void) {return owned=1;}
static void usb_files_leave(void) {owned=0;}
int ml_5d4_recovery_request(void) {assert(owned); calls++; return 1;}
static void ml_notify_cbr(const char *event, struct remote_raw *r)
{
    assert(event && r->action == REMOTE_STATUS);
    r->accepted=!missing; r->busy=active; r->pending=pending;
}
#define MENU_SELECT_FUNC(name) void name(void)
#define MENU_UPDATE_FUNC(name) const char *name(void)
#define MENU_SET_VALUE(fmt,value) return value
#define NotifyBox(ms,text) ((void)0)
struct ptp_context {int x;};
struct ptp_msg {int x;};
static int rawusb_send_log(struct ptp_context *ctx, struct ptp_msg *r, uint8_t *p, unsigned n)
{
    return ctx && r && p && n == 20;
}
#include "../recovery_control.h"

static void tick(unsigned n)
{
    while (n--) {now += 1000; recovery_poll();}
}

int main(void)
{
    struct ptp_context ctx={0};
    struct ptp_msg msg={0};
    assert(recovery_control(&ctx, 0, &msg, 1));
    assert(!recovery_enable(1));
    ml_5d4_debug_beat++;
    missing=1; assert(!recovery_enable(1)); missing=0;
    assert_count++; tick(100); assert(!calls);
    recovery_select();
    assert(*recovery_update()=='A');
    tick(70); assert(recovery.stage==REC_WATCH); /* no progress observed yet */
    ml_5d4_debug_beat++; tick(1);
    tick(29); assert(recovery.stage==REC_WATCH);
    tick(1); assert(recovery.stage==REC_COUNTDOWN);
    tick(9); ml_5d4_debug_beat++; tick(1);
    assert(!calls && recovery.stage==REC_WATCH);
    assert_count++; tick(1); assert(recovery.cause==REC_CANON_ASSERT);
    selector_waiting=1; tick(15); assert(!calls && recovery.stage==REC_WAIT);
    selector_waiting=0; tick(10); assert(!calls && recovery.stage==REC_COUNTDOWN);
    menu=1; tick(1); menu=0;
    assert(!calls && recovery.stage==REC_OFF);
    assert(recovery_enable(1));
    ml_5d4_crash_count++;
    int *blockers[]={&RECORDING,&active,&pending,&mounted,&usb_transaction,&missing,
        &sensor_cleaning,&ml_shutdown_requested,&usb_trace_downloading,&gui_state,
        &lens_info.job_state,&usb_service,&usb_writes};
    for (unsigned i=0; i<sizeof(blockers)/sizeof(*blockers); ++i)
    {
        *blockers[i]=1; tick(60); assert(recovery.stage==REC_WAIT);
        *blockers[i]=0; tick(10); assert(!calls);
    }
    now += 15000; tick(1); assert(!calls && recovery.stage==REC_WAIT);
    now=UINT32_MAX-6000; tick(1); tick(10); assert(!calls);
    tick(1); assert(calls==1 && !owned && recovery.stage==REC_SPENT);
    tick(60); assert(!recovery_enable(1) && calls==1);
    recovery=(struct recovery_watch){0}; /* power cycle */
    tick(120); assert(recovery.stage==REC_OFF && calls==1);
    assert(recovery_enable(1)); ml_5d4_debug_beat++; tick(40); assert(calls==1);
    tick(1); assert(calls==2 && recovery.cause==REC_HEARTBEAT);
    puts("One-shot recovery, idle gates, cancellation, clock wrap and rearm passed");
}
