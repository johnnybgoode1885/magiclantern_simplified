/* Inject cancellation at copy and send boundaries in the actual queue. */
#include <assert.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
static unsigned now, limit, allocated, irq_depth, cancel, sending, fail_send;
static unsigned get_ms_clock(void) { return now; }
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
#include "../mirror.h"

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
    puts("mirror low memory, timer wrap, cancellation during DMA and concurrent send failure passed");
}
