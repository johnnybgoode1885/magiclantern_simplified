/* Canon 5D4.133 one-shot movie HDR buffer snapshot. */
#include <stddef.h>
#include <stdint.h>

struct memSuite;
struct memChunk;
extern struct memSuite *shoot_malloc_suite(size_t size);
extern void shoot_free_suite(struct memSuite *suite);
extern int GetNumberOfChunks(struct memSuite *suite);
extern struct memChunk *GetFirstChunkFromSuite(struct memSuite *suite);
extern void *GetMemoryAddressOfMemoryChunk(struct memChunk *chunk);
extern int GetSizeOfMemoryChunk(struct memChunk *chunk);
extern unsigned get_ms_clock(void);
extern void msleep(int ms);

#define W(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define STOCK 0xFEB60610u
#define CONTEXT 0x7BC4u
#define SUBMIT 0xFE0F42FDu
#define COMPLETE 0xFE0F4379u
#define PACKET 0x01AD6EA8u
#define ENGINE 0x01AC3864u
#define PRODUCER_EPOCH 0x7C38u
#define ROW_BYTES 3840u
#define ROWS 1080u
#define FRAME_BYTES (ROW_BYTES * ROWS)
#define COPY_MS 75u
#define WAIT_MS 1500u
#define TAG 0x48445200u

enum { READY, ARMED, SAVING_INPUTS, PENDING, SAVING_OUTPUT, STOPPING, DONE,
       EXPIRED, WRONG_FIRMWARE, WRONG_MODE, NO_MEMORY, BAD_JOB, MISSED_BUDGET,
       CHANGED_INPUT, CHANGED_OWNER, RELEASED };
enum { SUBMIT_WORD = 0x34 / 4, COMPLETE_WORD = 0x64 / 4, MATRIX_WORDS = 60 };
enum { NORMAL, UNDER, MERGED, FRAME_COUNT };
static const uint32_t dma_address[] = {0x26908, 0x26A08, 0x58508};

struct capture {
    uint32_t magic, version, row_bytes, rows;
    uint32_t job, job_slot, sequence, source_frame;
    uint32_t normal, under, merged, route;
    uint32_t input_ms, completion_ms, mask, producer_epoch;
    uint32_t frame[FRAME_COUNT][FRAME_BYTES / 4];
};
_Static_assert(offsetof(struct capture, frame) == 64, "capture header layout");

typedef uintptr_t (*transition)(void *, uintptr_t, uintptr_t);
static uint32_t matrix[MATRIX_WORDS];
static uint32_t phase, ever_published, started;
static uint32_t context, object, job, slot, sequence, source_frame, selector, producer_epoch;
static uint32_t sources[FRAME_COUNT], leases[FRAME_COUNT];
static struct capture *output;
static struct memSuite *suite;

const uint32_t rawprobe_abi = 2;

static int change_phase(uint32_t from, uint32_t to)
{
    return __atomic_compare_exchange_n(&phase, &from, to, 0, __ATOMIC_ACQ_REL,
                                       __ATOMIC_ACQUIRE);
}

static int replace_table(uint32_t from, uint32_t to)
{
    volatile uint32_t *table = (volatile uint32_t *)(uintptr_t)(object + 16);
    return __atomic_compare_exchange_n(table, &from, to, 0, __ATOMIC_ACQ_REL,
                                       __ATOMIC_ACQUIRE);
}

static int data_pointer(uint32_t address, uint32_t size)
{
    return !(address & 3) && address >= 0x10000 && address <= 0x04000000 - size;
}

static int movie_hdr(void)
{
    return W(0x44804) && W(0x8374) == 0x4E3C;
}

static int same_object(void)
{
    return W(CONTEXT) == context && W(context + 8) == object &&
           W(object) == 0xFEF22602 && W(object + 4) == 0xFEF247B3 &&
           W(object + 8) == 0 && W(object + 12) == 0x20B7 &&
           W(object + 20) == 6 && W(object + 24) == 5;
}

static int hooked(void)
{
    return same_object() && W(object + 16) == (uintptr_t)matrix;
}

