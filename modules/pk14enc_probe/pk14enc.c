/* 5D4.133: packed-14 1080p capture (ML-driven ch8, as pk14run) + Canon CR2 lossless encode of each
 * frame (Mem1ToRaw via FE55E61E/FE55E640/FE55E65A, settings as m1r-oneframe-v3 test a), 20 frames.
 * RAM / engine registers + one SRM first-job block; saves the last raw frame and its compressed
 * output to the SD card (B:/DCIM/100EOS5D/PK14E_R.MLV / PK14E_J.MLV). Requires operator approval.
 * Call 1 (normal LV, --reload-probe): save the 12 enable words, set packed selector. MENU.
 * Call 2 (--probe-words only): run; restore selector; release SRM block.
 * Rows: 0 {phase|err, frames captured, frames encoded}, 1 {total ms, SRM block, last output size},
 *       2 {min size, max size, sum KB}, 3 {max encode us, avg capture us, files written},
 *       4.. per frame {capture end offset, encode us, compressed size}. */
#include "dryos.h"
#include "propvalues.h"
#include "fio-ml.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
extern void dcache_clean(uint32_t addr, uint32_t size);
extern void icache_invalidate(uint32_t addr, uint32_t size);
#define ROW_TAG 0x50450000
#define ROWS 24
#define W(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define FRAME (3192u * 774u)
#define EMPTY 0xffffffff
#define NFRAMES 20
static const uint32_t regs[12] = { 0x1178, 0x1224, 0x124c, 0x1274, 0x12c4, 0x13c4, 0x1524,
                                   0x79f0, 0x79f8, 0x7a124, 0x7a24c, 0x7a324 };
