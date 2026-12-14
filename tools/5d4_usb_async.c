/* Linux 5D4 benchmark. Queue data reads only, never concurrent PTP commands.
 * cc -O2 -Wall -Wextra -Werror 5d4_usb_async.c -pthread -lusb-1.0 -o ./usb5d
 * ./usb5d --test | --pipeline | --wide10 | --interleave | --interleave-long | --steady 4 | --baseline | --rawusb | --usbbnch | --long | --profile 1|2|4 |
 * --reuse 1|2|4 Requires the verified 5D4 PTP layout (interface 0, endpoints 81/02).
 */
#include <endian.h>
#include <libusb-1.0/libusb.h>
#include <stdint.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if __BYTE_ORDER != __LITTLE_ENDIAN
#error Little endian host required
#endif
enum { WIDE10 = 4960 * 2616 * 10 / 8, CHUNK = 65536, MAX_BYTES = 16 * 1024 * 1024, COUNT = MAX_BYTES / CHUNK + 1, TIMEOUT = 5000 };
static unsigned payload = 4 * 1024 * 1024;
static uint32_t primary[COUNT * CHUNK / 4], response[256];
static uint32_t *buffer = primary;
static libusb_device_handle *dev;

static uint64_t now_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000u + t.tv_nsec;
}

static int command(unsigned op, unsigned id, unsigned param) {
    uint32_t cmd[] = {(op == 0x1003 || op == 0x1004) ? 12 : 16, op << 16 | 1, id, param};
    int len = 0;
    int rc = libusb_bulk_transfer(dev, 2, (unsigned char *)cmd, cmd[0], &len, TIMEOUT);
    if (rc || len != (int)cmd[0])
        fprintf(stderr, "command %x id %u: %s, bytes %d\n", op, id, libusb_error_name(rc), len);
    return !rc && len == (int)cmd[0];
}

static int reply(unsigned id, int size) {
    int len = 0;
    int rc =
        libusb_bulk_transfer(dev, 0x81, (unsigned char *)response, sizeof(response), &len, TIMEOUT);
    if (!rc && len == size && response[0] == (unsigned)size && response[1] == 0x20010003 &&
        response[2] == id)
        return 1;
    fprintf(stderr, "reply id %u: %s, bytes %d expected %d, code %x\n", id, libusb_error_name(rc),
            len, size, len >= 8 ? response[1] >> 16 : 0);
    return 0;
}

/* Slots are submitted in endpoint order. Recycle only on completion. */
enum { SLOTS = 8, REUSE = 0x424f0000, OP = 0xa1eb };
static struct libusb_transfer *pool[SLOTS];
struct queue {
    unsigned offset, step;
    int outstanding, failed;
};
static void queue_read(struct queue *q, struct libusb_transfer *x);

static void LIBUSB_CALL complete(struct libusb_transfer *x) {
    struct queue *q = x->user_data;
    int remaining = (int)(payload+12) - (int)(x->buffer - (unsigned char *)buffer);
    int expected = remaining < x->length ? remaining : x->length;
    if (x->status != LIBUSB_TRANSFER_COMPLETED || x->actual_length != expected) {
        if (!q->failed)
            fprintf(stderr, "USB read status %d, bytes %d expected %d, offset %td\n", x->status,
                    x->actual_length, expected, x->buffer - (unsigned char *)buffer);
        q->failed = 1;
    }
    --q->outstanding;
    queue_read(q, x);
}

static void queue_read(struct queue *q, struct libusb_transfer *x) {
    if (q->failed || q->offset > payload)
        return;
    /* Keep IN capacity packet-aligned. The last short packet terminates
     * the data phase, including the 12-byte PTP header. */
    unsigned remaining = payload + 12 - q->offset;
    int len = remaining < q->step ? (remaining + 1023) & ~1023u : q->step;
    libusb_fill_bulk_transfer(x, dev, 0x81, (unsigned char *)buffer + q->offset, len, complete, q,
                              TIMEOUT);
    int rc = libusb_submit_transfer(x);
    if (rc) {
        fprintf(stderr, "USB submit: %s\n", libusb_error_name(rc));
        q->failed = 1;
        return;
    }
    q->offset += q->step;
    ++q->outstanding;
}