static void stop_probe(uint32_t result)
{
    /* Retire both function pointers first, even if Canon replaced the object.
       A dispatcher that already fetched a hook can still call the stock path. */
    __atomic_store_n(&matrix[SUBMIT_WORD], SUBMIT, __ATOMIC_RELEASE);
    __atomic_store_n(&matrix[COMPLETE_WORD], COMPLETE, __ATOMIC_RELEASE);
    if (!same_object() || !replace_table((uintptr_t)matrix, STOCK))
        result = CHANGED_OWNER;
    __atomic_store_n(&phase, result, __ATOMIC_RELEASE);
}

static uint32_t queue_head(void)
{
    uint32_t queue = W(context + 0x10);
    if (!data_pointer(queue, 20) || W(queue) != 0xFEF27E4B || W(queue + 8) != 5)
        return 0;
    uint32_t base = W(queue + 4), count = W(queue + 12), tail = W(queue + 16);
    if (!data_pointer(base, 20) || !count || count > 5 || tail >= 5)
        return 0;
    uint32_t head = tail + 5 - count;
    if (head >= 5)
        head -= 5;
    uint32_t address = W(base + head * 4);
    if (address < 0x36574 || address >= 0x36574 + 5 * 0xDC ||
        (address - 0x36574) % 0xDC || W(address))
        return 0;
    return address;
}

static uint32_t physical(uint32_t address)
{
    return address < 0x80000000u ? address & 0x3FFFFFFFu : 0;
}

static int frame_pointer(uint32_t address)
{
    return address >= 0x400000 && address <= 0x40000000u - FRAME_BYTES &&
           !(address & 31);
}

static int disjoint(uint32_t a, uint32_t b)
{
    return a + FRAME_BYTES <= b || b + FRAME_BYTES <= a;
}

static uint32_t lease(unsigned frame, uint32_t address)
{
    uint32_t descriptor = W(0x479D0 + 4 * (7 + frame));
    if (!data_pointer(descriptor, 28))
        return 0;
    uint32_t count = W(descriptor + 0x10);
    uint32_t index = W(descriptor + (frame == MERGED ? 0x14 : 0x18));
    uint32_t base = W(descriptor + 8);
    if (count != 2 || index >= count || !data_pointer(base, count * 8))
        return 0;
    uint32_t entry = base + index * 8;
    if (!address || physical(W(entry)) != address || W(entry + 4) != (frame == MERGED ? 1u : 2u))
        return 0;
    return entry;
}

static int same_job(void)
{
    return hooked() && movie_hdr() && queue_head() == job &&
           W(job + 4) == slot && W(job + 0x18) == sequence &&
           W(job + 0x14) == source_frame && W(PRODUCER_EPOCH) == producer_epoch &&
           W(job + 0xB0) == 1 && !W(job + 0x3C) && !W(context + 0x3C) &&
           W(context + 0x40) == selector &&
           physical(W(context + 0x1C)) == sources[NORMAL] &&
           physical(W(job + 0x7C)) == sources[UNDER] &&
           lease(NORMAL, sources[NORMAL]) == leases[NORMAL] &&
           lease(UNDER, sources[UNDER]) == leases[UNDER];
}

static int completed_dma(uint32_t *mask)
{
    uint32_t shadow = W(0x01AC14B8);
    if (!data_pointer(shadow, 0x58514) || W(shadow + 0x5018) != 61 ||
        W(shadow + 0x5434) != 0x203 || W(shadow + 0x5430) != 0x204 ||
        W(0x01AD6E98) != 44 || W(0x01AD6E9C) != 45 || W(0x01AD6EA0) != 20 ||
        W(PACKET + 0x98) != 1 || W(PACKET + 0x9C) > 1 || W(ENGINE + 0x1C))
        return 0;
    *mask = W(PACKET + 0x9C) ? 0x61 : 0x7F;
    if (W(ENGINE + 0x20) != *mask)
        return 0;
    for (unsigned i = 0; i < FRAME_COUNT; ++i)
        if (physical(W(PACKET + 0xA0 + 4 * i)) != sources[i] ||
            W(shadow + dma_address[i]) != sources[i] ||
            W(shadow + dma_address[i] + 8) != 0x04370F00)
            return 0;
    return 1;
}

