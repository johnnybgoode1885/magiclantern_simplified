/* 5D4.133: CPU speed benchmark for repacking one 1080p LV raw frame (1824x774, 16-bit words)
 * into packed 14-bit (ML raw14 layout: 8 px -> 7 x 16-bit words), using CACHED memory.
 * Source = Canon's EDMAC 8 buffer (cached alias, read-only, cache invalidated first);
 * destination = one SRM first-job block (taken and released like the hold probe).
 * Runs: cached memcpy 2.8 MB, repack x3, then dcache_clean of the output. Times in us.
 * No writes to Canon memory or registers. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
extern void dcache_clean(uint32_t addr, uint32_t size);
extern void icache_invalidate(uint32_t addr, uint32_t size);
#define ROW_TAG 0x52500000
#define ROWS 6
#define WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define EMPTY 0xffffffff
#define W 1824
#define H 774
static uint32_t page[ROWS][3];
static unsigned int next_row;
static volatile uint32_t *slots;

static void (*stub(void))(void) { return (void (*)(void))((uint32_t)&slots[8] | 1); }
static int make_stub(void)
{
    if (slots) return 1;
    uint16_t *mem = malloc(48);
    if (!mem) return 0;
    slots = (volatile uint32_t *)mem;
    for (unsigned i = 0; i < 8; ++i) slots[i] = EMPTY;
    uint16_t *c = (uint16_t *)&slots[8];
    c[0] = 0xe9c0; c[1] = 0x1200; c[2] = 0x4770; c[3] = 0xbf00;
    dcache_clean((uint32_t)mem, 48); icache_invalidate((uint32_t)mem, 48);
    return 1;
}
static int wait_for(volatile uint32_t *s)
{
    uint32_t t = get_ms_clock();
    while (*s == EMPTY) { if ((uint32_t)get_ms_clock() - t > 1500) return 0; msleep(2); }
    return 1;
}
static uint32_t free_nodes(void)
{
    uint32_t ctx = WORD(0x5160), rec = WORD(ctx + 0x78), head = rec + 8, n = 0;
    for (uint32_t node = WORD(head + 4); node != head && n < 64; node = WORD(node + 4)) n++;
    return n;
}

/* 8 x 14-bit samples (in 16-bit words) -> 7 x 16-bit words, ML raw14 order */
static void __attribute__((optimize("O3"))) repack(const uint16_t *src, uint16_t *dst, unsigned rows)
{
    for (unsigned r = 0; r < rows; r++)
        for (unsigned x = 0; x < W; x += 8, src += 8, dst += 7)
        {
            uint32_t a = src[0], b = src[1], c = src[2], d = src[3];
            uint32_t e = src[4], f = src[5], g = src[6], h = src[7];
            dst[0] = a << 2 | b >> 12;
            dst[1] = b << 4 | c >> 10;
            dst[2] = c << 6 | d >> 8;
            dst[3] = d << 8 | e >> 6;
            dst[4] = e << 10 | f >> 4;
            dst[5] = f << 12 | g >> 2;
            dst[6] = g << 14 | h;
        }
}

static void capture(void)
{
    memset(page, 0, sizeof(page));
    page[0][0] = 0x52504b31;
    page[0][1] = video_mode_resolution | video_mode_fps << 8 | lv << 16 | RECORDING_STATE << 24;
    if (!(lv && is_movie_mode() && video_mode_resolution == 0 && RECORDING_STATE == 0) || !make_stub())
        { page[0][2] = 1; return; }
    if (free_nodes() < 3 || WORD(WORD(0x5160) + 0x264))
        { page[0][2] = 2; return; }
    void (*request)(void (*)(void), volatile uint32_t *) = (void *)0xfe485e13;
    void (*release)(uint32_t, void (*)(void), volatile uint32_t *) = (void *)0xfe488703;
    slots[0] = slots[1] = EMPTY;
    request(stub(), &slots[0]);
    if (!wait_for(&slots[0]) || slots[1] != 0x03458000) { page[0][2] = 3; return; }
    uint32_t block = (slots[0] & ~0x40000000u) + 0x1000;      /* cached alias */
    block &= ~0xfffu;
    uint32_t src = shamem_read(0xd0026408) & 0x3fffffff;        /* cached alias of a ch8 buffer */
    uint32_t bytes16 = W * H * 2, bytes14 = W * H * 14 / 8;
    page[1][0] = src;
    uint64_t t = get_us_clock();
    memcpy((void *)block, (void *)src, bytes16);
    page[1][1] = (uint32_t)(get_us_clock() - t);                /* cached memcpy 2.8 MB */
    for (int i = 0; i < 3; i++)
    {
        t = get_us_clock();
        repack((const uint16_t *)src, (uint16_t *)(block + 0x00400000), H);
        page[2][i] = (uint32_t)(get_us_clock() - t);            /* repack 2.8 MB -> 2.47 MB */
    }
    t = get_us_clock();
    dcache_clean(block + 0x00400000, bytes14);
    page[1][2] = (uint32_t)(get_us_clock() - t);                /* write-back of the output */
    page[3][0] = WORD((block + 0x00400000) | 0x40000000);       /* uncached readback sanity */
    page[3][1] = ((volatile uint16_t *)src)[W * 2];
    slots[2] = slots[3] = EMPTY;
    release(slots[0], stub(), &slots[2]);
    page[3][2] = wait_for(&slots[2]);
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row) capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