static int receive_data(int depth, unsigned step) {
    if (!step || step % 1024 || step > MAX_BYTES || payload > MAX_BYTES ||
        (payload % step && payload != WIDE10) || depth < 1 || depth > SLOTS)
        return 0;
    struct queue q = {.step = step};
    for (int i = 0; i < depth; i++)
        queue_read(&q, pool[i]);
    while (q.outstanding) {
        int rc = libusb_handle_events(NULL);
        if (rc < 0 && rc != LIBUSB_ERROR_INTERRUPTED)
            q.failed = 1;
    }
    return !q.failed && q.offset > payload;
}

static int verify_data(const uint32_t *buffer, unsigned payload, unsigned op,
                       unsigned id, unsigned page, unsigned part) {
    if (buffer[0] != payload + 12 || buffer[1] != (op << 16 | 2) || buffer[2] != id)
        return 0;
    int reused = (page & 0xffff0000u) == REUSE;
    unsigned key = reused ? 0x5d4b1330u : page, seed = reused ? ((page >> 8) & 255) : 0;
    for (unsigned base = 0, first = seed * 8; base < payload / 4; base += part / 4, first += 8) {
        const uint32_t *p = buffer + 3 + base;
        uint32_t errors = 0;
        unsigned words = payload/4-base;
        if (words>part/4) words=part/4;
        for (unsigned i = 0; i < words; i++)
            errors |= p[i] ^ key ^ ((first + i) * 0x9e3779b1u);
        if (errors)
            return 0;
    }
    return 1;
}

static int verify(unsigned op, unsigned id, unsigned page, unsigned part) {
    return verify_data(buffer, payload, op, id, page, part);
}

static int run(int larger, int extended) {
    unsigned op = larger ? 0xa1eb : 0xa1e9, magic = larger ? 0x424e0000 : 0x5241570f;
    unsigned id = 1;
    if (!command(op, id, magic) || !reply(id, larger ? 32 : 20) || response[3] != magic ||
        (larger ? (response[4] != 1 || response[6]) : !(response[4] & 1024)))
        return 0;
    const int depths[] = {1, 8, 8, 1};
    if (extended)
        payload = MAX_BYTES;
    uint64_t start = now_ns();
    for (unsigned j = 0; j < (extended ? 255u : 32u); j++) {
        int depth = extended ? 8 : depths[j % 4];
        unsigned shift = extended ? 4 : larger ? ((j / 4) % 2) * 4 : 0;
        unsigned page =
            (larger ? magic : 0x55420000u) | ((j + 1) << 8) | (shift << 4) | (extended ? 3 : 2);
        ++id;
        uint64_t t = now_ns();
        if (!command(op, id, page) || !receive_data(depth, CHUNK) || !reply(id, 32))
            return 0;
        uint64_t ns = now_ns() - t;
        if (response[3] != page || response[4] != payload || !verify(op, id, page, CHUNK << shift))
            return 0;
        printf("{\"bytes\":%u,\"elapsed_us\":%llu,\"id\":%u,\"depth\":%d,\"send_bytes\":%u,\"host_"
               "ns\":%llu,"
               "\"MBps\":%.3f,\"camera_us\":%u,\"max_send_us\":%u,\"lv\":%u,\"verified\":true}\n",
               payload, (unsigned long long)((now_ns() - start) / 1000), id, depth, CHUNK << shift,
               (unsigned long long)ns, payload * 1000.0 / ns, response[5], response[6],
               response[7]);
        fflush(stdout);
    }
    return 1;
}
static unsigned tid;
static int control(unsigned cmd, int size) {
    ++tid;
    return command(OP, tid, REUSE | cmd) && reply(tid, size);
}

static int sample(const char *phase) {
    if (!control(8, 32))
        return 0;
    printf("{\"phase\":\"%s\",\"wall_us\":%u,\"accounted_us\":%u,"
           "\"idle_us\":%u,\"power_us\":%u,\"ptp_task_us\":%u}\n",
           phase, response[3], response[4], response[5], response[6], response[7]);
    fflush(stdout);
    return 1;
}

static uint64_t cpu_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t);
    return (uint64_t)t.tv_sec * 1000000000u + t.tv_nsec;
}

static unsigned expected_lv = 1;
static unsigned batch_depth = 2;
/* Single PTP owner. Only immutable payload checks run on a worker. */
struct verification {
    const uint32_t *data;
    unsigned size, id, page;
    int valid;
};
static void *check_frame(void *arg) {
    struct verification *job = arg;
    job->valid = verify_data(job->data, job->size, OP, job->id, job->page, 4194304);
    return NULL;
}

