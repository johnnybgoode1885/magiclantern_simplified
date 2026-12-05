/* 5D4.133 jobwatch3: RAM / engine registers + one SRM first-job block; writes 3 files to the SD card
 * (B:/DCIM/100EOS5D/JW3_R.MLV synthetic packed-14 frame, JW3_1.MLV / JW3_2.MLV compressed outputs).
 * v3: job 2 starts 1 s after job 1 and BOTH jobs are watched (separate event lists).
 * Two Canon CR2 encoder jobs (Mem1ToRaw) in normal 1080p25 LV, both on a SYNTHETIC packed-14 frame
 * (ML raw14 layout, 1824x774, 3192 B/row) generated in the SRM block, in the jobwatch flow (shadow
 * sampled ~1 ms during job 1). Questions: does the encoder read a known frame exactly (offline
 * decode), and does a second job in the same boot complete?
 * Rows: 0 {1|err, flags1, ms1}, 1 {distinct1, events, lost}, 2 {flags2, ms2, distinct2},
 *       3 {end1, end2, files}, 4.. initial values, then events {t_us, index, value}. */
#include "dryos.h"
#include "propvalues.h"
#include "fio-ml.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
extern void dcache_clean(uint32_t addr, uint32_t size);
extern void icache_invalidate(uint32_t addr, uint32_t size);
#define ROW_TAG 0x4a330000
#define ROWS 400
#define W(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define EMPTY 0xffffffff
static const uint32_t offs[] = {
    0x4000, 0x4004, 0x4008, 0x4300, 0x4304,
    0x5000, 0x500c, 0x501c, 0x50f0, 0x5218, 0x5220, 0x5498,
    0x3040, 0x3044, 0x3340, 0x3348, 0x368c, 0x3608, 0x360c, 0x3630, 0x3634,
    0x12000, 0x12008, 0x12014, 0x12020, 0x130c8, 0x130cc, 0x13248, 0x13260, 0x13268,
    0x37010, 0x37050, 0x37074, 0x37078, 0x370d0, 0x370e0, 0x371f0, 0x371fc, 0x37b18, 0x37b24, 0x3724c,
    0x58d00, 0x58d08, 0x58d0c, 0x58d10, 0x58d18, 0x58dd0, 0x58600, 0x58608, 0x586d0, 0x30100, 0x30108,
    0x75418, 0x7640c, 0x79418, 0x7a408, 0x82408, 0x8240c, 0x82410,
    0x58c00, 0x26408,
};
#define NW (sizeof(offs) / sizeof(offs[0]))
#define FIRST_EV (4 + (NW + 2) / 3)
static uint32_t page[ROWS][3];
static unsigned int next_row;
static volatile uint32_t *slots;   /* [0,1] srm grant, [2,3] srm release, [4,5] encoder done */
static uint32_t last[NW];
static unsigned nev, lost, ev_base;
static uint32_t sb, t0;
static unsigned ev_end;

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
        if (ev_base + nev < ev_end) { page[ev_base + nev][0] = t; page[ev_base + nev][1] = i; page[ev_base + nev][2] = v; nev++; }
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

