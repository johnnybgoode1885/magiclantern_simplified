/* 5D4.133 jobwatch: RAM / engine-register only, one Canon CR2 encoder job (Mem1ToRaw) on Canon
 * buffer A in normal 1080p25 LV, as jobdiff job 1. While LV runs (100 ms before Set) and during
 * the job, Omar's register shadow is sampled every ~1 ms for a list of words; every change is
 * logged with its time. Question: does Canon's LV rewrite registers the encoder set up (D0004000
 * channel block, routes D000500C/501C/5498, Pepper D0037050, ch42) while the job runs?
 * Rows: 0 {1|err, flags (1 ready, 2 done, 4 nonflat), job ms}, 1 {distinct bytes, events, lost},
 *       2 {t Set, t ready, t Start}, 3 {t done, t Stop, t end} (us from t0),
 *       4..4+NW/3 initial values, then events {t_us, index, value}. No card writes.
 * Needs a camera restart afterwards (no second job in the same boot). */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
extern void dcache_clean(uint32_t addr, uint32_t size);
extern void icache_invalidate(uint32_t addr, uint32_t size);
#define ROW_TAG 0x4a570000
#define ROWS 200
#define W(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define EMPTY 0xffffffff
static const uint32_t offs[] = {
    0x4000, 0x4004, 0x4008, 0x400c, 0x4010, 0x4014, 0x4018, 0x401c, 0x40d0,
    0x4300, 0x4304, 0x4308, 0x4800, 0x4808, 0x4b00, 0x4b04,
    0x5000, 0x500c, 0x501c, 0x50f0, 0x5218, 0x5220, 0x5498,
    0x3608, 0x360c, 0x3630, 0x3634,
    0x37010, 0x37050, 0x37074, 0x37078, 0x371f0, 0x371fc, 0x3724c,
    0x58d00, 0x58d08, 0x58d10, 0x58c00, 0x58600, 0x58608, 0x30100,
    0x12000, 0x12014, 0x26400, 0x26408,
};
#define NW (sizeof(offs) / sizeof(offs[0]))
#define FIRST_EV (4 + (NW + 2) / 3)
static uint32_t page[ROWS][3];
static unsigned int next_row;
static volatile uint32_t *slots;   /* [0,1] srm grant, [2,3] srm release, [4,5] encoder done */
static uint32_t last[NW];
static unsigned nev, lost;
static uint32_t sb, t0;

