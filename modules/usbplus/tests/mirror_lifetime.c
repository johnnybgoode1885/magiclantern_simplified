/* Inject cancellation at copy and send boundaries in the actual queue. */
#include <assert.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
static unsigned now, limit, allocated, irq_depth, cancel, sending, fail_send;
static void poll_races(void);
/* The USB task may refresh the poll time right after the recorder read the clock. */
static unsigned get_ms_clock(void) { unsigned t = now; poll_races(); return t; }
static unsigned cli(void) { assert(!irq_depth); return irq_depth++; }
static void sei(unsigned prior) { assert(irq_depth == 1 && !prior); irq_depth = 0; }
static void *fio_malloc(unsigned n)
{
    assert(!irq_depth);
    if (allocated == limit) return NULL;
    allocated++;
    return malloc(n);
}
static void fio_free(void *p)
{
    assert(!irq_depth && p && allocated && !sending);
    allocated--;
    free(p);
}
#define UNCACHEABLE(x) (x)
struct ptp_msg { unsigned param_count, param[5]; };
struct ptp_context { int stub; };
static int hpcopy_reserve(int *ch) { *ch = 12; return 0; }
static int hpcopy_release(int ch) { assert(ch == 12); return 0; }
static int xdmac_copy_sync(int, void *, void *, unsigned);
static int usb_send_buffer(struct ptp_context *, const void *, unsigned);
#include "../usb_only.h"
static unsigned supported, locked, recorder, waited;
static void msleep(unsigned n) { assert(!irq_depth && locked); waited+=n; }
static int usb_only_lock(void) { assert(!locked); return locked=supported; }
static void usb_only_unlock(void) { assert(locked); locked=0; }
static void ml_notify_cbr(const char *event, void *data)
{
    struct usb_only_request *r=data;
    assert(!strcmp(event,USB_ONLY_EVENT) && r->abi==USB_ONLY_ABI && locked);
    r->accepted=recorder;
}
#include "../mirror.h"

static int race;
static void poll_races(void) { if (race) { race = 0; now += 2; mirror.last_ms = now; } }

static uint8_t data[1024];
static int xdmac_copy_sync(int ch, void *dst, void *src, unsigned n)
{
    assert(ch == 12 && mirror.copying && !irq_depth);
    if (cancel) {
        usb_mirror_close();
        assert(allocated && mirror.state == MIRROR_CLOSING);
    }
    memcpy(dst,src,n);
    return 0;
}
static int usb_send_buffer(struct ptp_context *ctx, const void *src, unsigned n)
{
    (void)ctx;
    assert(!irq_depth && n == sizeof(data));
    sending = 1;
    unsigned was = mirror_hash(src,n);
    if (fail_send) {
        memset(data, 42, sizeof(data));
        usbplus_lj_v1(2, data, n, 0);
        assert(mirror_hash(src,n) == was);
    }
    sending = 0;
    return !fail_send;
}
int main(void)
{
    struct ptp_msg msg;
    usbplus_lj_v1(0, NULL, 0, 0);
    limit = 1;
    assert(!mirror_request(NULL, MIRROR_BASE+1, &msg, 1));
    assert(!allocated && !usb_mirror_active());
    limit = 2;
    now = UINT32_MAX - 10;
    assert(mirror_request(NULL, MIRROR_BASE+1, &msg, 1));
    now += 3001;
    usb_mirror_poll();
    assert(!allocated && !usb_mirror_active());
    assert(mirror_request(NULL, MIRROR_BASE+1, &msg, 1));
    usbplus_lj_v1(1, data, sizeof(data), 0);
    cancel = 1;
    usbplus_lj_v1(2, data, sizeof(data), 0);
    assert(!mirror.copying && allocated == 2 && mirror.state == MIRROR_CLOSING);
    usb_mirror_poll();
    assert(!allocated && !usb_mirror_active());
    cancel = 0;
    assert(mirror_request(NULL, MIRROR_BASE+1, &msg, 1));
    usbplus_lj_v1(1, data, sizeof(data), 0);
    fail_send = 1;
    assert(!mirror_request(NULL, MIRROR_BASE+2, &msg, 1));
    assert(!allocated && !usb_mirror_active());
    assert(!mirror_request(NULL,MIRROR_BASE+3,&msg,1)); /* no core */
    supported=1;
    assert(!mirror_request(NULL,MIRROR_BASE+3,&msg,1)); /* no recorder */
    assert(!locked && !allocated);
    recorder=1;
    for (int i=0;i<3;i++) {
        assert(mirror_request(NULL,MIRROR_BASE+3,&msg,1) && locked);
        assert(usb_only_publish(1,data,sizeof(data),0));
        race=1; /* a poll in between must not end the take */
        assert(usb_only_publish(0,NULL,0,0) && !race);
        race=1;
        usb_mirror_poll();
        assert(mirror.state==MIRROR_LIVE && !race);
        if (i==0) now+=3001;
        if (i==1) usb_mirror_close();
        if (i==2) {
            for (int j=0;j<3;j++) assert(usb_only_publish(3,data,sizeof(data),0));
            assert(!usb_only_publish(3,data,sizeof(data),0));
            assert(waited==250 && mirror.fault==1);
            usb_mirror_close();
        }
        usb_mirror_poll();
        assert(locked && allocated && !usb_only_publish(0,NULL,0,0));
        mirror.state = i == 2 ? MIRROR_LIVE : mirror.state;
        assert(usb_only_publish(5,NULL,1u<<10,0));
        if (i==2) { assert(mirror.state==MIRROR_FAILED && mirror.fault==(4|1u<<18)); usb_mirror_close(); }
        usb_mirror_poll();
        assert(!locked && !allocated && !usb_mirror_active());
    }
    puts("USB-only guard, refusal, timeout, disconnect and queue exhaustion passed");
    puts("mirror low memory, timer wrap, cancellation during DMA and concurrent send failure passed");
}
