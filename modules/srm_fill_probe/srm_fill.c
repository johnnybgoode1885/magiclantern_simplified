/* 5D4.133: hold two SRM first-job grants through a stock recording and keep
 * a test pattern in them (RAM only). After the grab both buffers are filled
 * with word = address ^ PATTERN_KEY (yielding every 1 MiB). Each poll checks a
 * sparse sample (one word per 4 KiB); before release a full check runs.
 *
 * Every capture is one poll. With nothing held and Canon recording (state 2),
 * a poll requests up to MAX_GRANTS buffers while the free RecData list has a
 * node and no request is pending. Later polls report Canon's state. The held
 * buffers are released on the first poll that sees any of:
 *   recording state 0 (stopped), a pending SRM request (Canon waiting for
 *   memory), or HOLD_LIMIT_MS since the grab.
 * Buffer contents are never accessed. Callbacks use a leaked heap stub. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"

const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
extern void dcache_clean(uint32_t addr, uint32_t size);
extern void icache_invalidate(uint32_t addr, uint32_t size);

#define WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define ROW_TAG 0x534a0000
#define ROWS 9
#define PATTERN_KEY 0x5a3c96e1u
#define YIELD_BYTES 0x100000u
#define MAX_GRANTS 2
#define SRM_CONTEXT 0x00005160
#define SRM_FLAGS 0x00008b84
#define REQUEST_FIRST_JOB 0xfe485e13
#define RELEASE_FIRST_JOB 0xfe488703
#define WAIT_MS 1500
#define HOLD_LIMIT_MS 120000
#define EMPTY 0xffffffff

#define F_ROM_OK 1u
#define F_HELD 2u
#define F_GRABBED_NOW 4u
#define F_RELEASED_NOW 8u
#define F_GRANT_TIMEOUT 0x10u
#define F_RELEASE_TIMEOUT 0x20u
#define F_BAD 0x40u
#define R_STOPPED 1u
#define R_PENDING 2u
#define R_LIMIT 4u

static uint32_t page[ROWS][3];
static unsigned int next_row;
static volatile uint32_t *slots; /* [0..3] grants, [4..7] releases, [8..] stub */
static unsigned held;
static uint32_t grab_ms, polls, max_pending, min_free = 0xff, release_reason, release_at;
static uint32_t grants[MAX_GRANTS][3];
static uint32_t fill_ms, sparse_bad, sparse_checks;
static uint32_t full_bad[MAX_GRANTS], first_bad_addr, first_bad_value, verify_ms;

static void fill(uint32_t base, uint32_t size)
{
    for (uint32_t off = 0; off < size; off += 4) {
        uint32_t a = base + off;
        WORD(a) = a ^ PATTERN_KEY;
        if ((off & (YIELD_BYTES - 1)) == YIELD_BYTES - 4)
            msleep(1);
    }
}

static uint32_t check(uint32_t base, uint32_t size, uint32_t step, int yield)
{
    uint32_t bad = 0;
    for (uint32_t off = 0; off < size; off += step) {
        uint32_t a = base + off, v = WORD(a);
        if (v != (a ^ PATTERN_KEY)) {
            if (!first_bad_addr) { first_bad_addr = a; first_bad_value = v; }
            ++bad;
        }
        if (yield && (off & (YIELD_BYTES - 1)) == YIELD_BYTES - step)
            msleep(1);
    }
    return bad;
}

static void verify_all(void)
{
    uint32_t t = get_ms_clock();
    for (unsigned i = 0; i < held; ++i)
        full_bad[i] = check(slots[2 * i], slots[2 * i + 1], 4, 1);
    verify_ms = get_ms_clock() - t;
}

static int valid_ram(uint32_t a, uint32_t size)
{
    uint32_t p = a & 0x3fffffff;
    return (a & 0x80000003) == 0 && p >= 0x10000 && p <= 0x04000000 - size;
}

static int rom_matches(void)
{
    static const uint8_t entry[8] = {0x2d, 0xe9, 0xfc, 0x41, 0x06, 0x46, 0x0f, 0x46};
    return !memcmp((const void *)(REQUEST_FIRST_JOB - 1), entry, 8) &&
           !memcmp((const void *)(RELEASE_FIRST_JOB - 1), entry, 8) &&
           WORD(0xfe48b3b4) == SRM_CONTEXT && WORD(0xfe42e354) + 0x5c == SRM_FLAGS;
}

static void (*stub(void))(void) { return (void (*)(void))((uint32_t)&slots[8] | 1); }

static int make_stub(void)
{
    if (slots)
        return 1;
    uint16_t *mem = malloc(48); /* intentionally never freed */
    if (!mem)
        return 0;
    slots = (volatile uint32_t *)mem;
    for (unsigned i = 0; i < 8; ++i)
        slots[i] = EMPTY;
    uint16_t *code = (uint16_t *)&slots[8];
    code[0] = 0xe9c0; code[1] = 0x1200; /* strd r1, r2, [r0] */
    code[2] = 0x4770; code[3] = 0xbf00; /* bx lr */
    dcache_clean((uint32_t)mem, 48);
    icache_invalidate((uint32_t)mem, 48);
    return 1;
}

static unsigned int count_list(uint32_t head)
{
    unsigned int n = 0;
    for (uint32_t node = WORD(head + 4); node != head; node = WORD(node + 4))
        if (!valid_ram(node, 0x1c) || ++n > 64)
            return 0xff;
    return n;
}