static int make_stubs(void)
{
    if (slots) return 1;
    uint16_t *mem = malloc(64);
    if (!mem) return 0;
    slots = (volatile uint32_t *)mem;
    for (unsigned i = 0; i < 8; ++i) slots[i] = EMPTY;
    uint16_t *c = (uint16_t *)&slots[8];
    c[0] = 0xe9c0; c[1] = 0x1200; c[2] = 0x4770; c[3] = 0xbf00;             /* strd r1,r2,[r0]; bx lr */
    c[4] = 0x4a01; c[5] = 0xe9c2; c[6] = 0x0100; c[7] = 0x4770;             /* ldr r2,[pc,#4]; strd r0,r1,[r2] */
    *(volatile uint32_t *)&c[8] = (uint32_t)&slots[4];
    dcache_clean((uint32_t)mem, 64); icache_invalidate((uint32_t)mem, 64);
    return 1;
}
static void (*stub_srm(void))(void) { return (void (*)(void))((uint32_t)&slots[8] | 1); }
static void (*stub_done(void))(void) { return (void (*)(void))((uint32_t)&slots[10] | 1); }
static uint32_t now(void) { return get_us_clock() - t0; }
static void sample(void)
{
    uint32_t t = now();
    for (unsigned i = 0; i < NW; i++)
    {
        uint32_t v = W(sb + offs[i]);
        if (v == last[i]) continue;
        last[i] = v;
        if (FIRST_EV + nev < ROWS) { page[FIRST_EV + nev][0] = t; page[FIRST_EV + nev][1] = i; page[FIRST_EV + nev][2] = v; nev++; }
        else lost++;
    }
}
/* sample until *s != EMPTY or ms elapse; returns 1 if the slot was set */
static int watch(volatile uint32_t *s, uint32_t ms)
{
    uint32_t start = get_ms_clock();
    for (;;)
    {
        sample();
        if (s && *s != EMPTY) return 1;
        if ((uint32_t)get_ms_clock() - start > ms) return 0;
        msleep(1);
    }
}
static uint32_t free_nodes(void)
{
    uint32_t ctx = W(0x5160), rec = W(ctx + 0x78), head = rec + 8, n = 0;
    for (uint32_t node = W(head + 4); node != head && n < 64; node = W(node + 4)) n++;
    return n;
}
static void capture(void)
{
    memset(page, 0, sizeof(page));
    nev = lost = 0;
    sb = W(0x41ac14b8) | 0x40000000;
    if (!make_stubs()) { page[0][0] = 0xe0; return; }
    if (!(lv && video_mode_resolution == 0 && RECORDING_STATE == 0 && W(0xa050 + 4) == 0 &&
          free_nodes() >= 3 && W(sb + 0x3724c) == 0x120))
        { page[0][0] = 0xe1; return; }
    void (*request)(void (*)(void), volatile uint32_t *) = (void *)0xfe485e13;
    void (*release)(uint32_t, void (*)(void), volatile uint32_t *) = (void *)0xfe488703;
    slots[0] = slots[1] = EMPTY;
    request(stub_srm(), &slots[0]);
    uint32_t ms = get_ms_clock();
    while (slots[0] == EMPTY && (uint32_t)get_ms_clock() - ms < 1500) msleep(1);
    if (slots[0] == EMPTY || slots[1] != 0x03458000) { page[0][0] = 0xe2; return; }
    uint32_t B = (slots[0] + 0xfff) & ~0xfffu;
    volatile uint32_t *param = (void *)B, *rsc = (void *)(B + 0x100), *args = (void *)(B + 0x200);
    volatile uint32_t *list = (void *)(B + 0xc00);
    uint32_t out = B + 0x10000, thumb = B + 0x01100000;
    memset((void *)B, 0, 0x10000);
    memset((void *)out, 0, 0x2000);
    param[0] = 1824; param[1] = param[2] = (1824 - 16) / 2; param[3] = 1; param[5] = 774 - 4;
    param[10] = (1824 - 16) / 2; param[11] = 774 - 4; param[12] = 1;
    param[13] = B + 0x300; param[14] = (uint32_t)list; param[15] = 0x06201988; param[16] = thumb;
    list[0] = out; list[1] = 0x01000000;
    rsc[5] = 0xfedf6948; rsc[6] = 4; rsc[7] = 42; rsc[8] = 21; rsc[9] = 12;
    args[0] = (uint32_t)param; args[1] = (uint32_t)rsc; args[2] = B + 0x400; args[3] = B + 0x800; args[5] = 0;
    void (*set)(volatile uint32_t *, void (*)(void)) = (void *)0xfe55e61f;
    void (*start)(void) = (void *)0xfe55e641;
    void (*stop)(void) = (void *)0xfe55e65b;
    volatile uint32_t *unpack_shadow = (volatile uint32_t *)(sb + 0x371fc);

    t0 = get_us_clock();
    for (unsigned i = 0; i < NW; i++) { last[i] = W(sb + offs[i]); page[4 + i / 3][i % 3] = last[i]; }
    watch(0, 100);                                  /* LV only */
    *unpack_shadow = 0;
    slots[4] = slots[5] = EMPTY;
    uint32_t flags = 0, tj = get_ms_clock();
    page[2][0] = now();
    set(args, stub_done());
    uint32_t ts = get_ms_clock();
    while (*unpack_shadow != 0x20 && (uint32_t)get_ms_clock() - ts < 1000) { sample(); msleep(1); }
    page[2][1] = now();
    if (*unpack_shadow == 0x20)
    {
        flags |= 1;
        page[2][2] = now();
        start();
        if (watch(&slots[4], 1500)) flags |= 2;
        page[3][0] = now();
    }
    stop();
    page[3][1] = now();
    uint32_t jms = get_ms_clock() - tj;
    watch(0, 50);
    page[3][2] = now();
    uint8_t seen[256] = {0}; unsigned d = 0;
    const volatile uint8_t *o = (const volatile uint8_t *)(out + 0x100);
    for (int i = 0; i < 2048; i++) if (!seen[o[i]]) { seen[o[i]] = 1; d++; }
    if (d > 16) flags |= 4;
    slots[2] = slots[3] = EMPTY;
    release(slots[0], stub_srm(), &slots[2]);
    ms = get_ms_clock();
    while (slots[2] == EMPTY && (uint32_t)get_ms_clock() - ms < 1500) msleep(1);
    page[0][0] = 1; page[0][1] = flags; page[0][2] = jms;
    page[1][0] = d; page[1][1] = nev; page[1][2] = lost;
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row) capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
