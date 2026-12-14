#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <assert.h>
static int usb_transition_active, rawprobe_running, rawusb_stopping, lv, busy, fail;
static int rawusb_mlv_busy(void) { return busy; }
static uint32_t get_us_clock(void) { static uint32_t t = 0xfffffff0; return t++; }
#define fio_malloc malloc
#define fio_free free
struct ptp_msg { unsigned param[5], param_count; };
struct ptp_context { void *handle; int (*send_data)(void*,void*,int,int,int,int,int); };
#include "../ram_bench.h"
static unsigned total, sent;
static int send_part(void *h, void *p, int len, int size, int a, int b, int c)
{
    assert(len == 65536 && size == (sent ? 0 : (int)total));
    if (fail) return 1;
    sent += len;
    return fwrite(p, 1, len, stdout) != (size_t)len;
}
int main(void)
{
    struct ptp_context ctx = {NULL, send_part};
    struct ptp_msg resp = {0};
    busy = 1;
    assert(!rawusb_ram_bench(&ctx,RAWUSB_RAM_PAGE,&resp));
    busy = 0;
    assert(!rawusb_ram_bench(&ctx,RAWUSB_RAM_PAGE+4,&resp));
    fail = 1;
    total = 65536;
    assert(!rawusb_ram_bench(&ctx,RAWUSB_RAM_PAGE,&resp));
    fail = 0;
    for (unsigned m = 0; m < 4; m++)
    {
        sent = 0;
        total = (unsigned[]){1,16,64,256}[m]*65536;
        unsigned page = RAWUSB_RAM_PAGE | ((m+1)<<8) | m;
        assert(rawusb_ram_bench(&ctx,page,&resp));
        assert(sent == total && resp.param_count == 5 && resp.param[0] == page &&
               resp.param[1] == total && resp.param[3] == 1);
    }
}
