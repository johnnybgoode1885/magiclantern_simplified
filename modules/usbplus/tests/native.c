/* No physical device. Mock only libusb submission and completion. */
#define libusb_submit_transfer submit_mock
#define libusb_handle_events events_mock
#define libusb_bulk_transfer bulk_mock
#include "../../../tools/usb5d4_native.c"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static struct libusb_transfer *pending[2];
static unsigned head, tail, total, fault, first_reply, submitted;
static unsigned char frame[17*STEP];

int bulk_mock(libusb_device_handle *dev, unsigned char ep, unsigned char *dst, int len,
              int *got, unsigned timeout)
{
    assert(!dev && ep == 0x81 && dst == frame && timeout == 5000 && len <= STEP);
    memcpy(dst, &total, 4);
    dst[4] = first_reply ? 3 : 2;
    dst[5] = 0;
    *got = first_reply ? 12 : ((unsigned)len < total ? (unsigned)len : total);
    submitted = *got;
    return 0;
}
int submit_mock(struct libusb_transfer *x)
{
    assert(tail-head < 2 && x->buffer == frame+submitted && !(x->length % 1024));
    assert(x->length <= STEP && x->timeout == 5000 && x->endpoint == 0x81);
    if (fault == 1 && tail == 1) return LIBUSB_ERROR_IO;
    pending[tail++%2] = x;
    submitted += x->length;
    return 0;
}
int events_mock(libusb_context *unused)
{
    (void)unused;
    assert(head < tail);
    struct libusb_transfer *x = pending[head++%2];
    int left = total - (x->buffer-frame);
    x->actual_length = left < x->length ? left : x->length;
    if (head == 1 && fault == 2) --x->actual_length;
    x->status = head == 1 && fault == 3 ? LIBUSB_TRANSFER_TIMED_OUT : LIBUSB_TRANSFER_COMPLETED;
    x->callback(x);
    return 0;
}
int main(void)
{
    struct camera cam = {0};
    for (int i = 0; i < 2; i++) cam.pool[i] = libusb_alloc_transfer(0);
    unsigned sizes[] = {12, 32, 939148, STEP, STEP+12, 2823552+12, 16*STEP+12};
    for (unsigned i = 0; i < sizeof(sizes)/sizeof(*sizes); ++i) {
        total = sizes[i];
        int capacity = (total + 1023) & ~1023;
        for (first_reply = 0; first_reply <= 1; first_reply++) {
            unsigned max_fault = first_reply || total <= 2*STEP ? 0 : 3;
            for (fault = 0; fault <= max_fault; fault++) {
                head = tail = 0;
                int got = usb5d4_read(&cam, frame, capacity, 5000);
                assert(got == (fault ? LIBUSB_ERROR_IO : (first_reply ? 12 : (int)total)));
                assert(head == tail);
                if (!fault && !first_reply && total > STEP) assert(submitted == (unsigned)capacity);
            }
        }
    }
    for (int i = 0; i < 2; i++) libusb_free_transfer(cam.pool[i]);
    puts("native queue, early refusal, timeout, short transfer and submit failure passed");
}
