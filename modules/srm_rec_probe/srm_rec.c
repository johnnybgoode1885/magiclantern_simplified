/* 5D4.133: SRM first-job grants while Canon records (RAM only).
 *
 * Each capture: release any grant left by an earlier late callback, then
 * request first-job buffers one at a time while Canon's free RecData list
 * (second list) still has a node and no first-job request is pending, up to
 * MAX_GRANTS. Records each callback, then releases all of them. Buffer
 * contents are never accessed. Callbacks use a leaked heap stub, so late
 * callbacks are harmless after unload. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"

const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
extern void dcache_clean(uint32_t addr, uint32_t size);
extern void icache_invalidate(uint32_t addr, uint32_t size);

#define WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define ROW_TAG 0x53480000
#define MAX_GRANTS 3
#define ROWS (4 + 2 * MAX_GRANTS)
#define SRM_CONTEXT 0x00005160
#define SRM_FLAGS 0x00008b84
#define LVPATH_FIFO_H (0x1362c + 0x2c)
#define REQUEST_FIRST_JOB 0xfe485e13
#define RELEASE_FIRST_JOB 0xfe488703
#define WAIT_MS 1500
#define EMPTY 0xffffffff

#define F_ROM_OK 1u
#define F_LV 2u
#define F_MOVIE 4u
#define F_RECORDING 8u
#define F_GRANT_TIMEOUT 0x10u
#define F_RELEASE_TIMEOUT 0x20u
#define F_STUB_FAILED 0x40u
#define F_BAD_LISTS 0x80u
#define F_LEFTOVER_RELEASED 0x100u
#define F_STOP_NO_FREE 0x200u
#define F_STOP_PENDING 0x400u
#define F_STOP_RECORDING_CHANGED 0x800u

static uint32_t page[ROWS][3];
static unsigned int next_row;
/* slots[2*i], slots[2*i+1]: grant i (base,size); release slots after that. */
#define SLOT_WORDS (4 * MAX_GRANTS)
static volatile uint32_t *slots;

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

static void (*stub(void))(void) { return (void (*)(void))((uint32_t)&slots[SLOT_WORDS] | 1); }

static int make_stub(void)
{
    if (slots)
        return 1;
    uint32_t bytes = SLOT_WORDS * 4 + 16;
    uint16_t *mem = malloc(bytes); /* intentionally never freed */
    if (!mem)
        return 0;
    slots = (volatile uint32_t *)mem;
    for (unsigned i = 0; i < SLOT_WORDS; ++i)
        slots[i] = EMPTY;
    uint16_t *code = (uint16_t *)&slots[SLOT_WORDS];
    code[0] = 0xe9c0; code[1] = 0x1200; /* strd r1, r2, [r0] */
    code[2] = 0x4770; code[3] = 0xbf00; /* bx lr */
    dcache_clean((uint32_t)mem, bytes);
    icache_invalidate((uint32_t)mem, bytes);
    return 1;
}

static unsigned int count_list(uint32_t head)
{
    unsigned int n = 0;
    for (uint32_t node = WORD(head + 4); node != head; node = WORD(node + 4)) {
        if (!valid_ram(node, 0x1c) || ++n > 64)
            return 0xff;
    }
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

static int release_one(unsigned i, uint32_t *ms)
{
    void (*release)(uint32_t, void (*)(void), volatile uint32_t *) = (void *)RELEASE_FIRST_JOB;
    volatile uint32_t *done = &slots[2 * MAX_GRANTS + 2 * i];
    done[0] = done[1] = EMPTY;
    release(slots[2 * i], stub(), done);
    if (!wait_for(done, ms))
        return 0;
    slots[2 * i] = slots[2 * i + 1] = EMPTY;
    return 1;
}

static void capture(void)
{
    memset(page, 0, sizeof(page));
    page[0][0] = 2; /* layout */
    if (!rom_matches())
        return;
    uint32_t flags = F_ROM_OK | (lv ? F_LV : 0) | (is_movie_mode() ? F_MOVIE : 0);
    int recording = RECORDING_STATE;
    if (recording)
        flags |= F_RECORDING;
    uint32_t ctx = WORD(SRM_CONTEXT);
    page[1][0] = WORD(LVPATH_FIFO_H);
    page[1][1] = video_mode_resolution | video_mode_fps << 8 | recording << 24;
    page[1][2] = WORD(SRM_FLAGS);
    if (!valid_ram(ctx, 0x268) || !make_stub()) {
        page[0][1] = flags | F_STUB_FAILED;
        return;
    }
    uint32_t recdata = WORD(ctx + 0x78);
    if (!valid_ram(recdata, 16)) {
        page[0][1] = flags | F_BAD_LISTS;
        return;
    }
    page[2][0] = ctx;
    page[2][1] = WORD(ctx + 0x74);
    page[2][2] = WORD(ctx + 0x264) | count_list(recdata) << 8 | count_list(recdata + 8) << 16;

    /* A grant delivered after an earlier timeout is returned first. */
    for (unsigned i = 0; i < MAX_GRANTS; ++i) {
        uint32_t ms;
        if (slots[2 * i] != EMPTY && release_one(i, &ms))
            flags |= F_LEFTOVER_RELEASED;
    }

    unsigned granted = 0;
    if ((flags & (F_LV | F_MOVIE)) == (F_LV | F_MOVIE)) {
        void (*request)(void (*)(void), volatile uint32_t *) = (void *)REQUEST_FIRST_JOB;
        for (unsigned i = 0; i < MAX_GRANTS; ++i) {
            unsigned used = count_list(recdata), free = count_list(recdata + 8);
            if (used == 0xff || free == 0xff) { flags |= F_BAD_LISTS; break; }
            if (!free) { flags |= F_STOP_NO_FREE; break; }
            if (WORD(ctx + 0x264)) { flags |= F_STOP_PENDING; break; }
            if (RECORDING_STATE != recording) { flags |= F_STOP_RECORDING_CHANGED; break; }
            slots[2 * i] = slots[2 * i + 1] = EMPTY;
            uint32_t ms = 0;
            request(stub(), &slots[2 * i]);
            if (!wait_for(&slots[2 * i], &ms)) { flags |= F_GRANT_TIMEOUT; break; }
            uint32_t (*row)[3] = &page[4 + 2 * i];
            row[0][0] = slots[2 * i];
            row[0][1] = slots[2 * i + 1];
            row[0][2] = ms | free << 16 | used << 24;
            row[1][0] = WORD(SRM_FLAGS);
            row[1][1] = count_list(recdata) | count_list(recdata + 8) << 8;
            ++granted;
        }
        for (unsigned i = granted; i-- > 0;) {
            uint32_t ms = 0;
            if (release_one(i, &ms))
                page[5 + 2 * i][2] = ms | 0x80000000;
            else
                flags |= F_RELEASE_TIMEOUT;
        }
    }
    page[0][1] = flags;
    page[0][2] = granted;
    page[3][0] = WORD(SRM_FLAGS);
    page[3][1] = WORD(ctx + 0x264) | count_list(recdata) << 8 | count_list(recdata + 8) << 16;
    page[3][2] = RECORDING_STATE;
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
