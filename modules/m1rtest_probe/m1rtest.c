/* 5D4.133: ONE-FRAME lossless compression test with Canon's CR2 encoder (Mem1ToRaw on Omar).
 * RAM / engine-register only; restart reverts everything. Requires operator approval.
 *
 * In 1080p25 movie LV (not recording):
 *  1. take one SRM first-job block (52 MB, guards as the hold probe) as scratch + output;
 *  2. build Canon's L-RAW Param/Rsc for 1824x774 (FE4ECB4C values), input = current EDMAC 8 buffer;
 *  3. main-CPU SHT_SSDEVELOP_PATH_SetMem1ToRaw FE55E61E(args, cbr) -> wait until Omar's unpack
 *     shadow shows 0x20 (setup done);
 *  4. if PATCH16: unpack D00371FC = 0x120 (hypothesis: 14-bit values in 16-bit words) and reader
 *     ch42 geometry for 3648-byte rows (14-bit values computed by the Omar replay, scaled);
 *  5. StartMem1ToRaw FE55E640, wait for completion (<= 1.5 s), StopMem1ToRaw FE55E65A;
 *  6. report completion words, timing, first output words; release the SRM block.
 * Callbacks are tiny leaked heap stubs so a late callback after unload cannot run freed code. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
extern void dcache_clean(uint32_t addr, uint32_t size);
extern void icache_invalidate(uint32_t addr, uint32_t size);

#ifndef PATCH16
#define PATCH16 1
#endif
#define ROW_TAG 0x4d540000
#define ROWS 24
#define WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define EMPTY 0xffffffff
#define SRM_CONTEXT 0x00005160
#define REQUEST_FIRST_JOB 0xfe485e13
#define RELEASE_FIRST_JOB 0xfe488703
#define SET_M1R 0xfe55e61f
#define START_M1R 0xfe55e641
#define STOP_M1R 0xfe55e65b
#define DEV_STATE 0x0000a050

static uint32_t page[ROWS][3];
static unsigned int next_row;
static volatile uint32_t *slots;   /* [0,1] grant, [2,3] release, [4,5] completion, code from [8] */

/* PATCH16 == 4: let Omar's own setup program 16-bit reader rows. Omar runs this code from its RAM
 * copy (ROM file + 0x0124598C); in FEA138B6 the five "x*7" steps (rsb r0,r0,r0,lsl #3 = C0EB C000)
 * become "x*8" (lsl.w r0,r0,#3 = 4FEA C000). QEMU (check_mem1toraw.c) shows ch42 then gets
 * 0x710 / 0x730 / 0xFFD531C0 / 770 rows, programmed in Canon's reset-geometry-flags-address order. */
#define OMAR_RAM(rom) ((rom) - 0xfe000000u + 0x0124598cu)
static const uint32_t row_sites[5] = {0xfea138c2, 0xfea138d0, 0xfea138f0, 0xfea13902, 0xfea1391a};
static int patch_rows(int on)
{
    for (int i = 0; i < 5; i++)
    {
        volatile uint16_t *p = (volatile uint16_t *)(OMAR_RAM(row_sites[i]) | 0x40000000);
        if (!((p[0] == 0xebc0 || p[0] == 0xea4f) && p[1] == 0x00c0))
            return 0;
    }
    for (int i = 0; i < 5; i++)
    {
        volatile uint16_t *p = (volatile uint16_t *)(OMAR_RAM(row_sites[i]) | 0x40000000);
        p[0] = on ? 0xea4f : 0xebc0;
    }
    return 1;
}