static int wait_for(volatile uint32_t *slot, uint32_t *elapsed)
{
    uint32_t start = get_ms_clock();
    while (*slot == EMPTY) {
        if ((uint32_t)get_ms_clock() - start > WAIT_MS)
            return 0;
        msleep(2);
    }
    *elapsed = (uint32_t)get_ms_clock() - start;
    return 1;
}

static uint32_t release_all(void)
{
    void (*release)(uint32_t, void (*)(void), volatile uint32_t *) = (void *)RELEASE_FIRST_JOB;
    uint32_t failed = 0;
    for (unsigned i = held; i-- > 0;) {
        volatile uint32_t *done = &slots[4 + 2 * i];
        uint32_t ms;
        done[0] = done[1] = EMPTY;
        release(slots[2 * i], stub(), done);
        if (wait_for(done, &ms))
            grants[i][2] |= 0x80000000 | ms << 16;
        else
            failed = 1;
    }
    held = 0;
    return failed;
}

static void capture(void)
{
    memset(page, 0, sizeof(page));
    page[0][0] = 3;
    if (!rom_matches() || !make_stub())
        return;
    uint32_t flags = F_ROM_OK;
    uint32_t ctx = WORD(SRM_CONTEXT);
    uint32_t recdata = valid_ram(ctx, 0x268) ? WORD(ctx + 0x78) : 0;
    if (!recdata || !valid_ram(recdata, 16)) {
        page[0][1] = flags | F_BAD;
        return;
    }
    int state = RECORDING_STATE;
    uint32_t pending = WORD(ctx + 0x264);
    unsigned freen = count_list(recdata + 8);
    uint32_t now = get_ms_clock();
    ++polls;

    if (!held && state == 2 && lv && is_movie_mode()) {
        void (*request)(void (*)(void), volatile uint32_t *) = (void *)REQUEST_FIRST_JOB;
        memset(grants, 0, sizeof(grants));
        release_reason = release_at = max_pending = 0;
        min_free = 0xff;
        polls = 1;
        for (unsigned i = 0; i < MAX_GRANTS; ++i) {
            unsigned f = count_list(recdata + 8);
            if (f == 0 || f == 0xff || WORD(ctx + 0x264) || RECORDING_STATE != 2)
                break;
            slots[2 * i] = slots[2 * i + 1] = EMPTY;
            uint32_t ms;
            request(stub(), &slots[2 * i]);
            if (!wait_for(&slots[2 * i], &ms)) {
                flags |= F_GRANT_TIMEOUT;
                break;
            }
            grants[i][0] = slots[2 * i];
            grants[i][1] = slots[2 * i + 1];
            grants[i][2] = ms | f << 8;
            ++held;
        }
        fill_ms = sparse_bad = sparse_checks = verify_ms = 0;
        first_bad_addr = first_bad_value = 0;
        memset(full_bad, 0, sizeof(full_bad));
        if (held) {
            uint32_t t = get_ms_clock();
            for (unsigned i = 0; i < held; ++i)
                fill(slots[2 * i], slots[2 * i + 1]);
            fill_ms = get_ms_clock() - t;
            flags |= F_GRABBED_NOW;
            grab_ms = get_ms_clock();
        }
        freen = count_list(recdata + 8);
        pending = WORD(ctx + 0x264);
    } else if (held) {
        if (pending > max_pending)
            max_pending = pending;
        if (freen < min_free)
            min_free = freen;
        uint32_t reason = (state == 0 ? R_STOPPED : 0) | (pending ? R_PENDING : 0) |
                          (now - grab_ms > HOLD_LIMIT_MS ? R_LIMIT : 0);
        for (unsigned i = 0; i < held; ++i)
            sparse_bad += check(slots[2 * i], slots[2 * i + 1], 0x1000, 0);
        ++sparse_checks;
        if (reason) {
            verify_all();
            release_reason = reason;
            release_at = now - grab_ms;
            if (release_all())
                flags |= F_RELEASE_TIMEOUT;
            flags |= F_RELEASED_NOW;
        }
    }
    if (held)
        flags |= F_HELD;
    page[0][1] = flags;
    page[0][2] = held;
    page[1][0] = state;
    page[1][1] = WORD(SRM_FLAGS);
    page[1][2] = pending | count_list(recdata) << 8 | freen << 16;
    for (unsigned i = 0; i < MAX_GRANTS; ++i)
        memcpy(page[2 + i], grants[i], sizeof(grants[i]));
    page[4][0] = held || release_at ? (release_at ? release_at : now - grab_ms) : 0;
    page[4][1] = release_reason;
    page[4][2] = polls;
    page[5][0] = max_pending;
    page[5][1] = min_free;
    page[5][2] = video_mode_resolution | video_mode_fps << 8;
    page[6][0] = fill_ms;
    page[6][1] = sparse_bad;
    page[6][2] = sparse_checks;
    page[7][0] = full_bad[0];
    page[7][1] = full_bad[1];
    page[7][2] = verify_ms;
    page[8][0] = first_bad_addr;
    page[8][1] = first_bad_value;
}

void rawprobe_run(uint32_t result[4])
{
    if (!next_row)
        capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS)
        next_row = 0;
}
