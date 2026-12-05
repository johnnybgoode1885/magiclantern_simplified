/* hfr_feed: per-frame injection. While Canon's writer fills buffer A, the
 * ring entry for A is pointed at ML frame X so the frame-done message (and the
 * encoder/preview readers) take X; the entry is restored as soon as the
 * readers have taken X, before the writer reuses that entry.
 *
 * Original header of the derived inject probe follows.
 * 5D4.133, RAM only: during a stock HD120P recording, redirect one candidate
 * packed-buffer table at a time to an ML SRM buffer holding a split pattern,
 * sample which DMA channels follow, then restore the table.
 *
 * Candidates: pairs of words that
 * hold the two alternating packed sources A/B. Each phase checks the pair holds
 * exactly {A, B}, replaces A->X and B->Y under cli, samples for HOLD_MS, then
 * maps X->A and Y->B back under cli. The SRM buffer is released 200 ms after
 * the last restore. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"

const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
extern void dcache_clean(uint32_t addr, uint32_t size);
extern void icache_invalidate(uint32_t addr, uint32_t size);
extern int hpcopy_reserve(int *channel);
extern int hpcopy_release(int channel);
extern int xdmac_copy_sync(int channel, void *dst, void *src, unsigned int size);

#define WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define ROW_TAG 0x48460500
#define PHASES 3
#define ROWS 8
#define FEED_MS 3000
#define HD120_STAGE_PTR 0x00007bdc
#define MARIUS_SHADOW_PTR 0x00009fe8
#define SRM_CONTEXT 0x00005160
#define SRM_FLAGS 0x00008b84
#define REQUEST_FIRST_JOB 0xfe485e13
#define RELEASE_FIRST_JOB 0xfe488703
#define FRAME_BYTES 0x1c2000
#define HOLD_MS 600
#define EMPTY 0xffffffff
#define PHYS(v) ((v) & 0x3fffffff)

/* Pairs filled at run time: [0] the {addr,state,addr,state} ring found in heap
 * (block size word 0x20 eight bytes before), [1] job +7C words 0x365F0/0x366CC,
 * [2] unused. */
static uint32_t pair_addr[PHASES][2] __attribute__((unused));

static uint32_t find_ring(uint32_t a, uint32_t b)
{
    for (uint32_t p = 0x00400000; p < 0x02000000; p += 4) {
        uint32_t v = PHYS(WORD(p));
        if (v != a && v != b) continue;
        uint32_t w = PHYS(WORD(p + 8));
        if (!((v == a && w == b) || (v == b && w == a))) continue;
        if (WORD(p + 4) > 3 || WORD(p + 12) > 3 || WORD(p - 8) != 0x20) continue;
        return p;
    }
    return 0;
}

static uint32_t page[ROWS][3];
static unsigned next_row;
static volatile uint32_t *slots;

static void (*stub(void))(void) { return (void (*)(void))((uint32_t)&slots[8] | 1); }

static int make_stub(void)
{
    if (slots) return 1;
    uint16_t *mem = malloc(48); /* intentionally never freed */
    if (!mem) return 0;
    slots = (volatile uint32_t *)mem;
    for (unsigned i = 0; i < 8; ++i) slots[i] = EMPTY;
    uint16_t *code = (uint16_t *)&slots[8];
    code[0] = 0xe9c0; code[1] = 0x1200; code[2] = 0x4770; code[3] = 0xbf00;
    dcache_clean((uint32_t)mem, 48);
    icache_invalidate((uint32_t)mem, 48);
    return 1;
}

static int wait_for(volatile uint32_t *slot)
{
    uint32_t start = get_ms_clock();
    while (*slot == EMPTY) {
        if ((uint32_t)get_ms_clock() - start > 1500) return 0;
        msleep(2);
    }
    return 1;
}