static int valid_ram(uint32_t a, uint32_t size)
{
    uint32_t p = a & 0x3fffffff;
    return (a & 0x80000003) == 0 && p >= 0x10000 && p <= 0x04000000 - size;
}
static int rom_ok(void)
{
    static const uint8_t srm[8] = {0x2d, 0xe9, 0xfc, 0x41, 0x06, 0x46, 0x0f, 0x46};
    static const uint8_t set[6] = {0x70, 0xb5, 0x8f, 0xa2, 0x05, 0x46};
    static const uint8_t start[6] = {0x03, 0x21, 0xa5, 0x20, 0x8e, 0xa2};
    static const uint8_t stop[6] = {0x03, 0x21, 0xa5, 0x20, 0x91, 0xa2};
    return !memcmp((const void *)(REQUEST_FIRST_JOB - 1), srm, 8) &&
           !memcmp((const void *)(RELEASE_FIRST_JOB - 1), srm, 8) &&
           !memcmp((const void *)(SET_M1R - 1), set, 6) &&
           !memcmp((const void *)(START_M1R - 1), start, 6) &&
           !memcmp((const void *)(STOP_M1R - 1), stop, 6) &&
           WORD(0xfe48b3b4) == SRM_CONTEXT && WORD(0xfe55e770) == DEV_STATE;
}
static int make_stubs(void)
{
    if (slots)
        return 1;
    uint16_t *mem = malloc(64);   /* intentionally never freed */
    if (!mem)
        return 0;
    slots = (volatile uint32_t *)mem;
    for (unsigned i = 0; i < 8; ++i)
        slots[i] = EMPTY;
    uint16_t *c = (uint16_t *)&slots[8];
    /* stub A (SRM): strd r1, r2, [r0]; bx lr */
    c[0] = 0xe9c0; c[1] = 0x1200; c[2] = 0x4770; c[3] = 0xbf00;
    /* stub B (completion cb(r0, r1)): ldr r2, [pc, #4]; strd r0, r1, [r2]; bx lr; nop; .word &slots[4] */
    c[4] = 0x4a01; c[5] = 0xe9c2; c[6] = 0x0100; c[7] = 0x4770;
    *(volatile uint32_t *)&c[8] = (uint32_t)&slots[4];
    dcache_clean((uint32_t)mem, 64);
    icache_invalidate((uint32_t)mem, 64);
    return 1;
}
static void (*stub_srm(void))(void) { return (void (*)(void))((uint32_t)&slots[8] | 1); }
static void (*stub_done(void))(void) { return (void (*)(void))((uint32_t)&slots[10] | 1); }
static int wait_for(volatile uint32_t *slot, uint32_t ms_max, uint32_t *elapsed)
{
    uint32_t start = get_ms_clock();
    while (*slot == EMPTY) {
        if ((uint32_t)get_ms_clock() - start > ms_max)
            return 0;
        msleep(2);
    }
    *elapsed = (uint32_t)get_ms_clock() - start;
    return 1;
}
static unsigned free_nodes(uint32_t ctx)
{
    uint32_t recdata = WORD(ctx + 0x78), head = recdata + 8, n = 0;
    if (!valid_ram(recdata, 16))
        return 0xff;
    for (uint32_t node = WORD(head + 4); node != head; node = WORD(node + 4))
        if (!valid_ram(node, 0x1c) || ++n > 64)
            return 0xff;
    return n;
}

