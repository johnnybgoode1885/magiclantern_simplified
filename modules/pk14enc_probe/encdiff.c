/* 5D4.133 encdiff: shadow diff mid-encode, normal LV (16-bit buffer, encoder reads real data) vs
 * packed LV (packed frame, encoder reads zeros). Call 1 normal: encode + snapshot + set packed selector.
 * MENU. Call 2: restore 12 words, capture, encode + diff (rows 4..103 {offset, normal, packed}),
 * restore selector. Engine registers + RAM + SRM block; no card writes. */
/* 5D4.133: packed-14 1080p capture (ML-driven ch8, as pk14run) + Canon CR2 lossless encode of each
 * frame (Mem1ToRaw via FE55E61E/FE55E640/FE55E65A, settings as m1r-oneframe-v3 test a), 20 frames.
 * RAM / engine registers + one SRM first-job block; saves the last raw frame and its compressed
 * output to the SD card (B:/DCIM/100EOS5D/PK14E_R.MLV / PK14E_J.MLV). Requires operator approval.
 * Call 1 (normal LV, --reload-probe): save the 12 enable words, set packed selector. MENU.
 * Call 2 (--probe-words only): run; restore selector; release SRM block.
 * (encdiff variant; see body) Rows: 0 {phase|err, frames captured, frames encoded}, 1 {total ms, SRM block, last output size},
 *       2 {min size, max size, sum KB}, 3 {max encode us, avg capture us, files written},
 *       4.. per frame {capture end offset, encode us, compressed size}. */
#include "dryos.h"
#include "propvalues.h"
#include "fio-ml.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
extern void dcache_clean(uint32_t addr, uint32_t size);
extern void icache_invalidate(uint32_t addr, uint32_t size);
#define ROW_TAG 0x45440000
#define ROWS 104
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

#define SPAN 0x80000
static uint32_t *snapA;
static uint32_t grant_block(void)
{
    void (*request)(void (*)(void), volatile uint32_t *) = (void *)0xfe485e13;
    slots[0] = slots[1] = EMPTY;
    request(stub_srm(), &slots[0]);
    if (!wait_slot(&slots[0], 1500) || slots[1] != 0x03458000) return 0;
    return (slots[0] + 0xfff) & ~0xfffu;
}
static void release_block(void)
{
    void (*release)(uint32_t, void (*)(void), volatile uint32_t *) = (void *)0xfe488703;
    slots[2] = slots[3] = EMPTY;
    release(slots[0], stub_srm(), &slots[2]);
    wait_slot(&slots[2], 1500);
}
/* one encoder job on Canon buffer A; snapshot the shadow 10 ms after Start into dst (if given) or
 * diff against snapA (rows 4..). Returns flags: 1 ready, 2 done, 4 nonflat output. */
static uint32_t encode_snap(uint32_t sb, uint32_t B, uint32_t *dst, uint32_t *ms_out)
{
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
    const volatile uint32_t *sh = (const volatile uint32_t *)sb;
    *unpack_shadow = 0;
    slots[4] = slots[5] = EMPTY;
    uint32_t flags = 0, t0 = get_ms_clock();
    set(args, stub_done());
    for (int i = 0; i < 1000 && *unpack_shadow != 0x20; i++) msleep(1);
    if (*unpack_shadow != 0x20) { stop(); return 0; }
    flags |= 1;
    start();
    msleep(10);
    unsigned n = 0, total = 0;
    for (unsigned i = 0; i < SPAN / 4; i++)
    {
        uint32_t v = sh[i];
        if (dst) dst[i] = v;
        else if (snapA && v != snapA[i])
        {
            if (n < 100) { page[4 + n][0] = i * 4; page[4 + n][1] = snapA[i]; page[4 + n][2] = v; n++; }
            total++;
        }
    }
    page[3][2] = total;
    if (wait_slot(&slots[4], 1500)) flags |= 2;
    stop();
    *ms_out = get_ms_clock() - t0;
    /* flat test: distinct bytes in 2 KiB after the headers */
    uint8_t seen[256] = {0}; unsigned d = 0;
    const volatile uint8_t *o = (const volatile uint8_t *)(out + 0x100);
    for (int i = 0; i < 2048; i++) if (!seen[o[i]]) { seen[o[i]] = 1; d++; }
    page[3][1] = d;
    if (d > 16) flags |= 4;
    return flags;
}
static void capture(void)
{
    memset(page, 0, sizeof(page));
    uint32_t sb = W(0x41ac14b8) | 0x40000000;
    volatile uint32_t *sel = (volatile uint32_t *)(0x406a6fa0 + 0x328);
    if (!make_stubs()) { page[0][0] = 0xe0; return; }
    if (phase == 0)
    {
        if (!(lv && video_mode_resolution == 0 && RECORDING_STATE == 0 && *sel == 0xffffffff &&
              shamem_read(0xd003724c) == 0x120 && W(0xa050 + 4) == 0))
            { page[0][0] = 0xe1; return; }
        snapA = malloc(SPAN);
        uint32_t B = snapA ? grant_block() : 0;
        if (!B) { page[0][0] = 0xe2; return; }
        uint32_t ms = 0;
        uint32_t f = encode_snap(sb, B, snapA, &ms);
        release_block();
        page[1][0] = f; page[1][1] = ms; page[1][2] = B;
        for (int i = 0; i < 12; i++) saved[i] = W(sb + regs[i]);
        if (f & 2) { *sel = 7; phase = 1; }
        page[0][0] = 1;
        return;
    }
    if (phase != 1 || shamem_read(0xd003724c) != 0x20 || shamem_read(0xd0026410) != 0x03050c78)
        { page[0][0] = 0xe3; if (*sel == 7) *sel = 0xffffffff; return; }
    uint32_t B = grant_block();
    if (!B) { page[0][0] = 0xe4; if (*sel == 7) *sel = 0xffffffff; return; }
    W(0xd0026400) = 0;
    for (int i = 0; i < 12; i++) { W(0xd0000000 + regs[i]) = saved[i]; W(sb + regs[i]) = saved[i]; }
    arm(sb, 0x06201988);
    uint32_t off = wait_frame(0x06201988);
    W(0xd0026400) = 0;
    page[2][0] = off;
    uint32_t ms = 0, f = 0;
    if (!(off & 0x80000000)) f = encode_snap(sb, B, 0, &ms);
    release_block();
    page[2][1] = f; page[2][2] = ms;
    if (*sel == 7) *sel = 0xffffffff;
    phase = 2; page[0][0] = 2;
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row) capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
