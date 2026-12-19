/* 5D4.133 pk14lj5 (v5: while an encode runs, keep the encoder's START enable bits set: D0082408/0C bits
 * 21+22 and D0082410/14 bit 17 (Canon enable ids 19, 20, 43). pk14lj4 stalls had them cleared while JpCore
 * (D0012000) and the output channel ch21 (D0058600) were still running. Per frame row col 1 bits 16..23 =
 * number of re-sets (saturating). Still dumps state on a stall and continues (max 2).)
 * pk14lj4 (v4: on an unfinished encode, dump shadow/Omar state words before Stop into rows
 * 27.., then CONTINUE with the next frame (at most 2 stalls) to see whether the encoder recovers.
 * v3: 12 frames encoded (1.39 MB each), 13th stalled.)
 * pk14lj3 (v3: 3 MB output slots, ring of 8; v2's 1.5 MB slots overflowed (output wrapped to the
 * slot start, header overwritten) and the 4th encode stalled. Size also from Omar state 0x01AC2DD0+0x30.)
 * pk14lj2 (v2: SERIAL per frame: capture f, stop ch8, encode f; encoder polled busy (no tick
 * latency). v1 pipelined: 2 frames encoded, the 3rd encode never completed).
 * pk14lj: packed-14 1080p LV capture (pk14run method) + Canon CR2 lossless encode of every frame
 * (jobdef settings: Canon default DEGEEN/TWAIN), pipelined: while ch8 captures frame f into Canon buffer
 * f&1, the encoder compresses frame f-1 from the other buffer. RAM / engine registers + one SRM first-job
 * block; writes 3 SD card files: B:/DCIM/100EOS5D/LJ5_R.MLV (last raw frame), LJ5_L.MLV (its compressed
 * output), LJ5_0.MLV (first compressed frame).
 * Call 1 (normal 16-bit LV, --reload-probe): save the 12 enable words, set packed selector. Press MENU twice
 *   (LV restart into packed mode).
 * Call 2 (--probe-words only): run NF frames; restore selector; release SRM block.
 * Rows: 0 {phase|err, frames captured full, frames encoded ok}, 1 {total ms, SRM block, files},
 *       2.. per frame f {capture end offset, flags<<24 | encode us (Set..done), compressed size}
 *       (flags 1 ready, 2 done, 4 nonflat). */
#include "dryos.h"
#include "propvalues.h"
#include "fio-ml.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
extern void dcache_clean(uint32_t addr, uint32_t size);
extern void icache_invalidate(uint32_t addr, uint32_t size);
#define ROW_TAG 0x4c4e0000
#define NF 25
#define ROWS (2 + NF + 32)
#define W(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define FRAME (3192u * 774u)
#define EMPTY 0xffffffff
#define SLOT 0x00300000u
#define NSLOT 8
#define OUT0 0x00100000u
static const uint32_t regs[12] = { 0x1178, 0x1224, 0x124c, 0x1274, 0x12c4, 0x13c4, 0x1524,
                                   0x79f0, 0x79f8, 0x7a124, 0x7a24c, 0x7a324 };