static uint32_t transfer(unsigned frame, int compare, unsigned begin)
{
    const volatile uint32_t *src = (const volatile uint32_t *)(uintptr_t)
                                   (sources[frame] | 0x40000000u);
    uint32_t *dst = output->frame[frame];
    for (unsigned row = 0; row < ROWS; ++row) {
        if (!(row & 15)) {
            if (get_ms_clock() - begin >= COPY_MS)
                return MISSED_BUDGET;
            if (W(PRODUCER_EPOCH) != producer_epoch)
                return BAD_JOB;
        }
        for (unsigned col = 0; col < ROW_BYTES / 4; ++col) {
            uint32_t pixel_word = *src++;
            if (!compare)
                *dst = pixel_word;
            else if (*dst != pixel_word)
                return CHANGED_INPUT;
            ++dst;
        }
    }
    return SAVING_OUTPUT;
}

static uintptr_t submit(void *x, uintptr_t z, uintptr_t t)
{
    if (change_phase(ARMED, SAVING_INPUTS)) {
        job = hooked() && movie_hdr() ? queue_head() : 0;
        if (!job || W(job + 0xB0) != 1 || W(job + 0x3C) || W(context + 0x3C)) {
            __atomic_store_n(&phase, ARMED, __ATOMIC_RELEASE);
        } else {
            slot = W(job + 4);
            sequence = W(job + 0x18);
            source_frame = W(job + 0x14);
            producer_epoch = W(PRODUCER_EPOCH);
            selector = W(context + 0x40);
            sources[NORMAL] = physical(W(context + 0x1C));
            sources[UNDER] = physical(W(job + 0x7C));
            leases[NORMAL] = lease(NORMAL, sources[NORMAL]);
            leases[UNDER] = lease(UNDER, sources[UNDER]);
            uint32_t status = BAD_JOB;
            unsigned begin = get_ms_clock();
            if (slot == (job - 0x36574) / 0xDC && sequence == source_frame / 2 &&
                (selector == 1 || selector == 2) &&
                leases[NORMAL] && leases[UNDER] &&
                frame_pointer(sources[NORMAL]) && frame_pointer(sources[UNDER]) &&
                disjoint(sources[NORMAL], sources[UNDER]) && same_job()) {
                status = transfer(NORMAL, 0, begin);
                if (status == SAVING_OUTPUT)
                    status = transfer(UNDER, 0, begin);
            }
            output->input_ms = get_ms_clock() - begin;
            if (status == SAVING_OUTPUT && output->input_ms < COPY_MS && same_job())
                __atomic_store_n(&phase, PENDING, __ATOMIC_RELEASE);
            else if (status == SAVING_OUTPUT)
                stop_probe(output->input_ms >= COPY_MS ? MISSED_BUDGET : BAD_JOB);
            else
                stop_probe(status);
        }
    }
    return ((transition)SUBMIT)(x, z, t);
}

static uintptr_t complete(void *x, uintptr_t z, uintptr_t t)
{
    if (change_phase(PENDING, SAVING_OUTPUT)) {
        unsigned begin = get_ms_clock();
        sources[MERGED] = physical(W(PACKET + 0xA8));
        leases[MERGED] = lease(MERGED, sources[MERGED]);
        uint32_t mask = 0;
        uint32_t status = BAD_JOB;
        if (same_job() && leases[MERGED] && frame_pointer(sources[MERGED]) &&
            disjoint(sources[MERGED], sources[NORMAL]) &&
            disjoint(sources[MERGED], sources[UNDER]) && completed_dma(&mask)) {
            status = transfer(NORMAL, 1, begin);
            if (status == SAVING_OUTPUT)
                status = transfer(UNDER, 1, begin);
            if (status == SAVING_OUTPUT)
                status = same_job() ? transfer(MERGED, 0, begin) : BAD_JOB;
        }
        output->completion_ms = get_ms_clock() - begin;
        if (status == SAVING_OUTPUT) {
            if (output->completion_ms >= COPY_MS)
                status = MISSED_BUDGET;
            else if (!same_job() || !completed_dma(&mask) ||
                     lease(MERGED, sources[MERGED]) != leases[MERGED])
                status = BAD_JOB;
            else {
                output->magic = TAG;
                output->version = 1;
                output->row_bytes = ROW_BYTES;
                output->rows = ROWS;
                output->job = job;
                output->job_slot = slot;
                output->sequence = sequence;
                output->source_frame = source_frame;
                output->normal = sources[NORMAL];
                output->under = sources[UNDER];
                output->merged = sources[MERGED];
                output->route = 61;
                output->mask = mask;
                output->producer_epoch = producer_epoch;
                status = DONE;
            }
        }
        stop_probe(status);
    }
    return ((transition)COMPLETE)(x, z, t);
}

