/* 5D4.133: measure the size Canon's SRM first-job callback grants.
 *
 * Each capture reads the SRM context, then (only in idle movie Live View,
 * with no first-job request pending) requests ONE first-job buffer through
 * Canon's own API, records the callback's base and size, and immediately
 * releases it through Canon's release API. No buffer contents are touched.
 *
 * The callbacks are a 4-byte Thumb stub copied to a heap block that is never
 * freed, so a late callback (after a timeout) lands harmlessly even after this
 * module is unloaded. A grant that has not been released by the end of the
 * capture is reported; power-cycle the camera in that case. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"

const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;

extern void dcache_clean(uint32_t addr, uint32_t size);
extern void icache_invalidate(uint32_t addr, uint32_t size);

#define WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define ROW_TAG 0x53470000
#define ROWS 8
#define SRM_CONTEXT 0x00005160
#define SRM_FLAGS 0x00008b84
#define ENCODER_CONTEXT 0x0000ef28
#define LVPATH_SCANMODE (0x1362c + 0x2c)
#define REQUEST_FIRST_JOB 0xfe485e13
#define RELEASE_FIRST_JOB 0xfe488703
#define WAIT_MS 2000

#define F_ROM_OK 1u
#define F_LV 2u
#define F_MOVIE 4u
#define F_RECORDING 8u
#define F_ATTEMPTED 0x10u
#define F_GRANTED 0x20u
#define F_RELEASED 0x40u
#define F_GRANT_TIMEOUT 0x80u
#define F_RELEASE_TIMEOUT 0x100u
#define F_PENDING_BEFORE 0x200u
#define F_STUB_FAILED 0x400u
#define F_NO_RECDATA 0x800u

static uint32_t page[ROWS][3];
static unsigned int next_row;

/* Persistent slots: [0..1] grant (base,size), [2..3] release, [4..] stub code. */
static volatile uint32_t *slots;

static int valid_ram(uint32_t a, uint32_t size)
{
    uint32_t p = a & 0x3fffffff;
    return (a & 0x80000003) == 0 && p >= 0x10000 && p <= 0x04000000 - size;
}

static int rom_matches(void)
{
    /* API entry bytes (push.w {r2-r8,lr}; mov r6,r0; mov r7,r1) and the SRM
     * root/flag literals used by the request handler. */
    static const uint8_t entry[8] = {0x2d, 0xe9, 0xfc, 0x41, 0x06, 0x46, 0x0f, 0x46};
    return !memcmp((const void *)(REQUEST_FIRST_JOB - 1), entry, 8) &&
           !memcmp((const void *)(RELEASE_FIRST_JOB - 1), entry, 8) &&
           WORD(0xfe48b3b4) == SRM_CONTEXT && WORD(0xfe42e354) + 0x5c == SRM_FLAGS;
}

static int make_stub(void)
{
    if (slots)
        return 1;
    /* Intentionally leaked: Canon may call back after this module unloads. */
    uint16_t *mem = malloc(32);
    if (!mem)
        return 0;
    slots = (volatile uint32_t *)mem;
    slots[0] = slots[1] = slots[2] = slots[3] = 0xffffffff;
    mem[8] = 0xe9c0; /* strd r1, r2, [r0] */
    mem[9] = 0x1200;
    mem[10] = 0x4770; /* bx lr */
    mem[11] = 0xbf00;
    dcache_clean((uint32_t)mem, 32);
    icache_invalidate((uint32_t)mem, 32);
    return 1;
}

static unsigned int count_list(uint32_t head)
{
    unsigned int n = 0;
    for (uint32_t node = WORD(head + 4); node != head && n < 64; node = WORD(node + 4)) {
        if (!valid_ram(node, 0x1c))
            return 0xff;
        ++n;
    }
    return n;
}

static int wait_for(volatile uint32_t *slot, uint32_t *elapsed)
{
    uint32_t start = get_ms_clock();
    while (*slot == 0xffffffff) {
        if ((uint32_t)get_ms_clock() - start > WAIT_MS)
            return 0;
        msleep(5);
    }
    *elapsed = (uint32_t)get_ms_clock() - start;
    return 1;
}