static uint32_t saved[12];
static uint32_t page[ROWS][3];
static unsigned int next_row;
static int phase;
static volatile uint32_t *slots;   /* [0,1] srm grant, [2,3] srm release, [4,5] encoder done */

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
static int wait_slot(volatile uint32_t *s, uint32_t ms)
{
    uint32_t t = get_ms_clock();
    while (*s == EMPTY) { if ((uint32_t)get_ms_clock() - t > ms) return 0; msleep(1); }
    return 1;
}
static uint32_t free_nodes(void)
{
    uint32_t ctx = W(0x5160), rec = W(ctx + 0x78), head = rec + 8, n = 0;
    for (uint32_t node = W(head + 4); node != head && n < 64; node = W(node + 4)) n++;
    return n;
}
/* wait until ch8 reaches the last row of the frame in base (busy near the end); returns offset */
static uint32_t wait_frame(uint32_t base)
{
    uint32_t ts = get_us_clock(), last = 0, lm = ts, off = 0;
    for (;;)
    {
        uint32_t live = W(0xd0026408) & 0x3fffffff, now = get_us_clock();
        if (live != last) { last = live; lm = now; }
        off = live - base;
        if (off >= FRAME - 3192 && off <= FRAME) return off;
        if (now - lm > 60000 || now - ts > 200000) return 0x80000000 | off;
        if (off < FRAME - 0x40000) msleep(1);
    }
}
static void arm(uint32_t sb, uint32_t base)
{
    W(0xd0026400) = 0; W(0xd0026408) = base; W(0xd0026400) = 1;
    W(0xd0037240) = 1; W(sb + 0x37240) = 1;
}
static int save(const char *name, uint32_t addr, uint32_t size)
{
    FILE *f = FIO_CreateFile(name);
    if (!f) return 0;
    int n = FIO_WriteFile(f, (void *)addr, size);
    FIO_CloseFile(f);
    return n == (int)size;
}
static void capture(void)
{
    memset(page, 0, sizeof(page));
    uint32_t sb = W(0x41ac14b8) | 0x40000000;
    volatile uint32_t *sel = (volatile uint32_t *)(0x406a6fa0 + 0x328);
    if (phase == 0)
    {
        if (!(lv && video_mode_resolution == 0 && RECORDING_STATE == 0 && *sel == 0xffffffff &&
              shamem_read(0xd003724c) == 0x120) || !make_stubs())
            { page[0][0] = 0xe1; return; }
        for (int i = 0; i < 12; i++) saved[i] = W(sb + regs[i]);
#ifdef FIX79
        saved[7] = 0; saved[8] = 0x400;          /* D00079F0 / D00079F8: stable normal values */
#endif
        *sel = 7; phase = 1; page[0][0] = 1;
        return;
    }
    if (phase != 1 || shamem_read(0xd003724c) != 0x20 || shamem_read(0xd0026410) != 0x03050c78 ||
        W(0xa050 + 4) != 0 || free_nodes() < 3)
        { page[0][0] = 0xe2; if (*sel == 7) *sel = 0xffffffff; return; }
    /* SRM block for encoder structs + output */
    void (*request)(void (*)(void), volatile uint32_t *) = (void *)0xfe485e13;
    void (*release)(uint32_t, void (*)(void), volatile uint32_t *) = (void *)0xfe488703;
    slots[0] = slots[1] = EMPTY;
    request(stub_srm(), &slots[0]);
    if (!wait_slot(&slots[0], 1500) || slots[1] != 0x03458000)
        { page[0][0] = 0xe3; if (*sel == 7) *sel = 0xffffffff; return; }
    uint32_t B = (slots[0] + 0xfff) & ~0xfffu;           /* uncached */
    page[1][1] = B;
    volatile uint32_t *param = (void *)B, *rsc = (void *)(B + 0x100), *args = (void *)(B + 0x200);
    volatile uint32_t *list = (void *)(B + 0xc00);
    uint32_t out = B + 0x10000, thumb = B + 0x01100000;
    memset((void *)B, 0, 0x10000);
    void (*set)(volatile uint32_t *, void (*)(void)) = (void *)0xfe55e61f;
    void (*start)(void) = (void *)0xfe55e641;
    void (*stop)(void) = (void *)0xfe55e65b;
    volatile uint32_t *unpack_shadow = (volatile uint32_t *)(sb + 0x371fc);

    W(0xd0026400) = 0;
    uint32_t packedv[12];
    for (int i = 0; i < 12; i++) packedv[i] = W(sb + regs[i]);          /* Canon's packed-mode values */
    for (int i = 0; i < 12; i++) { W(0xd0000000 + regs[i]) = saved[i]; W(sb + regs[i]) = saved[i]; }
    /* single frame: capture into Canon buffer A, stop capture, then encode it alone */
    memset((void *)out, 0, 0x01000000);
    const uint32_t base = 0x06201988;
    uint32_t t0 = get_ms_clock(), enc = 0, cap = 0, minsz = 0, maxsz = 0, sumkb = 0, maxenc = 0;
    uint32_t capsum = 0, lastsize = 0, lastbuf = 0, err = 0;
    arm(sb, base);
    uint32_t off = wait_frame(base);
    W(0xd0026400) = 0;                                  /* no further capture */
#ifdef PACKEDBACK
    /* encoder test: give Canon's packed-mode enable values back before encoding */
    for (int i = 0; i < 12; i++) { W(0xd0000000 + regs[i]) = packedv[i]; W(sb + regs[i]) = packedv[i]; }
    for (int i = 0; i < 12; i++) page[20 + i / 3][i % 3] = packedv[i];
#endif
    page[4][0] = off;
    if (off & 0x80000000) err = 0x10;
    else
    {
        cap = 1;
        memset((void *)param, 0, 0x300);
        param[0] = 1824; param[1] = param[2] = (1824 - 16) / 2; param[3] = 1; param[5] = 774 - 4;
        param[10] = (1824 - 16) / 2; param[11] = 774 - 4; param[12] = 1;
        param[13] = B + 0x300; param[14] = (uint32_t)list; param[15] = base; param[16] = thumb;
        list[0] = out; list[1] = 0x01000000;
        rsc[5] = 0xfedf6948; rsc[6] = 4; rsc[7] = 42; rsc[8] = 21; rsc[9] = 12;
        args[0] = (uint32_t)param; args[1] = (uint32_t)rsc; args[2] = B + 0x400; args[3] = B + 0x800; args[5] = 0;
        *unpack_shadow = 0;
        slots[4] = slots[5] = EMPTY;
#ifdef FIX1224
        page[15][0] = W(sb + 0x1224);                   /* value just before encoding */
        W(0xd0001224) = saved[1]; W(sb + 0x1224) = saved[1];
#endif
#ifdef PACK120
        W(0xd003724c) = 0x120; W(sb + 0x3724c) = 0x120;   /* pack 2 back to 16-bit mode during the encode */
#endif
        uint32_t te = get_us_clock();
        set(args, stub_done());
        int ready = 0;
        for (int i = 0; i < 1000 && !ready; i++) { if (*unpack_shadow == 0x20) ready = 1; else msleep(1); }
        if (!ready) { stop(); err = 0x20; }
        else
        {
#ifdef FIX1224
            page[15][1] = W(sb + 0x1224);               /* after Set */
            W(0xd0001224) = saved[1]; W(sb + 0x1224) = saved[1];
#endif
            start();
#ifdef HOLD12
            /* keep the 12 normal-mode words in place while the encoder runs; count Canon's reverts */
            uint32_t rev[12] = {0};
            int done = 0;
            uint32_t th = get_ms_clock();
            while ((uint32_t)get_ms_clock() - th < 1500)
            {
                if (slots[4] != EMPTY) { done = 1; break; }
                for (int i = 0; i < 12; i++)
                    if (W(sb + regs[i]) != saved[i]) { rev[i]++; W(0xd0000000 + regs[i]) = saved[i]; W(sb + regs[i]) = saved[i]; }
            }
            for (int i = 0; i < 12; i++) page[16 + i / 3][i % 3] = rev[i];
#else
            int done = wait_slot(&slots[4], 1500);
#endif
            stop();
            maxenc = get_us_clock() - te;
            if (!done) err = 0x40;
            else enc = 1;
        }
#ifdef PACK120
        W(0xd003724c) = 0x20; W(sb + 0x3724c) = 0x20;
#endif
        /* data end: last nonzero word in the 16 MB output */
        uint32_t e = 0;
        for (uint32_t o = 0x01000000; o > 0; o -= 0x1000)
            if (W(out + o - 4) || W(out + o - 0x800)) { e = o; break; }
        while (e && !W(out + e - 4)) e -= 4;
        lastsize = e; lastbuf = base | 0x40000000;
        page[4][1] = maxenc; page[4][2] = e;
        page[5][0] = W(out); page[5][1] = W(out + 4); page[5][2] = e >= 4 ? W(out + e - 4) : 0;
        for (int i = 0; i < 12; i++) page[6 + i / 3][i % 3] = W(out + 0x2c + 4 * i);   /* SOF3 area */
        minsz = maxsz = e;
        for (int i = 0; i < 12; i++) page[10 + i / 3][i % 3] = saved[i];   /* words used */
        page[14][0] = W(sb + 0x79f0); page[14][1] = W(sb + 0x79f8); page[14][2] = W(sb + 0x1224);
    }
    W(0xd0026400) = 0;
    page[0][0] = 2 | err; page[0][1] = cap; page[0][2] = enc;
    page[1][0] = get_ms_clock() - t0; page[1][2] = lastsize;
    page[2][0] = minsz; page[2][1] = maxsz; page[2][2] = sumkb;
    page[3][0] = maxenc; page[3][1] = cap ? capsum / cap : 0;
    if (*sel == 7) *sel = 0xffffffff;
    /* save the last raw frame + its compressed output (output of the LAST encode) */
    if (cap && lastsize && lastsize < 0x01000000)
        page[3][2] = save("B:/DCIM/100EOS5D/PK14E_R.MLV", lastbuf, FRAME) |
                     save("B:/DCIM/100EOS5D/PK14E_J.MLV", out, lastsize) << 1;
    slots[2] = slots[3] = EMPTY;
    release(slots[0], stub_srm(), &slots[2]);
    wait_slot(&slots[2], 1500);
    phase = 2;
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row) capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
