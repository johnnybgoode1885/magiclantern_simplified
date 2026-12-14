/* Exercise callback recycling without a USB device. Link against libusb
 * for allocation only. No transfers reach the host controller. */
#define main benchmark_main
#define libusb_submit_transfer submit_mock
#define libusb_handle_events events_mock
#include "../../../tools/5d4_usb_async.c"
#undef main
#include <assert.h>

static struct libusb_transfer *pending[SLOTS];
static unsigned head, tail, offset, fail_at;

int submit_mock(struct libusb_transfer *x)
{
    assert(tail - head < SLOTS);
    assert(x->buffer==(unsigned char*)buffer+offset);
    offset+=x->length;
    pending[tail++%SLOTS]=x;
    return 0;
}
int events_mock(libusb_context *unused)
{
    (void)unused;
    assert(head<tail);
    struct libusb_transfer *x=pending[head++%SLOTS];
    x->actual_length=x->buffer==(unsigned char*)buffer+payload?12:x->length;
    x->status=head==fail_at?LIBUSB_TRANSFER_TIMED_OUT:LIBUSB_TRANSFER_COMPLETED;
    x->callback(x);
    return 0;
}
int main(void)
{
    payload=MAX_BYTES;
    for(int i=0;i<SLOTS;i++) pool[i]=libusb_alloc_transfer(0);
    for(unsigned size=65536;size<=1048576;size*=16) {
        for(unsigned depth=1;depth<=SLOTS;depth*=2) {
            for(unsigned fault=0;fault<2;fault++){
                head=tail=offset=0;
                fail_at=fault?10:0;
                assert(receive_data(depth,size)==!fault);
                assert(head==tail);
                if(!fault) assert(head==payload/size+1);
            }
        }
    }
    for(int i=0;i<SLOTS;i++) libusb_free_transfer(pool[i]);
    puts("queue order and timeout draining passed");
}