#define RAWSZ (3192u * 774u)
static int save(const char *name, uint32_t addr, uint32_t size)
{
    FILE *f = FIO_CreateFile(name);
    if (!f) return 0;
    int n = FIO_WriteFile(f, (void *)addr, size);
    FIO_CloseFile(f);
    return n == (int)size;
}
static void make_frame(uint32_t dst)
{
    volatile uint16_t *w = (volatile uint16_t *)dst;
    for (uint32_t y = 0; y < 774; y++)
    {
        uint32_t acc = 0, nb = 0, k = 0;
        for (uint32_t x = 0; x < 1824; x++)
        {
            uint32_t v = (1024 + x * 5 + y * 3 + ((x * y) & 63)) & 0x3fff;
            acc = (acc << 14) | v; nb += 14;
            while (nb >= 16) { nb -= 16; w[y * 1596 + k++] = (acc >> nb) & 0xffff; }
        }
    }
}
static uint32_t data_end(uint32_t out, uint32_t size)
{
    uint32_t e = 0;
    for (uint32_t o = size; o > 0; o -= 0x1000)
        if (W(out + o - 4) || W(out + o - 0x800)) { e = o; break; }
    while (e && !W(out + e - 4)) e -= 4;
    return e;
}
static unsigned distinct(uint32_t out)
{
    uint8_t seen[256] = {0}; unsigned d = 0;
    const volatile uint8_t *o = (const volatile uint8_t *)(out + 0x100);
    for (int i = 0; i < 2048; i++) if (!seen[o[i]]) { seen[o[i]] = 1; d++; }
    return d;
}
#define OUTSZ 0x00800000u
/* one job; returns flags 1 ready, 2 done; *ms = Set..Stop */
static uint32_t job(uint32_t B, uint32_t input, uint32_t out, int watching, uint32_t *ms)
{
    volatile uint32_t *param = (void *)B, *rsc = (void *)(B + 0x100), *args = (void *)(B + 0x200);
    volatile uint32_t *list = (void *)(B + 0xc00);
    uint32_t thumb = B + 0x02600000;           /* thumbnail scratch: last 14 MB */
    memset((void *)B, 0, 0x10000);
    memset((void *)out, 0, OUTSZ);
    param[0] = 1824; param[1] = param[2] = (1824 - 16) / 2; param[3] = 1; param[5] = 774 - 4;
    param[10] = (1824 - 16) / 2; param[11] = 774 - 4; param[12] = 1;
    param[13] = B + 0x300; param[14] = (uint32_t)list; param[15] = input; param[16] = thumb;
    list[0] = out; list[1] = OUTSZ;
    rsc[5] = 0xfedf6948; rsc[6] = 4; rsc[7] = 42; rsc[8] = 21; rsc[9] = 12;
    args[0] = (uint32_t)param; args[1] = (uint32_t)rsc; args[2] = B + 0x400; args[3] = B + 0x800; args[5] = 0;
    void (*set)(volatile uint32_t *, void (*)(void)) = (void *)0xfe55e61f;
    void (*start)(void) = (void *)0xfe55e641;
    void (*stop)(void) = (void *)0xfe55e65b;
    volatile uint32_t *unpack_shadow = (volatile uint32_t *)(sb + 0x371fc);
    if (watching) watch(0, 100);
    *unpack_shadow = 0;
    slots[4] = slots[5] = EMPTY;
    uint32_t flags = 0, tj = get_ms_clock();
    set(args, stub_done());
    uint32_t ts = get_ms_clock();
    while (*unpack_shadow != 0x20 && (uint32_t)get_ms_clock() - ts < 1000) { if (watching) sample(); msleep(1); }
    if (*unpack_shadow == 0x20)
    {
        flags |= 1;
        start();
        if (watching) { if (watch(&slots[4], 1500)) flags |= 2; }
        else
        {
            uint32_t tw = get_ms_clock();
            while (slots[4] == EMPTY && (uint32_t)get_ms_clock() - tw < 1500) msleep(1);
            if (slots[4] != EMPTY) flags |= 2;
        }
    }
    stop();
    *ms = get_ms_clock() - tj;
    if (watching) watch(0, 50);
    else msleep(50);
    return flags;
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
    uint32_t B = (slots[0] + 0xfff) & ~0xfffu;          /* uncached */
    uint32_t frame = B + 0x01200000, out1 = B + 0x01500000, out2 = B + 0x01d00000;
    make_frame(frame);
    t0 = get_us_clock();
    for (unsigned i = 0; i < NW; i++) { last[i] = W(sb + offs[i]); page[4 + i / 3][i % 3] = last[i]; }
    uint32_t ms1 = 0, ms2 = 0;
    ev_base = FIRST_EV; ev_end = FIRST_EV + 180;
    uint32_t f1 = job(B, frame & 0x3fffffff, out1, 1, &ms1);
    unsigned nev1 = nev, lost1 = lost;
    uint32_t d1 = distinct(out1), e1 = data_end(out1, OUTSZ);
    uint32_t f2 = 0, d2 = 0, e2 = 0;
    unsigned nev2 = 0, lost2 = 0;
    if (f1 & 2)
    {
        msleep(1000);
        for (unsigned i = 0; i < NW; i++) { last[i] = W(sb + offs[i]); page[ev_end + i / 3][i % 3] = last[i]; }
        ev_base = ev_end + (NW + 2) / 3; ev_end = ROWS; nev = lost = 0;
        f2 = job(B, frame & 0x3fffffff, out2, 1, &ms2);
        nev2 = nev; lost2 = lost;
        d2 = distinct(out2); e2 = data_end(out2, OUTSZ);
    }
    uint32_t files = save("B:/DCIM/100EOS5D/JW3_R.MLV", frame, RAWSZ);
    if (e1) files |= save("B:/DCIM/100EOS5D/JW3_1.MLV", out1, e1) << 1;
    if (e2) files |= save("B:/DCIM/100EOS5D/JW3_2.MLV", out2, e2) << 2;
    slots[2] = slots[3] = EMPTY;
    release(slots[0], stub_srm(), &slots[2]);
    ms = get_ms_clock();
    while (slots[2] == EMPTY && (uint32_t)get_ms_clock() - ms < 1500) msleep(1);
    page[0][0] = 1; page[0][1] = f1; page[0][2] = ms1;
    page[1][0] = d1; page[1][1] = nev1 | lost1 << 16; page[1][2] = nev2 | lost2 << 16;
    page[2][0] = f2; page[2][1] = ms2; page[2][2] = d2;
    page[3][0] = e1; page[3][1] = e2; page[3][2] = files;
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row) capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
