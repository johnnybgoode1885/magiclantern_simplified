/* k4_feed: per-frame 4K25 injection. After writer D0058100 starts on A,
 * replace A (stripe 1) and A+0x880E00 (stripe 2) in the descriptor words at
 * 0x6AAC40..0x6AAC60 and 0x6AB180..0x6AB1A0 with ML frame X, so the next
 * 40 ms switch hands X to readers 48/49. Any X left afterwards is mapped back.
 * Derived from k4_inject: 4K25 version. Learns A/B from writer D0058100, swaps the
 * VramCtrl ring to ML frames X/Y (stripe 1 0xEB, stripe 2 0x10) for 400 ms,
 * counts which of writers D0058100/D0058200 and readers D0058A00/D0058B00
 * use ML memory, restores. Derived from:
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

#define WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define ROW_TAG 0x4b380000
#define FEED_MS 3000
#define PHASES 3
#define ROWS 10
#define STRIPE2 0x880e00
#define FRAME_SPAN 0x1101c00
#define HOLD4K_MS 400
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

static uint32_t page[ROWS][3];
static unsigned next_row;
static volatile uint32_t *slots;

static void (*stub(void))(void) { return (void (*)(void))((uint32_t)&slots[8] | 1); }
static int make_stub(void)
{
    if (slots) return 1;
    uint16_t *mem = malloc(48);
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
           WORD(0xfe48b3b4) == SRM_CONTEXT;
}
static void fill(uint32_t dst)
{
    for (uint32_t s = 0; s < 2; ++s) {
        uint32_t base = dst + s * STRIPE2, v = s ? 0x10101010 : 0xebebebeb;
        for (uint32_t off = 0; off < 2160 * 4128; off += 4) {
            WORD(base + off) = v;
            if ((off & 0xfffff) == 0xffffc) msleep(1);
        }
    }
}


static const uint32_t regions[2][2] = {{0x6aac40, 0x6aac60}, {0x6ab180, 0x6ab1a0}};

static unsigned patch_words(uint32_t from1, uint32_t to1, uint32_t from2, uint32_t to2)
{
    unsigned n = 0;
    for (unsigned r = 0; r < 2; ++r)
        for (uint32_t p = regions[r][0]; p < regions[r][1]; p += 4) {
            uint32_t q = p | 0x40000000, v = WORD(q);
            if (PHYS(v) == PHYS(from1)) { WORD(q) = (v & 0xc0000000) | PHYS(to1); ++n; }
            else if (PHYS(v) == PHYS(from2)) { WORD(q) = (v & 0xc0000000) | PHYS(to2); ++n; }
        }
    return n;
}

static void capture(void)
{
    memset(page, 0, sizeof(page));
    page[0][0] = 1;
    if (!rom_matches() || !make_stub()) return;
    if (RECORDING_STATE != 2 || !lv) { page[0][1] = 0x100; return; }
    uint32_t shadow = WORD(MARIUS_SHADOW_PTR) | 0x40000000;
    uint32_t w1 = shadow + 0x58108, r1 = shadow + 0x58a08, r2 = shadow + 0x58b08;
    if (WORD(shadow + 0x58110) != 0x086f1020) { page[0][1] = 0x180; return; }
    uint32_t a = PHYS(WORD(w1)), b = 0, t = get_ms_clock();
    while (!b && (uint32_t)get_ms_clock() - t < 200) {
        uint32_t v = PHYS(WORD(w1));
        if (v != a) b = v;
        msleep(1);
    }
    page[0][2] = a; page[1][0] = b;
    if (!b) { page[0][1] = 0x200; return; }

    void (*request)(void (*)(void), volatile uint32_t *) = (void *)REQUEST_FIRST_JOB;
    void (*release)(uint32_t, void (*)(void), volatile uint32_t *) = (void *)RELEASE_FIRST_JOB;
    uint32_t ctx = WORD(SRM_CONTEXT);
    if (WORD(ctx + 0x264)) { page[0][1] = 0x400; return; }
    slots[0] = slots[1] = EMPTY;
    request(stub(), &slots[0]);
    if (!wait_for(&slots[0])) { page[0][1] = 0x800; return; }
    uint32_t base = (slots[0] + 0xfff) & ~0xfffu;
    uint32_t x = base + (a & 0xfff);
    page[1][2] = x;
    uint32_t tf = get_ms_clock();
    fill(x);
    page[2][1] = get_ms_clock() - tf;

    uint32_t injected = 0, reader_x = 0, reader2_x = 0, writer_x = 0, patched_words = 0, no_words = 0;
    uint32_t leftovers = 0, start = get_ms_clock();
    /* v2: 0x6AAC4C/0x6AAC50 hold s1/s2 of the buffer the readers take at the
     * next 40 ms switch, written 12-16 ms ahead (k4-order). Patch them after
     * Canon writes A there, before the switch. */
    uint32_t nx1 = 0x6aac4c | 0x40000000, nx2 = 0x6aac50 | 0x40000000;
    while ((uint32_t)get_ms_clock() - start < FEED_MS && RECORDING_STATE == 2) {
        uint32_t t1 = get_ms_clock();
        /* wait for the next-reader slot to move off A, then onto A */
        while (PHYS(WORD(nx2)) == PHYS(a + STRIPE2) && (uint32_t)get_ms_clock() - t1 < 100) msleep(1);
        while (PHYS(WORD(nx2)) != PHYS(a + STRIPE2) && (uint32_t)get_ms_clock() - t1 < 150) msleep(1);
        if (PHYS(WORD(nx2)) != PHYS(a + STRIPE2)) { ++no_words; continue; }
        uint32_t rd_before = PHYS(WORD(r1));
        uint32_t irq = cli();
        unsigned n = 0;
        uint32_t v1 = WORD(nx1), v2 = WORD(nx2);
        if (PHYS(v1) == PHYS(a)) { WORD(nx1) = (v1 & 0xc0000000) | PHYS(x); ++n; }
        if (PHYS(v2) == PHYS(a + STRIPE2)) { WORD(nx2) = (v2 & 0xc0000000) | PHYS(x + STRIPE2); ++n; }
        sei(irq);
        patched_words += n;
        ++injected;
        /* wait for the reader switch */
        uint32_t t2 = get_ms_clock();
        while (PHYS(WORD(r1)) == rd_before && (uint32_t)get_ms_clock() - t2 < 60) msleep(1);
        msleep(1);
        if (PHYS(WORD(r1)) == PHYS(x)) ++reader_x;
        if (PHYS(WORD(r2)) == PHYS(x + STRIPE2)) ++reader2_x;
        if (PHYS(WORD(w1)) == PHYS(x)) ++writer_x;
        /* map back any X Canon kept, including the patched slot */
        irq = cli();
        leftovers += patch_words(x, a, x + STRIPE2, a + STRIPE2);
        sei(irq);
    }
    uint32_t irq = cli();
    leftovers += patch_words(x, a, x + STRIPE2, a + STRIPE2);
    sei(irq);
    page[2][0] = injected; page[2][2] = patched_words;
    page[3][0] = reader_x; page[3][1] = reader2_x; page[3][2] = writer_x;
    page[4][0] = no_words; page[4][1] = leftovers; page[4][2] = get_ms_clock() - start;
    msleep(200);
    page[5][0] = PHYS(WORD(w1)); page[5][1] = PHYS(WORD(r1)); page[5][2] = RECORDING_STATE;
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