static uint64_t ends[256], elapsed_pipeline, waited_pipeline;

static int pipeline_batch(unsigned count) {
    static uint32_t second[COUNT * CHUNK / 4];
    struct verification job = {0};
    pthread_t worker;
    int pending = 0, ok = 1;
    if (!count || count > 256 || (payload != MAX_BYTES && payload != WIDE10))
        return 0;
    uint64_t start = now_ns(), wait_ns = 0;
    for (unsigned i = 0; i < count; ++i) {
        unsigned page = REUSE | ((1 + i % 255) << 8) | (payload == WIDE10 ? 0x64 : 0x63);
        ++tid;
        buffer = i % 2 ? second : primary;
        /* receive_data drains every submitted read before returning. */
        ok = command(OP, tid, page) && receive_data(batch_depth, 1048576) && reply(tid, 32)
            && response[3] == page && response[4] == payload && response[6] == 4
            && response[7] == expected_lv;
        ends[i] = now_ns() - start;
        if (pending) {
            uint64_t before = now_ns();
            if (pthread_join(worker, NULL)) abort(); /* ownership unknown */
            wait_ns += now_ns() - before;
            pending = 0;
            ok = ok && job.valid;
        }
        if (!ok) break;
        job = (struct verification){buffer, payload, tid, page, 0};
        if (pthread_create(&worker, NULL, check_frame, &job)) {
            ok = 0;
            break;
        }
        pending = 1;
    }
    if (pending) {
        if (pthread_join(worker, NULL)) abort();
        ok = ok && job.valid;
    }
    buffer = primary;
    if (!ok) return 0;
    elapsed_pipeline = now_ns() - start;
    waited_pipeline = wait_ns;
    return 1;
}

/* Emit a success record only after release and session close. */
static void report_pipeline(void) {
    unsigned count = 256;
    uint64_t total = elapsed_pipeline, wait_ns = waited_pipeline;
    printf("{\"pipeline_us\":%llu,\"verified_bytes\":%llu,\"lv\":%u,"
           "\"join_wait_us\":%llu,\"end_us\":[",
           (unsigned long long)(total/1000), (unsigned long long)payload * count,
           expected_lv, (unsigned long long)(wait_ns/1000));
    for (unsigned i = 0; i < count; ++i)
        printf("%s%llu", i ? "," : "", (unsigned long long)(ends[i]/1000));
    puts("]}");
}

static int pipeline(int wide) {
    payload = wide ? WIDE10 : MAX_BYTES;
    if (!control(15, 32) || response[3] != REUSE || response[4] != 2 ||
        response[5] || response[6] || response[7] > 1)
        return 0;
    expected_lv = response[7];
    if (wide && (!control(14, 20) || response[3] != (REUSE | 14) || response[4] != WIDE10))
        return 0;
    if (!control(4, 20)) return 0;
    int ok = response[3] == (REUSE | 4) && response[4] == 4194304 && pipeline_batch(256);
    return control(0, 12) && ok;
}

static int batch(unsigned shift, unsigned read_size, unsigned count, int reused) {
    unsigned part = CHUNK << shift;
    uint64_t begin = now_ns(), cpu = cpu_ns(), loop_us = 0, cmd_ns = 0;
    unsigned worst = 0;
    for (unsigned i = 1; i <= count; i++) {
        unsigned page = (reused ? REUSE : 0x424e0000u) | (i << 8) | (shift << 4) | 3;
        uint64_t t = now_ns();
        ++tid;
        if (!command(OP, tid, page) || !receive_data(batch_depth, read_size) || !reply(tid, 32))
            return 0;
        cmd_ns += now_ns() - t;
        if (response[3] != page || response[4] != payload || response[7] != expected_lv ||
            (reused && response[6] != payload / part) || !verify(OP, tid, page, part)) {
            fprintf(stderr, "Verification or Live View failure id %u page %x lv %u\n", tid, page,
                    response[7]);
            return 0;
        }
        loop_us += response[5];
        unsigned cycle = (now_ns() - t) / 1000;
        if (cycle > worst)
            worst = cycle;
    }
    uint64_t elapsed = now_ns() - begin;
    double bytes = (double)payload * count;
    printf("{\"reused\":%d,\"send_bytes\":%u,\"read_bytes\":%u,\"count\":%u,"
           "\"verified\":true,\"elapsed_us\":%llu,\"MBps\":%.3f,\"host_cpu_us\":%llu,"
           "\"camera_loop_us\":%llu,\"commands_us\":%llu,\"worst_cycle_us\":%u}\n",
           reused, part, read_size, count, (unsigned long long)(elapsed / 1000),
           bytes * 1000 / elapsed, (unsigned long long)((cpu_ns() - cpu) / 1000),
           (unsigned long long)loop_us, (unsigned long long)(cmd_ns / 1000), worst);
    fflush(stdout);
    return 1;
}

