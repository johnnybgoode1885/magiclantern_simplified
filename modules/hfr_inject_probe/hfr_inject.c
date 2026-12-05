/* 5D4.133, RAM only: during a stock HD120P recording, redirect one candidate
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
#define ROW_TAG 0x484a0000
#define PHASES 3
#define ROWS (2 + 4 * PHASES)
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
static uint32_t pair_addr[PHASES][2];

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
        msleep(2);
    }
    page[0][2] = a; page[1][0] = b;
    if (!a || !b) { page[0][1] = 0x200; return; }
    uint32_t ring = find_ring(a, b);
    pair_addr[0][0] = ring; pair_addr[0][1] = ring + 8;
    pair_addr[1][0] = 0x365f0; pair_addr[1][1] = 0x366cc;
    pair_addr[2][0] = pair_addr[2][1] = 0;
    page[13][2] = ring;

    /* One SRM grant, pattern in two frames: left half 0xEB, right half 0x10. */
    void (*request)(void (*)(void), volatile uint32_t *) = (void *)REQUEST_FIRST_JOB;
    void (*release)(uint32_t, void (*)(void), volatile uint32_t *) = (void *)RELEASE_FIRST_JOB;
    uint32_t ctx = WORD(SRM_CONTEXT);
    if (WORD(ctx + 0x264)) { page[0][1] = 0x400; return; }
    slots[0] = slots[1] = EMPTY;
    request(stub(), &slots[0]);
    if (!wait_for(&slots[0])) { page[0][1] = 0x800; return; }
    uint32_t base = (slots[0] + 0xff) & ~0xffu;            /* uncached alias */
    uint32_t x = base + (PHYS(a) & 0xff), y = base + 0x200000 + (PHYS(b) & 0xff);
    page[1][1] = x; page[1][2] = y;
    for (uint32_t f = 0; f < 2; ++f) {
        uint32_t dst = f ? y : x;
        for (uint32_t row = 0; row < 720; ++row)
            for (uint32_t col = 0; col < 2560; col += 4)
                WORD(dst + row * 2560 + col) = col < 1280 ? 0xebebebeb : 0x10101010;
    }

    uint32_t mon[4] = {stage + 0x24, shadow + 0x26908, shadow + 0x58a08, shadow + 0x58c08};
    for (unsigned p = 0; p < PHASES; ++p) {
        uint32_t (*r)[3] = &page[2 + 4 * p];
        uint32_t w0 = pair_addr[p][0], w1 = pair_addr[p][1];
        if (!w0) continue;
        uint32_t irq = cli();
        uint32_t v0 = WORD(w0), v1 = WORD(w1);
        int ok = (PHYS(v0) == a && PHYS(v1) == b) || (PHYS(v0) == b && PHYS(v1) == a);
        if (ok) {
            WORD(w0) = map_word(v0, a, x, b, y);
            WORD(w1) = map_word(v1, a, x, b, y);
        }
        sei(irq);
        r[0][0] = v0; r[0][1] = v1; r[0][2] = ok;
        if (!ok) continue;
        uint32_t counts[4][3] = {{0}};
        uint32_t samples = 0, start = get_ms_clock();
        while ((uint32_t)get_ms_clock() - start < HOLD_MS && RECORDING_STATE == 2) {
            for (unsigned m = 0; m < 4; ++m)
                ++counts[m][classify(WORD(mon[m]), a, b, x, y) - 1];
            ++samples;
            msleep(4);
        }
        irq = cli();
        uint32_t e0 = WORD(w0), e1 = WORD(w1);
        WORD(w0) = map_word(e0, x, a, y, b);
        WORD(w1) = map_word(e1, x, a, y, b);
        sei(irq);
        /* counts packed: ours | canon<<10 | other<<20 */
        for (unsigned m = 0; m < 4; ++m) {
            uint32_t c = counts[m][0] | counts[m][1] << 10 | counts[m][2] << 20;
            if (m < 3) r[1][m] = c; else r[2][0] = c;
        }
        r[2][1] = samples; r[2][2] = e0;
        r[3][0] = e1; r[3][1] = WORD(w0); r[3][2] = WORD(w1);
        msleep(150);
    }
    msleep(200);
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