static void capture(void)
{
    memset(page, 0, sizeof(page));
    page[0][0] = 0x4d315254;
    page[0][1] = video_mode_resolution | video_mode_fps << 8 | lv << 16 | RECORDING_STATE << 24;
    if (!(lv && is_movie_mode() && video_mode_resolution == 0 && video_mode_fps == 25 && RECORDING_STATE == 0))
        { page[0][2] = 1; return; }
    if (!rom_ok() || !make_stubs())
        { page[0][2] = 2; return; }
    if (WORD(DEV_STATE + 4) != 0)
        { page[0][2] = 3; return; }             /* someone else's job callback is registered */
    uint32_t ctx = WORD(SRM_CONTEXT), shadow_base = WORD(0x01ac14b8);
    unsigned f = free_nodes(ctx);
    page[0][2] = 0x100 | f;
    if (f < 3 || f == 0xff || WORD(ctx + 0x264) || shadow_base < 0x4000 || shadow_base > 0x1fff0000)
        return;
    void (*request)(void (*)(void), volatile uint32_t *) = (void *)REQUEST_FIRST_JOB;
    void (*release)(uint32_t, void (*)(void), volatile uint32_t *) = (void *)RELEASE_FIRST_JOB;
    uint32_t ms;
    slots[0] = slots[1] = EMPTY;
    request(stub_srm(), &slots[0]);
    if (!wait_for(&slots[0], 1500, &ms) || slots[1] != 0x03458000)
    {
        page[0][2] |= 0x200;
        if (slots[0] != EMPTY)   /* granted, but not the expected block: give it back */
        {
            slots[2] = slots[3] = EMPTY;
            release(slots[0], stub_srm(), &slots[2]);
            wait_for(&slots[2], 1500, &ms);
        }
        return;
    }
    uint32_t B = (slots[0] + 0xfff) & ~0xfffu;          /* uncached alias, 4 KiB aligned */
    page[1][0] = slots[0];

    volatile uint32_t *param = (void *)B, *rsc = (void *)(B + 0x100), *args = (void *)(B + 0x200);
    volatile uint32_t *list = (void *)(B + 0xc00);
    uint32_t huff = B + 0x300, degeen = B + 0x400, twain = B + 0x800, out = B + 0x10000;
    memset((void *)B, 0, 0x10000);
    memset((void *)out, 0, 0x01000000);   /* whole output area, so the data end is measurable */
    memset((void *)(B + 0x01100000), 0, 0x1000);
    uint32_t input = shamem_read(0xd0026408);
    page[1][1] = input;
#ifndef SLICES5
#define SLICES5 0
#endif
    param[0] = 1824;                     /* Hsize */
    if (SLICES5)
    {   /* Canon's 5-slice branch (FE4ECC64..): Xa = Xb = (W-176)/5+24 = 353, Xn = 4, Yb = H-62 */
        param[1] = param[2] = (1824 - 176) / 5 + 24;
        param[3] = 4;
        param[5] = 774 - 62;
        param[9] = 3;
        param[10] = (1824 - 176) / 8;
        param[11] = 774 - 68;
    }
    else
    {
        param[1] = param[2] = (1824 - 16) / 2;  /* Xa, Xb = 904 */
        param[3] = 1;                        /* Xn */
        param[5] = 774 - 4;                  /* Yb */
        param[10] = (1824 - 16) / 2;         /* PreWinCutWidth */
        param[11] = 774 - 4;                 /* PreWinCutHeight */
    }
    param[12] = 1;                       /* PackMemNum */
    param[13] = huff;
    param[14] = (uint32_t)list;
    param[15] = input;                   /* RdBayAddress */
    param[16] = B + 0x01100000;          /* WrThumbAddress: 16 MB scratch after the output */
    list[0] = out; list[1] = 0x01000000; /* 16 MB output */
    rsc[5] = 0xfedf6948;                 /* SharememTbl (Canon: FE50627A) */
    rsc[6] = 4;                          /* SharememNum */
    /* Channels as Canon's own CR2 job used them (Omar state after a photo: 42 / 21 / 12).
     * v1/v2 passed WrThumbCh 0 and WrThumbAddress 0: the job then waited on channel 0 (QEMU shows
     * completion CBRs registered for RdBay, WrRaw and WrThumb), never completed, and may have
     * caused the freeze. */
    rsc[7] = 42; rsc[8] = 21; rsc[9] = 12;   /* RdBayCh, WrRawCh, WrThumbCh */
    args[0] = (uint32_t)param; args[1] = (uint32_t)rsc;
    args[2] = degeen; args[3] = twain; args[5] = 0;

    volatile uint32_t *unpack_shadow = (volatile uint32_t *)(shadow_base + 0x371fc);
    *unpack_shadow = 0;
    slots[4] = slots[5] = EMPTY;
    void (*set)(volatile uint32_t *, void (*)(void)) = (void *)SET_M1R;
    void (*start)(void) = (void *)START_M1R;
    void (*stop)(void) = (void *)STOP_M1R;
    int code_patched = 0;
    if (PATCH16 == 4)
    {
        code_patched = patch_rows(1);
        if (!code_patched)
            { page[10][2] = 0xbad; slots[2] = slots[3] = EMPTY; release(slots[0], stub_srm(), &slots[2]); wait_for(&slots[2], 1500, &ms); return; }
    }
    uint32_t t0 = get_ms_clock();
    set(args, stub_done());
    int ready = 0;
    /* Omar may take > 1 s right after boot (b, 2026-11-29: Set landed late); wait up to 4 s. */
    for (int i = 0; i < 2000 && !ready; i++) { if (*unpack_shadow == 0x20) ready = 1; else msleep(2); }
    page[2][0] = ready | (uint32_t)(get_ms_clock() - t0) << 8;
    page[2][1] = *unpack_shadow;
    page[2][2] = WORD(0xd0058d10);
    /* PATCH16: 1 = unpack 0x120 + 16-bit reader rows, 2 = unpack 0x120 only, 3 = reader rows only */
    if (ready && (PATCH16 == 1 || PATCH16 == 2 || PATCH16 == 4))
    {
#ifndef UNPACK16
#define UNPACK16 0x120
#endif
        WORD(0xd00371fc) = UNPACK16; *unpack_shadow = UNPACK16;
    }
    if (ready && (PATCH16 == 1 || PATCH16 == 3))
    {
        WORD(0xd0058d10) = 0x03010710;   /* 770 rows x 1808 B (904 px x 16 bit) */
        WORD(0xd0058d14) = 0x00000710;
        WORD(0xd0058d18) = 0x00000730;   /* skip to next 3648-B row */
        WORD(0xd0058d1c) = 0xffd531c0;   /* -(769 * 3648): back to top for next slice */
        WORD(0xd0058d20) = 0x00000730;
    }
    page[3][0] = WORD(0xd0058d10);
    page[3][1] = WORD(0xd0058d18);
    page[3][2] = *unpack_shadow;
    uint32_t done_ms = 0;
    int done = 0;
    if (ready)
    {
        start();
        done = wait_for(&slots[4], 5000, &done_ms);
        stop();
        msleep(20);
    }
    else
    {
        stop();                       /* unregister + reset an unstarted job, leaves Omar clean */
        msleep(50);
    }
    if (code_patched)
        page[10][2] = patch_rows(0) ? 0x600d : 0xbad2;   /* restore Omar code */
    page[4][0] = done | ready << 1;
    page[4][1] = done_ms;
    page[4][2] = (uint32_t)(get_ms_clock() - t0);
    page[5][0] = slots[4];
    page[5][1] = slots[5];
    page[5][2] = WORD(DEV_STATE + 4);
    /* first 36 output words (JPEG markers: SOI, DHT, SOF3 with height/width) */
    for (int i = 0; i < 36; i++)
        page[12 + i / 3][i % 3] = WORD(out + 4 * i);
    /* data end: last nonzero word in the 16 MB area (4-byte resolution, from the top down) */
    uint32_t end = 0;
    for (uint32_t o = 0x01000000; o > 0; o -= 0x1000)
        if (WORD(out + o - 4) || WORD(out + o - 0x800)) { end = o; break; }
    while (end && !WORD(out + end - 4)) end -= 4;
    page[6][0] = end;
    page[6][1] = end >= 8 ? WORD(out + end - 8) : 0;
    page[6][2] = end >= 4 ? WORD(out + end - 4) : 0;
    /* Omar encoder state and completion record (as read after Canon's own CR2) */
    page[7][0] = WORD(0x41ac2dd0 + 0x30);
    page[7][1] = WORD(0x41ac2dd0 + 0x44);
    page[7][2] = WORD(0x41ac2dd0 + 0x48);
    uint32_t rec = WORD(0x41ac0f1c + 8);
    page[8][0] = rec;
    if (valid_ram(rec, 12)) { page[8][1] = WORD(rec | 0x40000000); page[8][2] = WORD((rec + 4) | 0x40000000); }
    page[9][2] = WORD(0x41ac2dd0 + 0x40);
    /* thumbnail stage: first words and coarse end in its 16 MB scratch */
    page[11][0] = WORD(B + 0x01100000);
    uint32_t tend = 0;
    for (uint32_t o = 0; o < 0x01000000; o += 0x1000) if (WORD(B + 0x01100000 + o)) tend = o + 0x1000;
    page[11][1] = tend;
    slots[2] = slots[3] = EMPTY;
    release(slots[0], stub_srm(), &slots[2]);
    page[10][0] = wait_for(&slots[2], 1500, &ms);
    page[10][1] = PATCH16;
}

void rawprobe_run(uint32_t result[4])
{
    if (!next_row)
        capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS)
        next_row = 0;
}