static int rom_matches(void)
{
    static const uint8_t entry[8] = {0x2d, 0xe9, 0xfc, 0x41, 0x06, 0x46, 0x0f, 0x46};
    return !memcmp((const void *)(REQUEST_FIRST_JOB - 1), entry, 8) &&
           !memcmp((const void *)(RELEASE_FIRST_JOB - 1), entry, 8) &&
           WORD(0xfe48b3b4) == SRM_CONTEXT && WORD(0xfe1129f0) == HD120_STAGE_PTR;
}

static uint32_t classify(uint32_t v, uint32_t a, uint32_t b, uint32_t x, uint32_t y)
{
    v = PHYS(v);
    if (v == PHYS(x) || v == PHYS(y)) return 1;   /* ours */
    if (v == PHYS(a) || v == PHYS(b)) return 2;   /* Canon's */
    return 3;
}

static uint32_t map_word(uint32_t v, uint32_t from0, uint32_t to0, uint32_t from1, uint32_t to1)
{
    /* Keep the alias bits of the word being replaced. */
    uint32_t alias = v & 0xc0000000;
    if (PHYS(v) == PHYS(from0)) return alias | PHYS(to0);
    if (PHYS(v) == PHYS(from1)) return alias | PHYS(to1);
    return v;
}


static void capture(void)
{
    memset(page, 0, sizeof(page));
    page[0][0] = 1;
    if (!rom_matches() || !make_stub()) return;
    if (RECORDING_STATE != 2 || !lv) { page[0][1] = 0x100; return; }
    uint32_t stage = WORD(HD120_STAGE_PTR);
    uint32_t shadow = WORD(MARIUS_SHADOW_PTR) | 0x40000000;
    uint32_t a = PHYS(WORD(stage + 0x24)), b = 0, t = get_ms_clock();
    while (!b && (uint32_t)get_ms_clock() - t < 200) {
        uint32_t v = PHYS(WORD(stage + 0x24));
        if (v != a) b = v;
        msleep(1);
    }
    page[0][2] = a; page[1][0] = b;
    if (!a || !b) { page[0][1] = 0x200; return; }
    uint32_t ring = find_ring(a, b);
    page[1][1] = ring;
    if (!ring) { page[0][1] = 0x300; return; }
    uint32_t entry = PHYS(WORD(ring)) == a ? ring : ring + 8;
    uint32_t a_word = WORD(entry);          /* Canon's word, alias included */

    void (*request)(void (*)(void), volatile uint32_t *) = (void *)REQUEST_FIRST_JOB;
    void (*release)(uint32_t, void (*)(void), volatile uint32_t *) = (void *)RELEASE_FIRST_JOB;
    uint32_t ctx = WORD(SRM_CONTEXT);
    if (WORD(ctx + 0x264)) { page[0][1] = 0x400; return; }
    slots[0] = slots[1] = EMPTY;
    request(stub(), &slots[0]);
    if (!wait_for(&slots[0])) { page[0][1] = 0x800; return; }
    uint32_t base = (slots[0] + 0xff) & ~0xffu;
    uint32_t xs[2] = {base + (a & 0xff), base + 0x200000 + (a & 0xff)};
    unsigned k = 0;
    uint32_t x = xs[0];
    uint32_t x_word = (a_word & 0xc0000000) | PHYS(x);
    page[1][2] = x;
    uint32_t master = base + 0x400000;
    for (uint32_t row = 0; row < 720; ++row)
        for (uint32_t col = 0; col < 2560; col += 4) {
            uint32_t v = col < 1280 ? 0xebebebeb : 0x10101010;
            WORD(master + row * 2560 + col) = v;
            WORD(xs[0] + row * 2560 + col) = v;
            WORD(xs[1] + row * 2560 + col) = v;
        }
    uint32_t refresh_fail = 0, refresh_us_max = 0, skip = 0;

    uint32_t writer = shadow + 0x58108, reader = shadow + 0x58a08; /* writer: Omar EDMAC D0058100 (hfr-chan-scan) */
    uint32_t injected = 0, w_timeouts = 0, r_timeouts = 0, reader_saw_x = 0, writer_saw_x = 0;
    uint32_t max_take_ms = 0, mismatch = 0;
    uint32_t start = get_ms_clock();
    while ((uint32_t)get_ms_clock() - start < FEED_MS && RECORDING_STATE == 2) {
        /* 1: wait until the writer D0058100 has started on A. */
        uint32_t t1 = get_ms_clock();
        while (PHYS(WORD(writer)) != a) {
            if (PHYS(WORD(writer)) == PHYS(x)) ++writer_saw_x;
            if ((uint32_t)get_ms_clock() - t1 > 50) break;
            msleep(1);
        }
        if (PHYS(WORD(writer)) != a) { ++w_timeouts; continue; }
        x = xs[k];
        x_word = (a_word & 0xc0000000) | PHYS(x);
        ++skip;
        /* 2: point A's ring entry at X (only if Canon still holds A there). */
        uint32_t irq = cli();
        int ok = WORD(entry) == a_word;
        if (ok) WORD(entry) = x_word;
        sei(irq);
        if (!ok) { ++mismatch; msleep(1); continue; }
        /* 3: wait until the frame-done path (stage +24) takes X, restore at
         * once (the reader is reprogrammed later from the job), then check
         * that reader 48 took X. */
        uint32_t t2 = get_ms_clock();
        while (PHYS(WORD(stage + 0x24)) != PHYS(x) && (uint32_t)get_ms_clock() - t2 < 20)
            msleep(1);
        uint32_t took = get_ms_clock() - t2;
        int staged = PHYS(WORD(stage + 0x24)) == PHYS(x);
        irq = cli();
        if (WORD(entry) == x_word) WORD(entry) = a_word;
        else ++mismatch;
        sei(irq);
        if (took > max_take_ms) max_take_ms = took;
        if (staged) {
            ++injected;
            uint32_t t4 = get_ms_clock();
            while (PHYS(WORD(reader)) != PHYS(x) && (uint32_t)get_ms_clock() - t4 < 20)
                msleep(1);
            if (PHYS(WORD(reader)) == PHYS(x)) ++reader_saw_x;
        } else {
            ++r_timeouts;
        }
        /* Refresh the buffer just used (the writer may have touched it) while
         * the other one is used next; ~14 ms fits in the 20 ms A period. */
        {
            int ch = -1;
            uint32_t u = get_us_clock();
            if (hpcopy_reserve(&ch) == 0) {
                if (xdmac_copy_sync(ch, (void *)x, (void *)master, FRAME_BYTES)) ++refresh_fail;
                hpcopy_release(ch);
            } else {
                ++refresh_fail;
            }
            u = get_us_clock() - u;
            if (u > refresh_us_max) refresh_us_max = u;
            k ^= 1;
        }
        /* 4: wait for the writer to move off A (onto B) before the next round. */
        uint32_t t3 = get_ms_clock();
        while (PHYS(WORD(writer)) == a && (uint32_t)get_ms_clock() - t3 < 30)
            msleep(1);
        if (PHYS(WORD(writer)) == PHYS(x)) ++writer_saw_x;
    }
    /* Final safety restore. */
    uint32_t irq = cli();
    if (PHYS(WORD(entry)) == PHYS(xs[0]) || PHYS(WORD(entry)) == PHYS(xs[1])) WORD(entry) = a_word;
    sei(irq);
    page[2][0] = injected; page[2][1] = w_timeouts; page[2][2] = r_timeouts;
    page[3][0] = reader_saw_x; page[3][1] = writer_saw_x; page[3][2] = max_take_ms;
    page[4][0] = mismatch; page[4][1] = WORD(entry); page[4][2] = WORD(entry == ring ? ring + 8 : ring);
    page[5][0] = get_ms_clock() - start;
    page[5][1] = refresh_fail; page[5][2] = refresh_us_max;
    page[6][0] = skip;
    msleep(300);
    slots[2] = slots[3] = EMPTY;
    release(slots[0], stub(), &slots[2]);
    page[0][1] = 1 | (wait_for(&slots[2]) ? 2 : 0x1000);
}

void rawprobe_run(uint32_t result[4])
{
    if (!next_row) capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
