/* Offline producer to receiver. libusb only allocates transfer descriptors.
 * Run the real 4 MiB camera pattern source and serial PTP command loop. */
#include <pthread.h>
#include <stdatomic.h>
#include <assert.h>
#include <sched.h>
static atomic_int held, second_ready;
static void *(*real_check)(void *);
static void *delayed(void *arg) {
    while (!atomic_load(&second_ready))
        sched_yield();
    struct timespec delay = {0, 8000000};
    nanosleep(&delay, NULL);
    void *ret = real_check(arg);
    atomic_store(&held, 0);
    return ret;
}
static int test_create(pthread_t *th, const pthread_attr_t *at, void *(*fn)(void *), void *arg) {
    if (!atomic_load(&held))
        return pthread_create(th, at, fn, arg);
    real_check = fn;
    return pthread_create(th, at, delayed, arg);
}
#define pthread_create test_create
#define main benchmark_main
#define libusb_submit_transfer mock_submit
#define libusb_handle_events mock_events
#define libusb_bulk_transfer mock_bulk
#include "../../../tools/5d4_usb_async.c"
#undef main
#undef pthread_create

#define TSKMON_MAX_TASKS 128
typedef struct {
    unsigned microseconds;
} taskload_t;
static int RECORDING, lv = 1;
static unsigned get_us_clock(void) { return now_ns() / 1000; }
static const char *get_task_name_from_id(unsigned i) {
    (void)i;
    return "test";
}
static int get_current_task_id(void) { return 2; }
static void tskmon_update_loads(taskload_t *p) { (void)p; }
static void *fio_malloc(unsigned n) { return malloc(n); }
static void fio_free(void *p) { free(p); }
struct ptp_msg {
    unsigned param[5], param_count;
};
struct ptp_context {
    void *handle;
    int (*send_data)(void *, void *, int, int, int, int, int);
};
#include "../reuse.h"

enum fault { GOOD, SHORT_READ, TIMEOUT_READ, CORRUPT, FINAL_BAD, BAD_ID, MODE_CHANGE };
static enum fault fault;
static unsigned calls, sent, nread, head, tail, releases;
static struct ptp_msg status;
static struct libusb_transfer *pending[SLOTS];

static int part(void *h, void *data, int len, int total, int x, int y, int z) {
    (void)h;
    (void)x;
    (void)y;
    (void)z;
    assert((unsigned)len == (payload - sent < 4194304 ? payload - sent : 4194304) &&
           (unsigned)total == (sent ? 0 : payload));
    assert(sent + len <= payload);
    memcpy((unsigned char *)(buffer + 3) + sent, data, len);
    sent += len;
    return 0;
}
int mock_bulk(libusb_device_handle *h, unsigned char ep, unsigned char *p, int size, int *actual,
              unsigned timeout) {
    (void)h;
    (void)timeout;
    uint32_t *w = (void *)p;
    if (ep == 2) {
        assert(head == tail && size == 16 && w[1] == ((unsigned)OP << 16 | 1) && w[2] == tid);
        unsigned page = w[3];
        status = (struct ptp_msg){0};
        if (page == REUSE + 15) {
            status = (struct ptp_msg){{REUSE, 2, capacity, 0, lv}, 5};
        } else {
            if (page == REUSE)
                releases++;
            if (page > REUSE + 15) {
                calls++;
                if (calls >= 3)
                    assert(!atomic_load(&held));
                assert(page == (REUSE | (((calls - 1) % 255 + 1) << 8) |
                                (payload == WIDE10 ? 0x64 : 0x63)));
                assert((buffer == primary) == (calls % 2 == 1));
                nread = sent = 0;
                buffer[0] = payload + 12;
                buffer[1] = (unsigned)OP << 16 | 2;
                buffer[2] = tid;
            }
            struct ptp_context ctx = {NULL, part};
            assert(reuse_request(&ctx, page, &status));
            if (page > REUSE + 15) {
                assert(sent == payload);
                if (fault == CORRUPT && calls == 1)
                    buffer[3] ^= 1;
                if (fault == FINAL_BAD && calls == 256)
                    buffer[payload / 4 + 2] ^= 1;
                if (fault == BAD_ID && calls == 2)
                    buffer[2]--;
                if (fault == MODE_CHANGE && calls == 2)
                    status.param[4] = 0;
            }
        }
        *actual = size;
    } else {
        if (calls == 2)
            atomic_store(&second_ready, 1);
        assert(ep == 0x81 && head == tail && size >= 32);
        w[0] = *actual = 12 + 4 * status.param_count;
        w[1] = 0x20010003;
        w[2] = tid;
        memcpy(w + 3, status.param, status.param_count * 4);
    }
    return 0;
}
int mock_submit(struct libusb_transfer *x) {
    assert(tail - head < SLOTS && x->buffer == (unsigned char *)buffer + nread);
    pending[tail++ % SLOTS] = x;
    nread += x->length;
    return 0;
}
int mock_events(libusb_context *ctx) {
    (void)ctx;
    assert(head < tail);
    struct libusb_transfer *x = pending[head++ % SLOTS];
    x->status = LIBUSB_TRANSFER_COMPLETED;
    int remaining = payload + 12 - (x->buffer - (unsigned char *)buffer);
    assert(remaining > 0 && x->length % 1024 == 0);
    x->actual_length = remaining > 1048576 ? 1048576 : remaining;
    assert(x->length >= x->actual_length);
    if (calls == 2 && head == 21) {
        if (fault == SHORT_READ)
            x->actual_length--;
        if (fault == TIMEOUT_READ)
            x->status = LIBUSB_TRANSFER_TIMED_OUT;
    }
    if (x->status == LIBUSB_TRANSFER_TIMED_OUT)
        atomic_store(&second_ready, 1);
    x->callback(x);
    return 0;
}
int main(void) {
    for (int i = 0; i < SLOTS; i++)
        assert((pool[i] = libusb_alloc_transfer(0)));
    for (int wide = 0; wide <= 1; wide++)
        for (fault = GOOD; fault <= MODE_CHANGE; fault++) {
            tid = head = tail = calls = releases = 0;
            atomic_store(&second_ready, 0);
            atomic_store(&held, fault == GOOD || fault == TIMEOUT_READ);
            assert(pipeline(wide) == (fault == GOOD));
            if (fault == GOOD)
                report_pipeline();
            assert(calls == ((fault == GOOD || fault == FINAL_BAD) ? 256
                             : fault == BAD_ID                     ? 3
                                                                   : 2));
            assert(!atomic_load(&held) && head == tail && buffer == primary && !source &&
                   releases == 1);
        }
    for (int i = 0; i < SLOTS; i++)
        libusb_free_transfer(pool[i]);
    puts("4 GiB and exact RAW10-size patterns, seed wrap, failure draining and final verification "
         "passed");
}