/* Standard GetStorageIDs before, between and after private data operations. */
static int storage_ids(void) {
    uint32_t data[256];
    int len = 0;
    uint64_t start = now_ns();
    ++tid;
    if (!command(0x1004, tid, 0) ||
        libusb_bulk_transfer(dev, 0x81, (unsigned char *)data, sizeof(data), &len, TIMEOUT) ||
        len < 16 || data[0] != (unsigned)len || data[1] != 0x10040002 || data[2] != tid ||
        (len & 3) || data[3] != (unsigned)(len - 16) / 4 || !reply(tid, 12))
        return 0;
    printf("{\"tid\":%u,\"storages\":%u,\"query_us\":%llu}\n", tid, data[3],
           (unsigned long long)((now_ns() - start) / 1000));
    fflush(stdout);
    return 1;
}

static int interleave(int extended) {
    payload = MAX_BYTES;
    if (!control(15, 32) || response[3] != REUSE || response[4] != 2 ||
        response[5] || response[6] || response[7] > 1)
        return 0;
    expected_lv = response[7];
    printf("{\"initial_lv\":%u}\n", expected_lv);
    fflush(stdout);
    if (!storage_ids() || !control(4, 20))
        return 0;
    int ok = response[3] == (REUSE | 4) && response[4] == 4194304;
    uint64_t start = now_ns();
    if (extended) {
        for (unsigned i = 0; ok && i < 64; i++)
            ok = batch(6, 1048576, 4, 1) && storage_ids();
        if (ok)
            printf("{\"mixed_us\":%llu,\"verified_bytes\":4294967296,\"depth\":%u}\n",
                   (unsigned long long)((now_ns() - start) / 1000), batch_depth);
    } else {
        ok = ok && batch(6, 1048576, 1, 1) && storage_ids() && batch(6, 1048576, 2, 1);
    }
    return control(0, 12) && ok && storage_ids();
}