static void capture(void)
{
    memset(page, 0, sizeof(page));
    uint32_t flags = 0;
    if (!rom_matches()) {
        page[0][0] = 1;
        return;
    }
    flags |= F_ROM_OK | (lv ? F_LV : 0) | (is_movie_mode() ? F_MOVIE : 0) |
             (RECORDING ? F_RECORDING : 0);
    page[0][0] = 1; /* layout version */

    uint32_t ctx = WORD(SRM_CONTEXT);
    uint32_t encoder = WORD(ENCODER_CONTEXT);
    page[1][0] = WORD(LVPATH_SCANMODE);
    if (valid_ram(encoder, 0xf24)) {
        page[1][1] = WORD(encoder + 0xf1c) << 16 | (WORD(encoder + 0xf20) & 0xffff);
        page[1][2] = WORD(encoder + 0xf0c);
    }
    page[2][0] = video_mode_resolution | video_mode_crop << 8 | lv_dispsize << 16;
    page[2][1] = video_mode_fps;
    page[2][2] = WORD(SRM_FLAGS);
    if (!valid_ram(ctx, 0x268)) {
        page[0][1] = flags;
        return;
    }
    page[3][0] = ctx;
    page[3][1] = WORD(ctx + 0x74);  /* request size */
    page[3][2] = WORD(ctx + 0x148); /* SRM mode */
    uint32_t recdata = WORD(ctx + 0x78), general = WORD(ctx + 0x80);
    page[4][0] = WORD(ctx + 0x264);
    if (valid_ram(recdata, 16) && valid_ram(general, 16))
        page[4][1] = count_list(recdata) | count_list(recdata + 8) << 8 |
                     count_list(general) << 16 | count_list(general + 8) << 24;
    else
        flags |= F_NO_RECDATA;
    if (page[4][0])
        flags |= F_PENDING_BEFORE;
    /* RAM4 idle: RecData lists hold 1 + 3 backing blocks. Require at least one
     * listed block and two well-formed lists before asking for a grant. */
    uint32_t first = page[4][1] & 0xff, second = (page[4][1] >> 8) & 0xff;
    if (first == 0xff || second == 0xff || first + second == 0)
        flags |= F_NO_RECDATA;

    int eligible = (flags & (F_LV | F_MOVIE | F_RECORDING | F_PENDING_BEFORE | F_NO_RECDATA)) ==
                   (F_LV | F_MOVIE);
    if (eligible && !make_stub())
        flags |= F_STUB_FAILED, eligible = 0;
    if (eligible) {
        void (*stub)(void) = (void (*)(void))((uint32_t)&slots[4] | 1);
        void (*request)(void (*)(void), volatile uint32_t *) = (void *)REQUEST_FIRST_JOB;
        void (*release)(uint32_t, void (*)(void), volatile uint32_t *) = (void *)RELEASE_FIRST_JOB;
        slots[0] = slots[1] = slots[2] = slots[3] = 0xffffffff;
        flags |= F_ATTEMPTED;
        uint32_t t_grant = 0, t_release = 0;
        request(stub, &slots[0]);
        if (wait_for(&slots[0], &t_grant)) {
            flags |= F_GRANTED;
            page[5][0] = slots[0];
            page[5][1] = slots[1];
            page[5][2] = t_grant;
            page[6][0] = WORD(ctx + 0x264);
            page[6][1] = WORD(SRM_FLAGS);
            if (valid_ram(recdata, 16))
                page[6][2] = count_list(recdata) | count_list(recdata + 8) << 8;
            release(slots[0], stub, &slots[2]);
            if (wait_for(&slots[2], &t_release)) {
                flags |= F_RELEASED;
                page[7][0] = slots[2];
                page[7][1] = slots[3];
                page[7][2] = t_release;
            } else {
                flags |= F_RELEASE_TIMEOUT;
            }
        } else {
            flags |= F_GRANT_TIMEOUT;
        }
    }
    page[0][1] = flags;
    page[0][2] = valid_ram(recdata, 16) ? (count_list(recdata) | count_list(recdata + 8) << 8) : 0;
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