static uint32_t saved[12];
static uint32_t page[ROWS][3];
static unsigned int next_row;
static int phase;
static volatile uint32_t *slots;   /* [0,1] srm grant, [2,3] srm release, [4,5] encoder done */
static uint32_t sb;
static unsigned diag_row;
static uint32_t fixes;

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
static int save(const char *name, uint32_t addr, uint32_t size)
{
    FILE *f = FIO_CreateFile(name);
    if (!f) return 0;
    int n = FIO_WriteFile(f, (void *)addr, size);
    FIO_CloseFile(f);
    return n == (int)size;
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
/* one encode of a packed-14 frame at input into out; returns flags, *us = Set..done */
static uint32_t encode(uint32_t B, uint32_t input, uint32_t out, uint32_t *us)
{
    volatile uint32_t *param = (void *)B, *rsc = (void *)(B + 0x100), *args = (void *)(B + 0x200);
    volatile uint32_t *list = (void *)(B + 0xc00);
    volatile uint32_t *degeen = (void *)(B + 0x400), *twain = (void *)(B + 0x800);
    memset((void *)B, 0, 0x1000);
    param[0] = 1824; param[1] = param[2] = (1824 - 16) / 2; param[3] = 1; param[5] = 774 - 4;
    param[10] = (1824 - 16) / 2; param[11] = 774 - 4; param[12] = 1;
    param[13] = B + 0x300; param[14] = (uint32_t)list; param[15] = input; param[16] = B + 0x03300000;
    list[0] = out; list[1] = SLOT;
    rsc[5] = 0xfedf6948; rsc[6] = 4; rsc[7] = 42; rsc[8] = 21; rsc[9] = 12;
    for (int i = 4; i < 8; i++) degeen[i] = 0x200;               /* FE563F5C defaults */
    for (int i = 20; i < 24; i++) degeen[i] = 0x3fff;
    for (int i = 0; i < 4; i++) twain[i] = 0x400;                /* FE563F98 defaults */
    twain[8] = twain[9] = twain[10] = twain[11] = twain[13] = 0x80; twain[14] = 0x3fff;
    args[0] = (uint32_t)param; args[1] = (uint32_t)rsc; args[2] = (uint32_t)degeen; args[3] = (uint32_t)twain; args[5] = 0;
    void (*set)(volatile uint32_t *, void (*)(void)) = (void *)0xfe55e61f;
    void (*start)(void) = (void *)0xfe55e641;
    void (*stop)(void) = (void *)0xfe55e65b;
    volatile uint32_t *unpack_shadow = (volatile uint32_t *)(sb + 0x371fc);
    *unpack_shadow = 0;
    slots[4] = slots[5] = EMPTY;
    uint32_t flags = 0, t0 = get_us_clock();
    fixes = 0;
    set(args, stub_done());
    uint32_t tm = get_ms_clock();
    while (*unpack_shadow != 0x20 && (uint32_t)get_ms_clock() - tm < 300) ;
    if (*unpack_shadow == 0x20)
    {
        flags |= 1;
        start();
        tm = get_ms_clock();
        while (slots[4] == EMPTY && (uint32_t)get_ms_clock() - tm < 60)
        {
            if (W(sb + 0x12000) != 1) continue;            /* JpCore not running (yet / any more) */
            uint32_t v = W(sb + 0x82408);
            if ((v & 0x00600000) != 0x00600000)
            {
                v |= 0x00600000; W(0xd0082408) = v; W(sb + 0x82408) = v;
                v = W(sb + 0x8240c) | 0x00600000; W(0xd008240c) = v; W(sb + 0x8240c) = v;
                if (fixes < 255) fixes++;
            }
            v = W(sb + 0x82410);
            if (!(v & 0x00020000))
            {
                v |= 0x00020000; W(0xd0082410) = v; W(sb + 0x82410) = v;
                v = W(sb + 0x82414) | 0x00020000; W(0xd0082414) = v; W(sb + 0x82414) = v;
                if (fixes < 255) fixes++;
            }
        }
        while (slots[4] == EMPTY && (uint32_t)get_ms_clock() - tm < 500) msleep(1);
        if (slots[4] != EMPTY) flags |= 2;
    }
    *us = get_us_clock() - t0;
    if (!(flags & 2) && diag_row + 16 <= ROWS)
    {
        static const uint32_t dw[] = { 0x58d00, 0x58d08, 0x58d10, 0x58600, 0x58608, 0x30100, 0x30108,
                                       0x12000, 0x13248, 0x13260, 0x371f0, 0x371fc, 0x37b18, 0x370d0, 0x370e0,
                                       0x5000, 0x501c, 0x50f0, 0x5220, 0x26400, 0x26408, 0x3724c, 0x82408, 0x82410 };
        uint32_t *p = &page[diag_row][0];
        for (unsigned i = 0; i < 24; i++) p[i] = W(sb + dw[i]);
        for (unsigned i = 0; i < 0x50 / 4; i++) p[24 + i] = W(0x41ac2dd0 + 4 * i);
        uint32_t rec = W(0x41ac0f1c + 8);
        p[44] = rec; p[45] = slots[4]; p[46] = slots[5]; p[47] = W(0xa050 + 4);
        diag_row += 16;
    }
    stop();
    return flags;
}
static void arm(uint32_t base)
{
    W(0xd0026400) = 0; W(0xd0026408) = base; W(0xd0026400) = 1;
    W(0xd0037240) = 1; W(sb + 0x37240) = 1;      /* PepperPack 2 per-frame restart */
}
/* wait for ch8 to reach the last row of the frame in base; returns end offset (bit 31 = stall) */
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
static void capture(void)
{
    memset(page, 0, sizeof(page));
    sb = W(0x41ac14b8) | 0x40000000;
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
    void (*request)(void (*)(void), volatile uint32_t *) = (void *)0xfe485e13;
    void (*release)(uint32_t, void (*)(void), volatile uint32_t *) = (void *)0xfe488703;
    slots[0] = slots[1] = EMPTY;
    request(stub_srm(), &slots[0]);
    uint32_t ms = get_ms_clock();
    while (slots[0] == EMPTY && (uint32_t)get_ms_clock() - ms < 1500) msleep(1);
    if (slots[0] == EMPTY || slots[1] != 0x03458000)
    {
        page[0][0] = 0xe3; if (*sel == 7) *sel = 0xffffffff;
        /* granted, but not the expected block: give it back to Canon */
        if (slots[0] != EMPTY)
        {
            slots[2] = slots[3] = EMPTY;
            release(slots[0], stub_srm(), &slots[2]);
            ms = get_ms_clock();
            while (slots[2] == EMPTY && (uint32_t)get_ms_clock() - ms < 1500) msleep(1);
        }
        return;
    }
    uint32_t B = (slots[0] + 0xfff) & ~0xfffu;          /* uncached */
    page[1][1] = B;
    memset((void *)(B + OUT0), 0, NSLOT * SLOT);
    W(0xd0026400) = 0;
    for (int i = 0; i < 12; i++) { W(0xd0000000 + regs[i]) = saved[i]; W(sb + regs[i]) = saved[i]; }
    const uint32_t bufs[2] = { 0x06201988, 0x3866f648 };
    uint32_t t0 = get_ms_clock(), full = 0, encoded = 0, f, last_enc = 0xffffffff, stalls = 0;
    diag_row = 2 + NF;
    for (f = 0; f < NF; f++)
    {
        arm(bufs[f & 1]);
        uint32_t off = wait_frame(bufs[f & 1]);
        W(0xd0026400) = 0;                              /* capture stopped before the encode */
        page[2 + f][0] = off;
        if (off & 0x80000000) continue;
        full++;
        uint32_t us = 0, out = B + OUT0 + (f % NSLOT) * SLOT;
        uint32_t fl = encode(B, bufs[f & 1], out, &us);
        uint32_t e = f < NSLOT ? data_end(out, SLOT) : 0;
        uint32_t osz = W(0x41ac2dd0 + 0x30);
        if (distinct(out) > 16) fl |= 4;
        if ((fl & 6) == 6) { encoded++; last_enc = f; }
        page[2 + f][1] = fl << 24 | fixes << 16 | ((us >> 4) & 0xffff);
        page[2 + f][2] = f < NSLOT ? e : osz;
        if (!(fl & 2) && ++stalls >= 2) { f++; break; }
    }
    W(0xd0026400) = 0;
    uint32_t total = get_ms_clock() - t0;
    if (*sel == 7) *sel = 0xffffffff;
    uint32_t files = 0;
    if (last_enc != 0xffffffff && last_enc == NF - 1)
    {
        files |= save("B:/DCIM/100EOS5D/LJ5_R.MLV", bufs[last_enc & 1] | 0x40000000, FRAME);
        files |= save("B:/DCIM/100EOS5D/LJ5_L.MLV", B + OUT0 + (last_enc % NSLOT) * SLOT, page[2 + last_enc][2] < SLOT ? page[2 + last_enc][2] : SLOT) << 1;
    }
    if (page[2][2] && ((page[2][1] >> 24) & 4))
        files |= save("B:/DCIM/100EOS5D/LJ5_0.MLV", B + OUT0, page[2][2]) << 2;
    slots[2] = slots[3] = EMPTY;
    release(slots[0], stub_srm(), &slots[2]);
    ms = get_ms_clock();
    while (slots[2] == EMPTY && (uint32_t)get_ms_clock() - ms < 1500) msleep(1);
    page[0][0] = 2; page[0][1] = full; page[0][2] = encoded;
    page[1][0] = total; page[1][2] = files;
    phase = 2;
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row) capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