static void release_payload(void)
{
    shoot_free_suite(suite);
    suite = NULL;
    output = NULL;
}

static int allocate_payload(void)
{
    /* Request this size once from the general shooting pool. The DryOS
       system heap cannot hold it, and the contiguous-suite helper probes
       progressively larger allocations. */
    suite = shoot_malloc_suite(sizeof(*output));
    if (!suite)
        return 0;
    struct memChunk *chunk = GetNumberOfChunks(suite) == 1 ? GetFirstChunkFromSuite(suite) : NULL;
    if (chunk && GetSizeOfMemoryChunk(chunk) >= (int)sizeof(*output)) {
        uint32_t address = (uintptr_t)GetMemoryAddressOfMemoryChunk(chunk);
        uint32_t start = physical(address);
        if (!(start & 3) && start >= 0x400000 &&
            start <= 0x40000000u - sizeof(*output)) {
            output = (struct capture *)(uintptr_t)start;
            return 1;
        }
    }
    release_payload();
    return 0;
}

static uint32_t arm(void)
{
    if (W(SUBMIT & ~1u) != 0x2101B530 || W(COMPLETE & ~1u) != 0x4C89B538 ||
        W(0xFEA1D240) != 0x01C6279B || W(STOCK + SUBMIT_WORD * 4) != SUBMIT ||
        W(STOCK + COMPLETE_WORD * 4) != COMPLETE)
        return WRONG_FIRMWARE;
    if (!movie_hdr())
        return WRONG_MODE;
    context = W(CONTEXT);
    if (!data_pointer(context, 0x44))
        return WRONG_MODE;
    object = W(context + 8);
    if (!data_pointer(object, 32) || !same_object() || W(object + 16) != STOCK || W(object + 28) >= 5)
        return WRONG_MODE;
    if (!allocate_payload())
        return NO_MEMORY;
    for (unsigned i = 0; i < MATRIX_WORDS; ++i)
        matrix[i] = W(STOCK + 4 * i);
    matrix[SUBMIT_WORD] = (uintptr_t)submit;
    matrix[COMPLETE_WORD] = (uintptr_t)complete;
    started = get_ms_clock();
    __atomic_store_n(&phase, ARMED, __ATOMIC_RELEASE);
    /* Publishing is the last step. Keep code and the clone resident once a
       Canon dispatcher could have fetched either wrapper. */
    if (!movie_hdr() || !same_object() || !replace_table(STOCK, (uintptr_t)matrix)) {
        release_payload();
        __atomic_store_n(&phase, READY, __ATOMIC_RELEASE);
        return CHANGED_OWNER;
    }
    ever_published = 1;
    return __atomic_load_n(&phase, __ATOMIC_ACQUIRE);
}

int rawprobe_can_unload(void)
{
    return !ever_published;
}

void rawprobe_run(uint32_t result[4])
{
    uint32_t current = __atomic_load_n(&phase, __ATOMIC_ACQUIRE);
    if (current == READY) {
        current = arm();
    } else if (current == DONE) {
        release_payload();
        __atomic_store_n(&phase, RELEASED, __ATOMIC_RELEASE);
        current = RELEASED;
    }
    while (current > READY && current < DONE) {
        if ((current == ARMED || current == PENDING) &&
            (get_ms_clock() - started >= WAIT_MS || !movie_hdr() || !hooked()) &&
            change_phase(current, STOPPING))
            stop_probe(EXPIRED);
        else
            msleep(5);
        current = __atomic_load_n(&phase, __ATOMIC_ACQUIRE);
    }
    if (current >= EXPIRED && output && ever_published) {
        release_payload();
    }
    result[0] = TAG | current;
    result[1] = current == DONE ? (uintptr_t)output : 0;
    result[2] = current == DONE ? sizeof(*output) : 0;
    result[3] = current == DONE ? output->sequence : 0;
}
