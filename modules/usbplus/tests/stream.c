/* Freestanding ARM Linux test of the production request handler and sender.
 * Mock completion registers, DMA, allocator and endpoint. Output one 20-byte
 * PTP parameter record for each successful request for Python replay. */
#include <stdint.h>
#include <stddef.h>
static void __attribute__((noreturn)) finish(int status)
{
    register int r0 asm("r0") = status;
    register int r7 asm("r7") = 1;
    asm volatile("svc 0" : : "r"(r0), "r"(r7) : "memory");
    __builtin_unreachable();
}
#define CHECK(x) do { if (!(x)) finish(__LINE__); } while (0)
static void emit(uint32_t *p)
{
    register int r0 asm("r0") = 1;
    register uint32_t *r1 asm("r1") = p;
    register int r2 asm("r2") = 20;
    register int r7 asm("r7") = 4;
    asm volatile("svc 0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
    CHECK(r0 == 20);
}

static unsigned us, ms, live, shadow, geom;
static int lv = 1, RECORDING, video_mode_resolution, video_mode_fps = 25;
static int is_movie_mode(void) { return 1; }
static int gui_menu_shown(void) { return 0; }
static unsigned get_us_clock(void) { return us; }
static unsigned get_ms_clock(void) { return ms; }
static unsigned shamem_read(uint32_t reg) { return reg == 0xd0026410 ? geom : shadow; }
static void msleep(int);
static int hpcopy_reserve(int *);
static int hpcopy_release(int);
static int xdmac_copy_sync(int, void *, void *, unsigned);
static void *fio_malloc(unsigned);
static void fio_free(void *);
struct ptp_msg { uint32_t param[5]; unsigned param_count; };
struct ptp_context { void *handle; int (*send_data)(void *, void *, int, int, int, int, int); };
#define UNCACHEABLE(x) (x)
#define USB_STREAM_LIVE() live
#include "../send.h"
#include "../stream.h"

static const uint32_t trace[][3] = {
#ifdef REPLAY
#include "trace.inc"
#else
    {0,USB_STREAM_A,USB_STREAM_B+USB_STREAM_BYTES},
    {10000,USB_STREAM_A,USB_STREAM_A+1024},
    {20000,USB_STREAM_A,USB_STREAM_A+USB_STREAM_BYTES},
    {50000,USB_STREAM_B,USB_STREAM_B+1024},
    {60000,USB_STREAM_B,USB_STREAM_B+USB_STREAM_BYTES},
    {90000,USB_STREAM_A,USB_STREAM_A+1024},
    {100000,USB_STREAM_A,USB_STREAM_A+USB_STREAM_BYTES},
#endif
};
static unsigned pos;
static void use_sample(void)
{
    us = trace[pos][0];
    shadow = trace[pos][1];
    live = trace[pos][2];
}
enum { OK, NO_RAM, RESERVE, COPY, RELEASE, TEAR, SLOW, MODE, SEND, STALLED, BAD_SHADOW };
static int failure, reserved, allocated, sends;
static void msleep(int delay)
{
    CHECK(delay > 0);
    if (failure == STALLED || pos+1 == sizeof(trace)/sizeof(trace[0]))
        us += 10000;
    else { pos++; use_sample(); }
}
static int hpcopy_reserve(int *ch)
{
    CHECK(!reserved);
    if (failure == RESERVE) return 1;
    *ch = 3;
    reserved = 1;
    return 0;
}
static int hpcopy_release(int ch)
{
    CHECK(reserved && ch == 3);
    reserved = 0;
    return failure == RELEASE;
}
static uint8_t ram[USB_STREAM_BYTES + 64] __attribute__((aligned(64)));
static void *fio_malloc(unsigned n)
{
    CHECK(n == sizeof(ram)-1 && !allocated);
    if (failure == NO_RAM) return NULL;
    allocated = 1;
    return ram+1;
}
static void fio_free(void *p)
{
    CHECK(allocated && !reserved && p == ram+1);
    allocated = 0;
}
static int xdmac_copy_sync(int ch, void *dst, void *src, unsigned bytes)
{
    CHECK(reserved && ch == 3 && allocated && bytes == USB_STREAM_BYTES);
    CHECK(dst == ram+64);
    CHECK((uintptr_t)src == ((live - USB_STREAM_BYTES) | 0x40000000u));
    uint8_t value = (live == USB_STREAM_A + USB_STREAM_BYTES) ? 0x55 : 0xaa;
    for (unsigned i = 0; i < bytes; i++) ((uint8_t *)dst)[i] = value;
    if (failure == TEAR) live -= 512;
    if (failure == MODE) RECORDING = 1;
    us += failure == SLOW ? 40000 : 12300;
    return failure == COPY;
}
static int send_data(void *handle, void *src, int n, int total, int a, int b, int c)
{
    CHECK(!handle && !a && !b && !c && !reserved && allocated && src == ram+64);
    CHECK(n == total && total == USB_STREAM_BYTES);
    CHECK(failure == OK || failure == SEND);
    sends++;
    return failure == SEND;
}
static struct ptp_context ptp = { NULL, send_data };
static struct ptp_msg result;
static int request(int cmd)
{
    return usb_stream_request(&ptp, USB_STREAM_PAGE | cmd, &result, 1);
}
void _start(void)
{
    geom = USB_STREAM_GEOM;
    use_sample();
    CHECK(!request(2));
    CHECK(!usb_stream_request(&ptp,USB_STREAM_PAGE|1,&result,0));
    lv = 0;
    CHECK(!request(1));
    lv = 1;
    geom = 0;
    CHECK(!request(1));
    geom = USB_STREAM_GEOM;
    CHECK(request(1) && result.param_count == 5);
    emit(result.param);
    CHECK(!request(1));
    for (unsigned i = 1; i <= 3; i++)
    {
        CHECK(request(2) && result.param_count == 5 && result.param[1] == i);
        emit(result.param);
    }
    CHECK(sends == 3 && request(0) && !allocated && result.param_count == 1);
    CHECK(request(0));
    ms = 0xffffff00;
    CHECK(request(1));
    ms += 1999;
    usb_stream_poll();
    CHECK(usb_stream_active());
    ms++;
    usb_stream_poll();
    CHECK(!allocated && !usb_stream_active());
    for (failure = NO_RAM; failure <= BAD_SHADOW; failure++)
    {
        pos = 0;
        use_sample();
        RECORDING = 0;
        if (failure == NO_RAM) { CHECK(!request(1)); continue; }
        CHECK(request(1));
        if (failure == BAD_SHADOW) shadow = 0;
        CHECK(!request(2) && !allocated && !reserved && !result.param_count);
    }
    finish(0);
}
