/* 5D4.133 jobres: RAM / engine registers + one SRM first-job block + Canon engine resource locks
 * (ResLock, RAM state on Omar; released by unlock, any leftover cleared by restart); writes 3 files
 * to the SD card (B:/DCIM/100EOS5D/JR_R.MLV synthetic frame, JR_1.MLV first output, JR_L.MLV last).
 * Canon's lossless path (FE4EC7B4 / FE4ED410) locks a ResLock entry before Set and unlocks after Stop;
 * our probes never did, and only the first job per boot reads data. Here: create one entry from Canon's
 * L-RAW list FEDF6354 minus 0x00050031 (held by LV, as ML's 70D workaround), and for each of NJOBS jobs:
 * lock (FE32F8EE, wait <= 300 ms for the grant callback), 100 ms pause, LV sync, Set/Start/done/Stop,
 * unlock (FE32F9CC). Rows as jobsync, plus row 1 col 2 = {lock grants << 16 | entry ok}. */
#include "dryos.h"
#include "propvalues.h"
#include "fio-ml.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
extern void dcache_clean(uint32_t addr, uint32_t size);
extern void icache_invalidate(uint32_t addr, uint32_t size);
#define ROW_TAG 0x4a520000
#define NJOBS 4
#define ROWS (2 + 2 * NJOBS)
#define W(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define EMPTY 0xffffffff
#define RAWSZ (3192u * 774u)
#define OUTSZ 0x00800000u
#define M8 0x00040100u
#define M10 0x00000040u
static uint32_t page[ROWS][3];
static unsigned int next_row;
static volatile uint32_t *slots;   /* [0,1] srm grant, [2,3] srm release, [4,5] encoder done, [6,7] lock cb */
static uint32_t sb;
static uint32_t reslist[16];
static uint32_t (*res_create)(uint32_t *, uint32_t) = (void *)0xfe32f7a9;
static void (*res_lock)(uint32_t, void (*)(void), uint32_t) = (void *)0xfe32f8ef;
static void (*res_unlock)(uint32_t) = (void *)0xfe32f9cd;