static int profile(unsigned mib, int monitor, int steady) {
    payload = MAX_BYTES;
    tid = 0;
    if (!control(15, 32) || response[3] != REUSE || response[4] != 2 || response[6] || response[7] > 1 || (!steady && !response[7]))
        return 0;
    expected_lv = response[7];
    printf("{\"initial_lv\":%u}\n", expected_lv);
    fflush(stdout);
    if (!control(mib, 20) || response[3] != (REUSE | mib) || response[4] != mib * 1048576)
        return 0;
    int ok = 1;
    if (monitor) {
        struct timespec delay = {0, 500000000};
        nanosleep(&delay, NULL);
        ok = sample("discard");
        nanosleep(&delay, NULL);
        if (ok)
            ok = sample("idle-before");
    }
    const unsigned tests[] = {4, 0, 4, 4, 5, 6, 6, 5, 4, 4, 0, 4};
    if (steady) {
        uint64_t start = now_ns();
        for (unsigned round = 0; ok && round < 16; round++) {
            ok = batch(mib == 4 ? 6 : mib == 2 ? 5 : 4, 1048576, 16, 1);
            if (ok)
                ok = sample("transfer");
        }
        if (ok)
            printf("{\"steady_us\":%llu,\"verified_bytes\":4294967296,\"depth\":%u}\n",
                   (unsigned long long)((now_ns() - start) / 1000), batch_depth);
    }
    for (unsigned j = 0; !steady && ok && j < sizeof(tests) / sizeof(*tests); j++) {
        if (((unsigned)CHUNK << tests[j]) > mib * 1048576)
            continue;
        int reuse = j != 0 && j != 11;
        unsigned step = 1048576;
        ok = batch(tests[j], step, 8, reuse);
        if (ok && monitor)
            ok = sample("transfer");
    }
    if (ok && monitor) {
        struct timespec delay = {0, 500000000};
        nanosleep(&delay, NULL);
        ok = sample("idle-after");
    }
    int released = control(0, 12);
    return released && ok;
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--test")) {
        buffer[0] = payload + 12;
        buffer[1] = 0xa1e90002;
        buffer[2] = 1;
        for (unsigned k = CHUNK; k <= 1048576; k *= 2) {
            for (unsigned p = 0; p < payload / k; p++)
                for (unsigned i = 0; i < k / 4; i++)
                    buffer[3 + p * k / 4 + i] = 123u ^ ((8 * p + i) * 0x9e3779b1u);
            if (!verify(0xa1e9, 1, 123, k))
                return 1;
            buffer[payload / 4 + 2] ^= 1;
            if (verify(0xa1e9, 1, 123, k))
                return 1;
        }
        buffer[1] = (unsigned)OP << 16 | 2;
        payload = MAX_BYTES;
        buffer[0] = payload + 12;
        for (unsigned k = CHUNK; k <= 4194304; k *= 2) {
            for (unsigned b = 0; b < payload / k; b++)
                for (unsigned i = 0; i < k / 4; i++)
                    buffer[3 + b * k / 4 + i] = 0x5d4b1330u ^ ((8 * (b + 255) + i) * 0x9e3779b1u);
            if (!verify(OP, 1, REUSE | 0xff03, k))
                return 1;
            buffer[3] ^= 1;
            if (verify(OP, 1, REUSE | 0xff03, k))
                return 1;
        }
        puts("pattern tests passed");
        return 0;
    }
    int wide = argc == 2 && !strcmp(argv[1], "--wide10");
    int piped = wide || (argc == 2 && !strcmp(argv[1], "--pipeline"));
    int extended = argc == 2 && !strcmp(argv[1], "--interleave-long");
    int mixed = extended || (argc == 2 && !strcmp(argv[1], "--interleave"));
    int baseline = argc == 2 && !strcmp(argv[1], "--baseline");
    int steady = argc == 3 && !strcmp(argv[1], "--steady");
    int profiling =
        argc == 3 && (steady || !strcmp(argv[1], "--profile") || !strcmp(argv[1], "--reuse"));
    if (profiling && strcmp(argv[2], "1") && strcmp(argv[2], "2") && strcmp(argv[2], "4"))
        return 2;
    if (!piped && !mixed && !baseline && !profiling &&
        (argc != 2 || (strcmp(argv[1], "--rawusb") && strcmp(argv[1], "--usbbnch") &&
                       strcmp(argv[1], "--long"))))
        return 2;
    if (libusb_init(NULL))
        return 1;
    dev = libusb_open_device_with_vid_pid(NULL, 0x04a9, 0x3281);
    int ok = 0;
    if (dev && libusb_get_device_speed(libusb_get_device(dev)) == LIBUSB_SPEED_SUPER &&
        !libusb_claim_interface(dev, 0)) {
        int allocated = 0;
        while (allocated < SLOTS && (pool[allocated] = libusb_alloc_transfer(0)))
            allocated++;
        if (allocated == SLOTS && command(0x1002, 0, 1) && reply(0, 12)) {
            if (piped)
                ok = pipeline(wide);
            else if (mixed)
                ok = interleave(extended);
            else if (baseline) {
                payload = MAX_BYTES;
                tid = 1;
                ok = command(OP, tid, 0x424e0000) && reply(tid, 32) && response[3] == 0x424e0000 &&
                     !response[6] && response[7];
                for (unsigned i = 0; ok && i < 8; i++)
                    ok = batch(4, (i % 4 == 1 || i % 4 == 2) ? 1048576 : CHUNK, 8, 0);
            } else
                ok = profiling
                         ? profile(atoi(argv[2]), steady || !strcmp(argv[1], "--profile"), steady)
                         : run(strcmp(argv[1], "--rawusb") != 0, !strcmp(argv[1], "--long"));
            unsigned id = (piped || mixed || profiling || baseline ? tid : response[2]) + 1;
            if (!command(0x1003, id, 0) || !reply(id, 12))
                ok = 0;
        }
        while (allocated)
            libusb_free_transfer(pool[--allocated]);
        libusb_release_interface(dev, 0);
    }
    if (dev)
        libusb_close(dev);
    libusb_exit(NULL);
    if (ok && piped) report_pipeline();
    if (!ok)
        fprintf(stderr, "Check exclusive USB access, idle state, module and PTP framing.\n");
    return !ok;
}
