/* Run the real webcam handler on host and Linux qemu-arm. stdin consists
 * of the Imac1 node followed by the active pitched preview rows. stdout
 * is the PTP data and response. No ROM or camera driver is called here. */
#include <stdint.h>
#ifdef __arm__
static int syscall3(unsigned op, unsigned fd, void *p, unsigned size)
{
    register unsigned r0 __asm__("r0") = fd;
    register void *r1 __asm__("r1") = p;
    register unsigned r2 __asm__("r2") = size;
    register unsigned r7 __asm__("r7") = op;
    __asm__ volatile("svc 0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
    return (int)r0;
}
#define read(fd, p, n) syscall3(3, fd, p, n)
#define write(fd, p, n) syscall3(4, fd, p, n)
#define die(n) do { syscall3(1, n, 0, 0); __builtin_unreachable(); } while(0)
static void *memset(void *ptr, int c, unsigned n)
{
    uint8_t *p = ptr;
    while (n--) *p++ = c;
    return ptr;
}
#else
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define die(n) exit(n)
#endif
#define CHECK(e) do { if (!(e)) die(__LINE__); } while(0)
static void io(int output, void *p, unsigned left)
{
    uint8_t *data = p;
    while (left)
    {
        int n = output ? write(1, data, left) : read(0, data, left);
        CHECK(n > 0);
        data += n;
        left -= n;
    }
}
static uint32_t node[37];
static uint8_t frame[1856 * 506], dst[sizeof(frame) + 65];
static int acquired, allocated, sent, failure;
static unsigned size;
static int lv = 1, lv_paused, RECORDING, video_mode_fps = 25, video_mode_resolution;
static unsigned clock_us = 123456;
static unsigned get_us_clock(void) { return clock_us; }
static int is_movie_mode(void) { return 1; }
static int gui_menu_shown(void) { return 0; }
struct ptp_context { void *handle; int (*send_data)(void *,void *,int,int,int,int,int); };
struct ptp_msg { uint32_t param_count, param[5]; };

static uint32_t reg32(unsigned a)
{
    CHECK(a >= 0x3c8e4 && a < 0x3c8e4 + sizeof(node) && !(a & 3));
    return node[(a - 0x3c8e4)/4];
}
#define WEBCAM_READ32(a) reg32(a)
static void *fio_malloc(unsigned n)
{
    CHECK(!allocated && n == size + 63);
    if (failure == 1) return 0;
    allocated = 1;
    return dst + 1; /* deliberately unaligned */
}
static void fio_free(void *p)
{
    CHECK(p == dst + 1 && allocated && !acquired);
    allocated = 0;
}
static int hpcopy_reserve(int *ch)
{
    CHECK(!acquired && allocated);
    if (failure == 2) return -1;
    acquired = 1;
    *ch = 17;
    return 0;
}
static int xdmac_copy_sync(int ch, void *out, void *src, unsigned n)
{
    CHECK(ch == 17 && acquired && !((uintptr_t)out & 63) && n == size);
    CHECK((uintptr_t)src == node[21]);
    if (failure == 3) return -1;
    for (unsigned i = 0; i < n; ++i) ((uint8_t *)out)[i] = frame[i];
    if (failure == 4) node[21] = node[21] == 0x418d0800 ? 0x41678800 : 0x418d0800;
    if (failure == 5) lv = 0;
    if (failure == 8) clock_us += 35000;
    return 0;
}
static int hpcopy_release(int ch)
{
    CHECK(ch == 17 && acquired);
    acquired = 0;
    return failure == 6;
}
#include "../send.h"
#include "../webcam.h"
static int send_mock(void *handle, void *buf, int part, int total, int a, int b, int c)
{
    CHECK(!handle && !a && !b && !c && !sent && !acquired && allocated);
    CHECK(total == (int)size && part == total);
    if (failure == 7) return -1;
    CHECK(!failure);
    uint32_t data[] = { size + 12, 0xa1e90002, 1 };
    io(1, data, sizeof(data));
    io(1, buf, size);
    ++sent;
    return 0;
}

static int run(void)
{
    struct ptp_context ctx = {0, send_mock};
    struct ptp_msg reply;
    io(0, node, sizeof(node));
    CHECK(node[25] == 475 || node[25] == 600);
    video_mode_resolution = node[25] == 475 ? 3 : 0;
    size = 1856 * (video_mode_resolution ? 475 : 506);
    io(0, frame, size);
    uint32_t original = node[21];
    for (failure = 1; failure <= 8; ++failure)
    {
        int ok = usb_webcam_frame(&ctx, &reply);
        CHECK(ok == (failure == 4));
        CHECK(!allocated && !acquired && !sent);
        CHECK(ok ? (reply.param_count == 2 && reply.param[1] == 0) : !reply.param_count);
        node[21] = original;
        clock_us = 123456;
        lv = 1;
    }
    failure = 0;
    unsigned guarded[] = {0,1,2,3,20,21,23,24,25,27};
    for (unsigned i = 0; i < sizeof(guarded)/sizeof(guarded[0]); ++i)
    {
        node[guarded[i]] ^= 1;
        CHECK(!usb_webcam_frame(&ctx, &reply) && !allocated && !acquired);
        node[guarded[i]] ^= 1;
    }
    RECORDING = 1;
    CHECK(!usb_webcam_frame(&ctx, &reply));
    RECORDING = 0;
    lv_paused = 1;
    CHECK(!usb_webcam_frame(&ctx, &reply));
    lv_paused = 0;
    video_mode_fps = 30;
    CHECK(!usb_webcam_frame(&ctx, &reply));
    video_mode_fps = 25;
    CHECK(usb_webcam_frame(&ctx, &reply));
    CHECK(sent == 1 && !allocated && !acquired && reply.param_count == 5);
    uint32_t header[] = { 32, 0x20010003, 1 };
    io(1, header, sizeof(header));
    io(1, reply.param, sizeof(reply.param));
    return 0;
}
#ifdef __arm__
void _start(void) { die(run()); }
#else
int main(void) { return run(); }
#endif