static int make_stubs(void)
{
    if (slots) return 1;
    uint16_t *mem = malloc(96);
    if (!mem) return 0;
    slots = (volatile uint32_t *)mem;
    for (unsigned i = 0; i < 8; ++i) slots[i] = EMPTY;
    uint16_t *c = (uint16_t *)&slots[8];
    c[0] = 0xe9c0; c[1] = 0x1200; c[2] = 0x4770; c[3] = 0xbf00;             /* strd r1,r2,[r0]; bx lr */
    c[4] = 0x4a01; c[5] = 0xe9c2; c[6] = 0x0100; c[7] = 0x4770;             /* ldr r2,[pc,#4]; strd r0,r1,[r2] */
    *(volatile uint32_t *)&c[8] = (uint32_t)&slots[4];
    c[10] = 0x4a01; c[11] = 0xe9c2; c[12] = 0x0100; c[13] = 0x4770;        /* same, into slots[6..7] */
    *(volatile uint32_t *)&c[14] = (uint32_t)&slots[6];
    dcache_clean((uint32_t)mem, 96); icache_invalidate((uint32_t)mem, 96);
    return 1;
}
static void (*stub_srm(void))(void) { return (void (*)(void))((uint32_t)&slots[8] | 1); }
static void (*stub_done(void))(void) { return (void (*)(void))((uint32_t)&slots[10] | 1); }
static void (*stub_lock(void))(void) { return (void (*)(void))((uint32_t)&slots[13] | 1); }
static uint32_t free_nodes(void)
{
    uint32_t ctx = W(0x5160), rec = W(ctx + 0x78), head = rec + 8, n = 0;
    for (uint32_t node = W(head + 4); node != head && n < 64; node = W(node + 4)) n++;
    return n;
}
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
/* put the encoder bits back if LV dropped them; returns 1 if anything was rewritten */
static int guard(void)
{
    int n = 0;
    uint32_t v;
    v = W(sb + 0x82408); if ((v & M8) != M8) { v |= M8; W(0xd0082408) = v; W(sb + 0x82408) = v; n = 1; }
    v = W(sb + 0x8240c); if ((v & M8) != M8) { v |= M8; W(0xd008240c) = v; W(sb + 0x8240c) = v; n = 1; }
    v = W(sb + 0x82410); if ((v & M10) != M10) { v |= M10; W(0xd0082410) = v; W(sb + 0x82410) = v; n = 1; }
    return n;
}
static uint32_t job(uint32_t B, uint32_t input, uint32_t out, uint32_t *ms, uint32_t *rev, uint32_t *trace)
{
    volatile uint32_t *param = (void *)B, *rsc = (void *)(B + 0x100), *args = (void *)(B + 0x200);
    volatile uint32_t *list = (void *)(B + 0xc00);
    uint32_t thumb = B + 0x02600000;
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
    volatile uint32_t *c8 = (volatile uint32_t *)(sb + 0x82408);
    *unpack_shadow = 0;
    slots[4] = slots[5] = EMPTY;
    uint32_t flags = 0;
    *rev = 0;
    msleep(100);
    /* sync: wait for LV's write that clears bit 28 (its second write of the frame), at most 100 ms */
    uint32_t tu = get_us_clock();
    while (!(*c8 & 0x10000000) && get_us_clock() - tu < 60000) ;   /* first: be in the bit-28-set phase */
    while ((*c8 & 0x10000000) && get_us_clock() - tu < 100000) ;   /* then: its clearing write */
    if (!(*c8 & 0x10000000) && get_us_clock() - tu < 100000) flags |= 16;
    trace[2] = get_us_clock() - tu;
    uint32_t t0 = get_us_clock(), tj = get_ms_clock();
    trace[0] = *c8;
    set(args, stub_done());
    int had = 0;
    uint32_t minv = 0xffffffff;
    while (*unpack_shadow != 0x20 && get_us_clock() - t0 < 60000)
    {
        uint32_t v = *c8;
        if ((v & M8) == M8) had = 1; else if (had) { flags |= 32; minv = v; }
    }
    trace[1] = get_us_clock() - t0;
    if (*unpack_shadow == 0x20)
    {
        flags |= 1;
        start();
        while (slots[4] == EMPTY && get_us_clock() - t0 < 80000)
        {
            uint32_t v = *c8;
            if ((v & M8) == M8) had = 1; else if (had) { flags |= 32; minv = v; }
        }
        *rev = get_us_clock() - t0;
        uint32_t tw = get_ms_clock();
        while (slots[4] == EMPTY && (uint32_t)get_ms_clock() - tw < 1500) msleep(1);
        if (slots[4] != EMPTY) flags |= 2;
    }
    stop();
    *ms = get_ms_clock() - tj;
    trace[1] |= 0;     /* keep ready time */
    trace[0] = trace[0];
    if (minv != 0xffffffff) trace[0] = minv;
    msleep(50);
    return flags;
}
static void capture(void)
{
    memset(page, 0, sizeof(page));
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
    uint32_t frame = B + 0x01200000, out1 = B + 0x01500000, outk = B + 0x01d00000;
    make_frame(frame);
    /* Canon's L-RAW lock list without 0x00050031 */
    unsigned nres = 0;
    for (unsigned i = 0; i < 16; i++) { uint32_t r = W(0xfedf6354 + 4 * i); if (r != 0x00050031) reslist[nres++] = r; }
    uint32_t hres = (W(0xfedf6354) == 0x00010010 && W(0xfedf6354 + 60) == 0x001e000d && nres == 15) ?
                    res_create(reslist, nres) : 0;
    uint32_t grants = 0;
    uint32_t t0 = get_ms_clock(), done = 0, equal = 0, e1 = 0, el = 0;
    for (int k = 0; k < NJOBS; k++)
    {
        uint32_t out = k ? outk : out1, jms = 0, rev = 0;
        if (!hres) break;
        slots[6] = slots[7] = EMPTY;
        res_lock(hres, stub_lock(), 0x1234);
        uint32_t tl = get_ms_clock();
        while (slots[6] == EMPTY && (uint32_t)get_ms_clock() - tl < 300) msleep(1);
        if (slots[6] == EMPTY) { page[2 + k][0] = 0x80000000; break; }       /* not granted: stop here */
        grants++;
        uint32_t f = job(B, frame & 0x3fffffff, out, &jms, &rev, page[2 + NJOBS + k]);
        res_unlock(hres);
        uint32_t e = data_end(out, OUTSZ);
        if (distinct(out) > 16) f |= 4;
        if (k == 0) e1 = e;
        else if (e == e1 && e1 && !memcmp((void *)out, (void *)out1, e)) f |= 8;
        if (f & 2) done++;
        if (f & 8) equal++;
        if (k) el = e;
        page[2 + k][0] = f | (e >> 12) << 8; page[2 + k][1] = jms; page[2 + k][2] = rev;
        if (!(f & 2)) break;                            /* an unfinished job blocks the next Set */
        msleep(200);
    }
    uint32_t files = save("B:/DCIM/100EOS5D/JR_R.MLV", frame, RAWSZ);
    if (e1) files |= save("B:/DCIM/100EOS5D/JR_1.MLV", out1, e1) << 1;
    if (el) files |= save("B:/DCIM/100EOS5D/JR_L.MLV", outk, el) << 2;
    slots[2] = slots[3] = EMPTY;
    release(slots[0], stub_srm(), &slots[2]);
    ms = get_ms_clock();
    while (slots[2] == EMPTY && (uint32_t)get_ms_clock() - ms < 1500) msleep(1);
    page[0][0] = 1; page[0][1] = done; page[0][2] = equal;
    page[1][0] = e1; page[1][1] = files | (get_ms_clock() - t0) << 8; page[1][2] = grants << 16 | (hres != 0);
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row) capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
