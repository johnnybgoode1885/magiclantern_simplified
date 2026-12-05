/* k4_inject: 4K25 version. Learns A/B from writer D0058100, swaps the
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
#define ROW_TAG 0x4b340000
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
static uint32_t find_ring(uint32_t a, uint32_t b)
{
    for (uint32_t p = 0x00400000; p < 0x02000000; p += 4) {
        uint32_t v = PHYS(WORD(p));
        if (v != a && v != b) continue;
        uint32_t w = PHYS(WORD(p + 8));
        if (!((v == a && w == b) || (v == b && w == a))) continue;
        if (WORD(p + 4) > 3 || WORD(p + 12) > 3) continue;
        return p;
    }
    return 0;
}
static uint32_t map_word(uint32_t v, uint32_t f0, uint32_t t0, uint32_t f1, uint32_t t1)
{
    uint32_t alias = v & 0xc0000000;
    if (PHYS(v) == PHYS(f0)) return alias | PHYS(t0);
    if (PHYS(v) == PHYS(f1)) return alias | PHYS(t1);
    return v;
}
static unsigned cls(uint32_t v, uint32_t a, uint32_t b, uint32_t x, uint32_t y)
{
    v = PHYS(v);
    if (v - PHYS(x) < FRAME_SPAN || v - PHYS(y) < FRAME_SPAN) return 0;
    if (v - a < FRAME_SPAN || v - b < FRAME_SPAN) return 1;
    return 2;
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

static void capture(void)
{
    memset(page, 0, sizeof(page));
    page[0][0] = 1;
    if (!rom_matches() || !make_stub()) return;
    if (RECORDING_STATE != 2 || !lv) { page[0][1] = 0x100; return; }
    uint32_t shadow = WORD(MARIUS_SHADOW_PTR) | 0x40000000;
    uint32_t w1 = shadow + 0x58108, w2 = shadow + 0x58208, r1 = shadow + 0x58a08, r2 = shadow + 0x58b08;
    if (WORD(shadow + 0x58110) != 0x086f1020) { page[0][1] = 0x180; return; } /* not 4K stripes */
    uint32_t a = PHYS(WORD(w1)), b = 0, t = get_ms_clock();
    while (!b && (uint32_t)get_ms_clock() - t < 200) {
        uint32_t v = PHYS(WORD(w1));
        if (v != a) b = v;
        msleep(1);
    }
    page[0][2] = a; page[1][0] = b;
    if (!b) { page[0][1] = 0x200; return; }
    uint32_t ring = find_ring(a, b);
    page[1][1] = ring;
    if (!ring) { page[0][1] = 0x300; return; }

    void (*request)(void (*)(void), volatile uint32_t *) = (void *)REQUEST_FIRST_JOB;
    void (*release)(uint32_t, void (*)(void), volatile uint32_t *) = (void *)RELEASE_FIRST_JOB;
    uint32_t ctx = WORD(SRM_CONTEXT);
    if (WORD(ctx + 0x264)) { page[0][1] = 0x400; return; }
    slots[0] = slots[1] = EMPTY;
    request(stub(), &slots[0]);
    if (!wait_for(&slots[0])) { page[0][1] = 0x800; return; }
    uint32_t base = (slots[0] + 0xfff) & ~0xfffu;
    uint32_t x = base + (a & 0xfff), y = base + 0x1200000 + (b & 0xfff);
    page[1][2] = x; page[2][0] = y;
    uint32_t tf = get_ms_clock();
    fill(x); fill(y);
    page[2][1] = get_ms_clock() - tf;

    uint32_t mon[4] = {w1, w2, r1, r2};
    uint32_t counts[4][3] = {{0}};
    uint32_t irq = cli();
    uint32_t v0 = WORD(ring), v1 = WORD(ring + 8);
    int ok = (PHYS(v0) == a && PHYS(v1) == b) || (PHYS(v0) == b && PHYS(v1) == a);
    if (ok) { WORD(ring) = map_word(v0, a, x, b, y); WORD(ring + 8) = map_word(v1, a, x, b, y); }
    sei(irq);
    page[2][2] = ok;
    if (ok) {
        uint32_t samples = 0, start = get_ms_clock();
        while ((uint32_t)get_ms_clock() - start < HOLD4K_MS && RECORDING_STATE == 2) {
            for (unsigned m = 0; m < 4; ++m) ++counts[m][cls(WORD(mon[m]), a, b, x, y)];
            ++samples;
            msleep(4);
        }
        irq = cli();
        uint32_t e0 = WORD(ring), e1 = WORD(ring + 8);
        WORD(ring) = map_word(e0, x, a, y, b);
        WORD(ring + 8) = map_word(e1, x, a, y, b);
        sei(irq);
        page[3][0] = samples; page[3][1] = WORD(ring); page[3][2] = WORD(ring + 8);
        for (unsigned m = 0; m < 4; ++m) {
            page[4 + m][0] = counts[m][0]; page[4 + m][1] = counts[m][1]; page[4 + m][2] = counts[m][2];
        }
    }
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
