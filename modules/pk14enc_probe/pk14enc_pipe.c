/* 5D4.133: packed-14 1080p capture (ML-driven ch8, as pk14run) + Canon CR2 lossless encode of each
 * frame (Mem1ToRaw via FE55E61E/FE55E640/FE55E65A, settings as m1r-oneframe-v3 test a), 20 frames.
 * RAM / engine registers + one SRM first-job block; saves the last raw frame and its compressed
 * output to the SD card (B:/DCIM/100EOS5D/PK14E_R.MLV / PK14E_J.MLV). Requires operator approval.
 * Call 1 (normal LV, --reload-probe): save the 12 enable words, set packed selector. MENU.
 * Call 2 (--probe-words only): run; restore selector; release SRM block.
 * v2 (pipe): size = first word of the completion record (callback r1), as Canon's own CR2 job;
 * the frame being encoded is in the buffer ch8 is NOT writing (capture of f+1 runs meanwhile).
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
#define NFRAMES 25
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
#ifndef NOPACK
#define NOPACK 0
#endif
#ifndef SERIAL
#define SERIAL 0
#endif
static int first_arm = 1;
static void arm(uint32_t sb, uint32_t base)
{
    W(0xd0026400) = 0; W(0xd0026408) = base; W(0xd0026400) = 1;
    if (!NOPACK || first_arm) { W(0xd0037240) = 1; W(sb + 0x37240) = 1; }
    first_arm = 0;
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
    for (int i = 0; i < 12; i++) { W(0xd0000000 + regs[i]) = saved[i]; W(sb + regs[i]) = saved[i]; }
    const uint32_t bufs[2] = { 0x06201988, 0x3866f648 };
    uint32_t t0 = get_ms_clock(), enc = 0, cap = 0, minsz = 0xffffffff, maxsz = 0, sumkb = 0, maxenc = 0;
    uint32_t capsum = 0, lastsize = 0, lastbuf = 0, err = 0;
    arm(sb, bufs[0]);
    uint32_t tc = get_us_clock();
    for (unsigned f = 0; f < NFRAMES; f++)
    {
        uint32_t base = bufs[f & 1];
        uint32_t off = wait_frame(base);
        uint32_t now = get_us_clock(); capsum += now - tc; tc = now;
        if (off & 0x80000000) { err = 0x10; if (4 + f < ROWS) page[4 + f][0] = off; break; }
        if (SERIAL) W(0xd0026400) = 0;                   /* stop capture while encoding */
        else arm(sb, bufs[(f + 1) & 1]);                 /* next frame into the other buffer */
        cap++;
        /* encode frame f (Canon L-RAW settings, as m1r-oneframe-v3 test a) */
        memset((void *)param, 0, 0x300);
        param[0] = 1824; param[1] = param[2] = (1824 - 16) / 2; param[3] = 1; param[5] = 774 - 4;
        param[10] = (1824 - 16) / 2; param[11] = 774 - 4; param[12] = 1;
        param[13] = B + 0x300; param[14] = (uint32_t)list; param[15] = base; param[16] = thumb;
        list[0] = out; list[1] = 0x01000000;
        rsc[5] = 0xfedf6948; rsc[6] = 4; rsc[7] = 42; rsc[8] = 21; rsc[9] = 12;
        args[0] = (uint32_t)param; args[1] = (uint32_t)rsc; args[2] = B + 0x400; args[3] = B + 0x800; args[5] = 0;
        *unpack_shadow = 0;
        slots[4] = slots[5] = EMPTY;
        uint32_t te = get_us_clock();
        set(args, stub_done());
        int ready = 0;
        for (int i = 0; i < 100 && !ready; i++) { if (*unpack_shadow == 0x20) ready = 1; else msleep(1); }
        if (!ready) { stop(); err = 0x20; break; }
        start();
        int done = wait_slot(&slots[4], 500);
        stop();
        uint32_t eus = get_us_clock() - te;
        if (!done) { err = 0x40; break; }
        uint32_t rec = slots[5], size = (rec & 0x3fffffff) > 0x4000 && (rec & 0x3fffffff) < 0x20000000 ? W(rec | 0x40000000) : 0xdead;
        enc++;
        if (eus > maxenc) maxenc = eus;
        if (size < minsz) minsz = size;
        if (size > maxsz) maxsz = size;
        sumkb += size >> 10;
        lastsize = size; lastbuf = base;
        if (4 + f < ROWS) { page[4 + f][0] = off; page[4 + f][1] = eus; page[4 + f][2] = size; }
        if (SERIAL) { arm(sb, bufs[(f + 1) & 1]); tc = get_us_clock(); }
    }
    W(0xd0026400) = 0;
    page[0][0] = 2 | err; page[0][1] = cap; page[0][2] = enc;
    page[1][0] = get_ms_clock() - t0; page[1][2] = lastsize;
    page[2][0] = minsz; page[2][1] = maxsz; page[2][2] = sumkb;
    page[3][0] = maxenc; page[3][1] = cap ? capsum / cap : 0;
    if (*sel == 7) *sel = 0xffffffff;
    /* save the last raw frame + its compressed output (output of the LAST encode) */
    if (enc && lastsize && lastsize < 0x01000000)
        page[3][2] = save("B:/DCIM/100EOS5D/PK14E_R.MLV", lastbuf | 0x40000000, FRAME) |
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
