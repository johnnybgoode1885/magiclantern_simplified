/* 5D4.133. Synthetic packed-14 input only. Based on jobdef, no output files.
 * Each job exports a bounded lossless prefix. A reload runs the batch once. */
#include "dryos.h"
#include "propvalues.h"

#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
extern void dcache_clean(uint32_t addr, uint32_t size);
extern void icache_invalidate(uint32_t addr, uint32_t size);
#define ROW_TAG 0x47520000
static const uint16_t settings[][2] = {
    {512,0},{256,0},{32,0},{2,0},{512,1},{512,5},{512,7},
    {3,7},{3072,0},{3072,7},{512,0}
};
#define NJOBS (sizeof(settings)/sizeof(settings[0]))
#define CHUNKS 56
#define ROWS (1 + (1 + CHUNKS) * NJOBS)
#define W(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define EMPTY 0xffffffff
#define RAWSZ (3192u * 774u)
#define OUTSZ 0x00800000u
#define M8 0x00040100u
#define M10 0x00000040u
static uint32_t page[ROWS][3];
static unsigned int next_row;
static volatile uint32_t *slots;   /* [0,1] srm grant, [2,3] srm release, [4,5] encoder done */
static uint32_t sb;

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
static uint32_t free_nodes(void)
{
    uint32_t ctx = W(0x5160), rec = W(ctx + 0x78), head = rec + 8, n = 0;
    for (uint32_t node = W(head + 4); node != head && n < 64; node = W(node + 4)) n++;
    return n;
}
static void make_frame(uint32_t dst)
{
    volatile uint16_t *w = (volatile uint16_t *)dst;
    for (uint32_t y = 0; y < 774; y++)
    {
        uint32_t acc = 0, nb = 0, k = 0;
        for (uint32_t x = 0; x < 1824; x++)
        {
            static const uint16_t edge[] = {0,1,2,3,4,5,6,7,8,9,10,15,16,17,21,22,
                31,32,33,63,64,65,127,128,129,254,255,256,257,383,384,385,
                510,511,512,513,639,640,641,766,767,768,769,895,896,897,1022,1023,
                1024,1025,2047,2048,4095,4096,8191,8192,16382,16383,42,85,170,341,682,1365};
            uint32_t v = edge[(x >> 1) & 63];
            acc = (acc << 14) | v; nb += 14;
            while (nb >= 16) { nb -= 16; w[y * 1596 + k++] = (acc >> nb) & 0xffff; }
        }
    }
}
static uint32_t job(unsigned k, uint32_t B, uint32_t input, uint32_t out, uint32_t *ms, uint32_t *rev, uint32_t *trace)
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
    volatile uint32_t *degeen = (void *)(B + 0x400), *twain = (void *)(B + 0x800);
    for (int i = 4; i < 8; i++) {
        degeen[i] = settings[k][0];
        degeen[i+4] = settings[k][1];
    }
    for (int i = 20; i < 24; i++) degeen[i] = 0x3fff;
    for (int i = 0; i < 4; i++) twain[i] = 0x400;                /* FE563F98 defaults */
    twain[8] = twain[9] = twain[10] = twain[11] = twain[13] = 0x80; twain[14] = 0x3fff;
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
    if (!(lv && is_movie_mode() && video_mode_fps == 25 && video_mode_resolution == 0 && RECORDING_STATE == 0 && W(0xa050 + 4) == 0 &&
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
    uint32_t frame = B + 0x01200000, out = B + 0x01500000;
    make_frame(frame);
    page[0][0] = 1;
    for (unsigned k = 0; k < NJOBS; k++)
    {
        if (!lv || !is_movie_mode() || video_mode_resolution || video_mode_fps != 25 || RECORDING_STATE)
            { page[0][0] = 0xe3; break; }
        uint32_t jms=0, rev=0, trace[3]={0};
        uint32_t *row = page[1 + k*(1+CHUNKS)];
        uint32_t f = job(k,B,frame & 0x3fffffff,out,&jms,&rev,trace);
        row[0] = f;
        row[1] = jms;
        row[2] = settings[k][0] | (settings[k][1]<<16);
        if (!(f & 2)) { page[0][0] = 0xe4; return; } /* hold grant until restart */
        if ((W(out)&0xffff)!=0xd8ff) { page[0][0] = 0xe5; break; }
        memcpy(&page[2+k*(1+CHUNKS)],(const void*)out,12*CHUNKS);
        page[0][1]++;
        msleep(200);
    }
    slots[2] = slots[3] = EMPTY;
    release(slots[0], stub_srm(), &slots[2]);
    ms = get_ms_clock();
    while (slots[2] == EMPTY && (uint32_t)get_ms_clock() - ms < 1500) msleep(1);
    page[0][2] = slots[2]!=EMPTY;
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row) capture();
    if (next_row >= ROWS) { memset(result,0,16); return; }
    result[0] = ROW_TAG | next_row;
    memcpy(result+1,page[next_row++],12);
}
