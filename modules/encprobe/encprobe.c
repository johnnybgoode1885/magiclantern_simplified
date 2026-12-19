/* 5D4 1.3.3: H.264 encoder input probe (rawprobe.mo, driven by
 * tools/5d4_raw_usb.py --reload-probe ... --probe-words N).
 *
 * Read-only by default. One 4-word row per request:
 *   row 0      'ENC0'  status, ctx, ctx[F08] resolution mode
 *   row 1      'ENC1'  ctx[F04] ctx[F0C] fps*100 ctx[F10] codec
 *   row 2      'ENC2'  ctx[F14] ctx[F18] ctx[F30]
 *   rows 3..11 'CV' i  CVram ptr, ColorFormat, width | height<<16  (i = 0..8, flag in bit 8)
 *   rows 12..20 'CP' i pImageYG, pImageCB, pImageRasterRed
 *   row 21     'SC' 0  codec slot 0: +0xA8 bit-depth code, +0xAC w|h<<16, +0xE8 chroma
 *   row 22     'SC' 1  codec slot 1, same
 *   row 23     'XT'    work_base, cpuif, word at work+0xE394 (expect ..14B0A0)
 *   row 24     'MVR'   movie-recorder config scan: hits (base = q - 0x2178), q fields
 *   row 25     optional: frame save (ENCPROBE_SAVE), record-start hook (ENCPROBE_HOOK=codec)
 *              or direct 4K codec write (ENCPROBE_4K_CODEC, superseded: Canon refills it)
 *   row 26     ENCPROBE_ASSERT: 'ASI' installs the assert catcher (ptr, old handler, check),
 *              or 'ASR'+count once installed: line, assert site, msg ptr
 *   rows 27-29 'SF' file string, 12 chars per row; rows 30-32 'SM' msg string
 *   rows 33-36 'AR' i  first 4 asserts: line, site, file ptr
 *   (with ENCPROBE_H264_4K all assert rows move down by one: 27-37;
 *    ENCPROBE_ASSERT_MODE=1 chains to Canon's handler after recording, so Err 70 still shows)
 *   ENCPROBE_H264_4K (with ENCPROBE_HOOK=1): row 26 'H4I' installs the 4K H.264 start
 *              (blob, hook, pool size), or 'H4S'+runs once installed: started flag, pool[0], pool[8]
 *   ENCPROBE_EXC (with H264_4K): row 27 'EXI' installs the CPU exception catcher, then
 *              'EXS'+count: kind, lr, parked; rows 28-45 'EX' registers/fault/stack;
 *              row 46 'DLH' log base, count, armed; rows 47-246 'DL' debug messages logged
 *              after record was pressed (first 1024, USB noise skipped): caller, fmt, arg1
 *   ENCPROBE_MEMMAP (instead of ASSERT): rows 26-31 'RG' i = words 3i..3i+2 of the
 *              movie region table *(0xEF48); rows 32-34 'DM' i = RAM DryosDebugMsg at 0xC14
 *
 * Addresses come from static analysis of ROM f8c99dda..., see
 * research/10bit-h264-findings.md. ROM bytes are checked before anything is called. */
#pragma GCC diagnostic ignored "-Warray-bounds"
#include "dryos.h"
#include "propvalues.h"
#include "fio-ml.h"
#include "../rawusb/rawprobe.h"

const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;

#define MEMW(a)      (*(volatile uint32_t *)(a))
#define UNCACHED(a)  ((uint32_t)(a) | 0x40000000)
#define ENCDRWRAP_CTX 0xef28   /* encdrwrap context, FE3B2512 literal */
#define SMAC_CTRL     0x8628   /* codec control struct, [0] = cpuif   */
#define TAG(a,b,c,d)  ((uint32_t)(a) << 24 | (b) << 16 | (c) << 8 | (d))

#ifdef ENCPROBE_SAVE
/* FE1BE340: save_cvram(CVram *, const char *path)  (OrcaDSTestSaveCVrm body) */
static void (*const canon_save_cvram)(uint32_t, const char *) =
    (void (*)(uint32_t, const char *))0xfe1be341;
#endif

static unsigned int row;
static uint32_t mvr_q;   /* address of the movie recorder's encoder config, 0 if unknown */

static int ram_ok(uint32_t a)
{
    return a >= 0x4000 && a < 0x1f000000 && !(a & 3);
}

static int rom_ok(void)
{
    const volatile uint16_t *save = (const volatile uint16_t *)0xfe1be340;
    const volatile uint16_t *start = (const volatile uint16_t *)0xfe3b4c00;
    const volatile uint16_t *load = (const volatile uint16_t *)0xfe230574;
    return save[0] == 0xb5f8 && save[1] == 0x4605 && save[2] == 0x460e &&
           start[0] == 0xe92d && start[1] == 0x4ff0 && start[2] == 0xb087 &&
           load[0] == 0xb4f0 && load[1] == 0x4d2a;
}

static uint32_t ctx(void)
{
    uint32_t c = MEMW(ENCDRWRAP_CTX);
    return ram_ok(c) && c + 0x1100 < 0x1f000000 ? c : 0;
}

static uint32_t cpuif(void)
{
    uint32_t ctrl = MEMW(SMAC_CTRL);
    if (!ram_ok(ctrl)) return 0;
    uint32_t c = MEMW(ctrl) & ~0x40000000;
    return c >= 0x200000 && ram_ok(c) ? c : 0;
}

static uint32_t cvram(uint32_t c, unsigned int i)
{
    if (!c) return 0;
    uint32_t p = MEMW(c + 0x101c + 4 * i);
    return ram_ok(p) && MEMW(p) == 0x4d525643 ? p : 0;   /* 'CVRM' */
}

static void scan_mvr(uint32_t c, uint32_t result[4])
{
    /* ENCDRWRAP_StartupEncoder is called from FE5E2AA6 with args taken from
     * q = mvr + 0x2178: [q]=F10, [q+4]=F04, [q+8]=F08, [q+0x10]=F0C, [q+0x34]=F14. */
    uint32_t f04 = MEMW(c + 0xf04), f08 = MEMW(c + 0xf08), f0c = MEMW(c + 0xf0c);
    uint32_t f10 = MEMW(c + 0xf10), f14 = MEMW(c + 0xf14);
    unsigned int hits = 0;
    uint32_t first = 0;
    if (f0c)   /* only meaningful after one recording has configured the encoder */
        for (uint32_t q = 0x4000; q < 0x1f000000 - 0x40; q += 4)
            if (MEMW(q + 0x10) == f0c && MEMW(q + 8) == f08 && MEMW(q) == f10 &&
                MEMW(q + 4) == f04 && MEMW(q + 0x34) == f14 && q != c + 0xf04)
            {
                if (!hits++) first = q;
            }
    if (hits == 1) mvr_q = first;
    result[0] = TAG('M', 'V', 'R', hits > 255 ? 255 : hits);
    result[1] = first;
    result[2] = first ? first - 0x2178 : 0;
    result[3] = first ? MEMW(first + 8) : 0;
}


#ifdef ENCPROBE_HOOK
/* Hook on the movie recorder's record-start transition (state object *0xEF08,
 * matrix FEDE7F3C, 21 inputs x 16 states, entry [input 0][state 0] = FE5E28B9,
 * which calls ENCDRWRAP_StartupEncoder with codec = [mvr+0x2178], res = [mvr+0x2180]).
 * The trampoline lives in malloc'd RAM so it survives the probe module being
 * unloaded on the next reload. A camera restart removes it. Built from asm:
 *   if (res == 3 && codec == 4) codec = ENCPROBE_HOOK;  then jump to FE5E28B9 */
extern void dcache_clean(uint32_t, uint32_t);
extern void icache_invalidate(uint32_t, uint32_t);
static const uint32_t tramp_code[29] = {
    0xe92d0030, 0xe28fc050, 0xe59c4000, 0xe2844001, 0xe58c4000, 0xe2804c21, 0xe5945080,
    0xe58c5004, 0xe5945078, 0xe58c5008, 0xe5945080, 0xe3550003, 0x1a000007, 0xe5945078,
    0xe3550004, 0x1a000004, 0xe59c5010, 0xe5845078, 0xe59c500c, 0xe2855001, 0xe58c500c,
    0xe8bd0030, 0xe59cf014,
    0, 0, 0, 0, ENCPROBE_HOOK, 0xfe5e28b9,   /* calls, last res, last codec, patched, value, original */
};
#define MVR_STATE    (*(volatile uint32_t *)0xef08)
#define MVR_MATRIX   0xfede7f3c
#define MVR_ORIGINAL 0xfe5e28b9

static void hook_stage(uint32_t result[4])
{
    uint32_t so = MVR_STATE;
    result[0] = TAG('H', 'O', 'O', 'K');
    if (!ram_ok(so) || MEMW(so + 0x14) != 21 || MEMW(so + 0x18) != 16) {
        result[1] = 0xbad1; result[2] = so; return;
    }
    uint32_t matrix = MEMW(so + 0x10);
    uint32_t fn = MEMW(matrix + 4);           /* [input 0][state 0].function */
    if (fn != MVR_ORIGINAL) {
        /* already installed: report the trampoline's counters */
        if (!ram_ok(fn) || MEMW(fn) != tramp_code[0] || MEMW(fn + 0x70) != MVR_ORIGINAL) {
            result[1] = 0xbad2; result[2] = fn; return;
        }
        result[0] = TAG('H', 'K', 'S', MEMW(fn + 0x68) & 0xff);   /* low byte: patched count */
        result[1] = MEMW(fn + 0x5c);              /* calls */
        result[2] = MEMW(fn + 0x60);              /* res seen at record start */
        result[3] = MEMW(fn + 0x64);              /* codec seen before patch */
        return;
    }
    if (RECORDING) { result[1] = 0xbad3; return; }
    if (matrix != MVR_MATRIX) { result[1] = 0xbad4; result[2] = matrix; return; }
    uint32_t size = 21 * 16 * 8;
    uint32_t *copy = malloc(size);
    uint32_t *tramp = malloc(sizeof(tramp_code));
    if (!copy || !tramp)
    {
        if (copy) free(copy);
        if (tramp) free(tramp);
        result[1] = 0xbad5;
        return;
    }
    memcpy(copy, (const void *)matrix, size);
    memcpy(tramp, tramp_code, sizeof(tramp_code));
    dcache_clean((uint32_t)tramp, sizeof(tramp_code));
    icache_invalidate((uint32_t)tramp, sizeof(tramp_code));
    copy[1] = (uint32_t)tramp;                /* ARM-mode entry */
    MEMW(so + 0x10) = (uint32_t)copy;         /* single word swap */
    result[1] = so;
    result[2] = (uint32_t)copy;
    result[3] = (uint32_t)tramp;
}
#endif


#ifdef ENCPROBE_ASSERT
/* Assert catcher. FE365B50 (the DryOS assert) tail-calls the pointer at 0x4AB0 with
 * (msg, file, line) and lr = the assert site. ML's crash log is off on this camera,
 * so nobody else uses it. Lives in malloc'd RAM so it survives the probe being
 * unloaded. v2 (research/encprobe/asr2.S): RAM only, no card writes (v1's file
 * write hung the camera). Every assert is counted, the first 4 are kept as
 * (line, site, file, msg) and the first one's strings and 32 stack words are copied.
 * Then it RETURNS to the caller, so asserts become warnings instead of Err 70.
 * Data block at +0x100:
 *   0 'ASRT', 4 count, 8 msg, C file, 10 line, 14 arg4, 18 sp,
 *   20 old handler, 30 msleep, 34 mode (0 park, 1 chain, 2 return, 3 wait 2 s then chain), 3C site,
 *   60 msg[64], A0 file[64], E0 stack[32], 160 ring[4] of {line, site, file, msg} */
#define DRYOS_ASSERT_HANDLER_ADDR 0x4ab0
#ifndef ENCPROBE_ASSERT_MODE
#define ENCPROBE_ASSERT_MODE 2
#endif
#ifdef ENCPROBE_H264_4K
#define ASR_ROW0 27     /* row 26 is the 4K H.264 stage */
#else
#define ASR_ROW0 26
#endif
#define ASR_CODE_WORDS 72
#define ASR_DATA 0x120
#define ASR_SIZE (ASR_DATA + 0x1a0)
static const uint32_t asr_code[ASR_CODE_WORDS] = {
    0xe92d5fff, 0xe28fcf45, 0xe59c4004, 0xe2844001, 0xe58c4004, 0xe3540004, 0x8a000006,
    0xe2445001, 0xe08c5205, 0xe2855e16, 0xe5852000, 0xe585e004, 0xe5851008, 0xe585000c,
    0xe3540001, 0x1a000010, 0xe28c5008, 0xe885000f, 0xe58cd018, 0xe58ce03c, 0xe1a06000,
    0xe28c7060, 0xeb00001f, 0xe59c600c, 0xe28c70a0, 0xeb00001c, 0xe28d6038, 0xe28c70e0,
    0xe3a08020, 0xe4969004, 0xe4879004, 0xe2588001, 0x1afffffb, 0xe28fc094, 0xe59c4034,
    0xe3540001, 0x0a00000e, 0xe3540002, 0x0a00000a, 0xe3540003, 0x1a000003, 0xe3a00e7d,
    0xe59c4030, 0xe12fff34, 0xea000006, 0xe3a00ffa, 0xe28fc060, 0xe59c4030, 0xe12fff34,
    0xeafffffa, 0xe8bd5fff, 0xe12fff1e, 0xe8bd5fff, 0xe28fc044, 0xe59cf020, 0xe3a08000,
    0xe3560000, 0x0a000006, 0xe7d69008, 0xe7c79008, 0xe3590000, 0x012fff1e, 0xe2888001,
    0xe358003f, 0x3afffff8, 0xe3a09000, 0xe7c79008, 0xe12fff1e, 0xe320f000, 0xe320f000,
    0xe320f000, 0xe320f000
};

static uint32_t asr_find(void)
{
    uint32_t h = MEMW(DRYOS_ASSERT_HANDLER_ADDR);
    if (ram_ok(h) && MEMW(h) == asr_code[0] && MEMW(h + 4) == asr_code[1] &&
        MEMW(h + ASR_DATA) == TAG('A', 'S', 'R', 'T'))
        return h;
    return 0;
}

static void asr_str(uint32_t h, uint32_t off, unsigned int part, uint32_t result[4])
{
    result[0] = TAG('S', off == 0xa0 ? 'F' : 'M', 0, part);
    if (!h) { result[1] = 0xdead; return; }
    for (int i = 0; i < 3; i++)
        result[1 + i] = MEMW(h + ASR_DATA + off + part * 12 + i * 4);
}

#if ENCPROBE_ASSERT_MODE == 3 && !defined(ENCPROBE_H264_4K)
/* Card writer: a normal task (not the asserting one) that saves the catcher's data block
 * to <card>:/ENCASSRT.BIN as soon as an assert is counted. It lives in the probe module,
 * so it stops by itself after 180 s; don't reload the probe while it runs. */
static volatile uint32_t asr_watch_block;
static void asr_watch_task(void *unused)
{
    for (int t = 0; t < 180 * 20; t++) {
        msleep(50);
        uint32_t d = asr_watch_block;
        if (d && MEMW(d + 4)) {
            msleep(20);   /* let the catcher finish copying */
            char path[32];
            snprintf(path, sizeof(path), "%s:/ENCASSRT.BIN", get_ml_card()->drive_letter);
            FILE *f = FIO_CreateFile(path);
            if (f) { FIO_WriteFile(f, (void *)d, 0x1a0); FIO_CloseFile(f); }
            return;
        }
    }
}
#endif

static void assert_stage(unsigned int r, uint32_t result[4])
{
    uint32_t h = asr_find();
    if (r == 26) {
        if (h) {
            uint32_t d = h + ASR_DATA;
            result[0] = TAG('A', 'S', 'R', MEMW(d + 4) & 0xff);   /* low byte: assert count */
            result[1] = MEMW(d + 0x10);                            /* line */
            result[2] = MEMW(d + 0x3c);                            /* caller (assert site) */
            result[3] = MEMW(d + 0x08);                            /* msg ptr */
            return;
        }
        uint32_t old = MEMW(DRYOS_ASSERT_HANDLER_ADDR);
        result[0] = TAG('A', 'S', 'I', 0);
        if (RECORDING) { result[1] = 0xbad3; return; }
        uint32_t *p = malloc(ASR_SIZE);
        if (!p) { result[1] = 0xbad5; return; }
        memset(p, 0, ASR_SIZE);
        memcpy(p, asr_code, sizeof(asr_code));
        uint32_t *d = p + ASR_DATA / 4;
        d[0] = TAG('A', 'S', 'R', 'T');
        d[0x20 / 4] = old;
        d[0x30 / 4] = (uint32_t)&msleep;
        d[0x34 / 4] = ENCPROBE_ASSERT_MODE;   /* 1 chain to Canon (Err 70), 2 return to the caller */
        dcache_clean((uint32_t)p, ASR_SIZE);
        icache_invalidate((uint32_t)p, ASR_SIZE);
        MEMW(DRYOS_ASSERT_HANDLER_ADDR) = (uint32_t)p;
#if ENCPROBE_ASSERT_MODE == 3 && !defined(ENCPROBE_H264_4K)
        asr_watch_block = (uint32_t)d;
        task_create("encasr", 0x18, 0x1000, asr_watch_task, 0);
#endif
        result[1] = (uint32_t)p;
        result[2] = old;
        result[3] = MEMW(DRYOS_ASSERT_HANDLER_ADDR);
        return;
    }
    if (r <= 29) { asr_str(h, 0xa0, r - 27, result); return; }   /* file string, 36 chars */
    if (r <= 32) { asr_str(h, 0x60, r - 30, result); return; }   /* msg string, 36 chars  */
    unsigned int i = r - 33;                                      /* ring slot 0..3 */
    result[0] = TAG('A', 'R', 0, i);
    if (!h) { result[1] = 0xdead; return; }
    for (int k = 0; k < 3; k++) result[1 + k] = MEMW(h + ASR_DATA + 0x160 + i * 16 + k * 4);
}
#endif

#ifdef ENCPROBE_MEMMAP
/* Read-only: movie memory-region table (*(0xEF48), region i base at +0x1C + 4i,
 * FE64F29C) and the RAM copy of DryosDebugMsg at 0xC14 (ROM veneer FE43525C jumps there). */
static void memmap_stage(unsigned int r, uint32_t result[4])
{
    if (r <= 31) {
        unsigned int i = r - 26;
        uint32_t t = MEMW(0xef48);
        result[0] = TAG('R', 'G', 0, i);
        if (!ram_ok(t)) { result[1] = 0xdead; result[2] = t; return; }
        for (int k = 0; k < 3; k++) result[1 + k] = MEMW(t + (i * 3 + k) * 4);
    } else {
        unsigned int i = r - 32;
        result[0] = TAG('D', 'M', 0, i);
        for (int k = 0; k < 3; k++) result[1 + k] = MEMW(0xc14 + (i * 3 + k) * 4);
    }
}
#endif

#ifdef ENCPROBE_H264_4K
/* 4K H.264 start with a larger frame pool. Canon's H.264 StartUp (FE3B4244) gives its
 * 9-frame CVram pool only 0x2300000 bytes, which fits 1080p but not 4096x2160.
 * h4k_blob is a RAM copy of FE3B4244..FE3B4E28 (StartUp + the start dispatcher FE3B4B24)
 * with external branches sent through veneers and the pool size changed
 * (research/encprobe/reloc/). h4k_hook replaces DryosDebugMsg, which Canon runs from RAM at
 * 0xC14 (ROM veneer FE43525C), the same way ML's 5D4 logger does. FE3B4B24 calls
 * DebugMsg just before its "already started" check, so on that call the hook runs the RAM
 * copy first; it starts the encoder and sets ctx+0x310, and Canon's own start is skipped.
 * All other debug messages continue into Canon's DebugMsg (its first 12 bytes replayed in
 * the hook). RAM only; a restart removes it. */
#include "h4k_blob.h"
#define DM_ADDR 0xc14
static uint32_t h4k_find(void)
{
    if (MEMW(DM_ADDR) != 0xC004F8DF || MEMW(DM_ADDR + 4) != 0xBF004760) return 0;
    uint32_t h = MEMW(DM_ADDR + 8);
    if (!ram_ok(h) || MEMW(h) != h4k_hook[0] || MEMW(h + 4) != h4k_hook[1]) return 0;
    return h;
}

/* Debug-message log. The hook keeps the last 1024 DryosDebugMsg calls in h4k_ring
 * (32 bytes each: caller, class, level, fmt, arg1, arg2, seq, 0). Once our 4K start
 * has run (record pressed), this task rewrites <card>:/ENCLOG.BIN every 100 ms for 10 s:
 *   'ELOG', ring sequence, hook data[6], assert block (0x1a0, zero if none), ring (32 KiB).
 * If the camera dies, the last file written holds what Canon logged just before.
 * It gives up after 180 s without a recording; don't reload the probe while it runs. */
#define H4K_RING_BYTES (1024 * 32)
static uint32_t h4k_ring, h4k_hookaddr;
#ifdef ENCPROBE_CARDLOG
static void h4k_log_task(void *unused)
{
    uint32_t d = h4k_hookaddr + H4K_HOOK_DATA;
    int wait = 0;
    while (!MEMW(d + 4)) {                 /* runs == 0: not recording yet */
        msleep(20);
        if (++wait > 180 * 50) return;
    }
    char path[32];
    snprintf(path, sizeof(path), "%s:/ENCLOG.BIN", get_ml_card()->drive_letter);
    uint32_t *buf = malloc(0x40 + 0x1a0 + H4K_RING_BYTES);
    if (!buf) return;
    for (int t = 0; t < 100; t++) {
        memset(buf, 0, 0x40 + 0x1a0);
        buf[0] = TAG('E', 'L', 'O', 'G');
        buf[1] = MEMW(h4k_hookaddr + H4K_HOOK_RING + 4);
        for (int k = 0; k < 6; k++) buf[2 + k] = MEMW(d + 4 * k);
        buf[8] = t;
#ifdef ENCPROBE_ASSERT
        uint32_t a = asr_find();
        if (a) memcpy(buf + 0x40 / 4, (void *)(a + ASR_DATA), 0x1a0);
#endif
        memcpy((char *)buf + 0x40 + 0x1a0, (void *)h4k_ring, H4K_RING_BYTES);
        FILE *f = FIO_CreateFile(path);
        if (f) { FIO_WriteFile(f, buf, 0x40 + 0x1a0 + H4K_RING_BYTES); FIO_CloseFile(f); }
        msleep(100);
    }
    free(buf);
}
#endif

static void h4k_stage(uint32_t result[4])
{
    uint32_t h = h4k_find();
    if (h) {
        uint32_t d = h + H4K_HOOK_DATA;
        result[0] = TAG('H', '4', 'S', MEMW(d + 4) & 0xff);   /* low byte: runs */
        result[1] = MEMW(d + 12);   /* ctx+0x310 after our start (1 = started) */
#ifdef H4K_LEVEL_OFF
        /* H.264 level_idc the codec params hold now (ctx+0x140; 0x33 = our level 5.1 patch) */
        result[2] = MEMW(0xef28) ? MEMW(MEMW(0xef28) + 0x140) : 0xdead;
#else
        result[2] = MEMW(d + 16);   /* pool frame 0 */
#endif
        result[3] = MEMW(d + 20);   /* codec cpuif saved right after the start */
        return;
    }
    result[0] = TAG('H', '4', 'I', 0);
    if (RECORDING) { result[1] = 0xbad3; return; }
    /* RAM DryosDebugMsg head as read on 1.3.3; the hook replays these instructions */
    if (MEMW(DM_ADDR) != 0x4a70b40f || MEMW(DM_ADDR + 4) != 0x41f0e92d || MEMW(DM_ADDR + 8) != 0x6811460e) {
        result[1] = 0xbad6; result[2] = MEMW(DM_ADDR); result[3] = MEMW(DM_ADDR + 4); return;
    }
    uint32_t *p = malloc(H4K_BLOB_SIZE + H4K_HOOK_SIZE + 8);
    if (!p) { result[1] = 0xbad5; return; }
    uint32_t base = ((uint32_t)p + 7) & ~7;
    uint32_t hook = base + H4K_BLOB_SIZE;
    memcpy((void *)base, h4k_blob, H4K_BLOB_SIZE);
    memcpy((void *)hook, h4k_hook, H4K_HOOK_SIZE);
    MEMW(hook + H4K_HOOK_DMLIT) = MEMW(0xdd8);              /* literal of ldr r2,[pc,#0x1c0] */
    MEMW(hook + H4K_HOOK_ORIG) = (hook + H4K_HOOK_DMORIG) | 1; /* pass other messages on */
    MEMW(hook + H4K_HOOK_DATA + 8) = (base + H4K_ENTRY_OFF) | 1;
    MEMW(hook + H4K_HOOK_DATA) = 1;    /* enabled */
    uint32_t ring = (uint32_t)malloc(H4K_RING_BYTES);
    if (ring) {
        memset((void *)ring, 0, H4K_RING_BYTES);
        MEMW(hook + H4K_HOOK_RING) = ring;
        h4k_ring = ring; h4k_hookaddr = hook;
    }
    dcache_clean(base, H4K_BLOB_SIZE + H4K_HOOK_SIZE);
    icache_invalidate(base, H4K_BLOB_SIZE + H4K_HOOK_SIZE);
    uint32_t old = cli();
    MEMW(DM_ADDR + 8) = hook;
    MEMW(DM_ADDR + 4) = 0xBF004760;    /* bx r12; nop */
    MEMW(DM_ADDR)     = 0xC004F8DF;    /* ldr.w r12, [pc, #4] */
    dcache_clean(DM_ADDR, 16);
    icache_invalidate(DM_ADDR, 16);
    sei(old);
#ifdef ENCPROBE_CARDLOG
    if (ring) task_create("enclog", 0x18, 0x1000, h4k_log_task, 0);
#endif
    result[1] = base;
    result[2] = hook;
    result[3] = H4K_POOL_SIZE;
}
#endif

#ifdef ENCPROBE_EXC
/* CPU exception catcher (research/encprobe/exc/exc.S). DryOS vectors sit at 0x0 as Thumb
 * "ldr.w pc,[pc,#0x18]" (F8DF F018), so the handler pointers are words at 0x20 (undef),
 * 0x28 (prefetch abort) and 0x2C (data abort). Our stubs are ARM; ldr pc switches state. We point them at our stubs. On the first
 * exception the stub saves registers and fault status, then parks the faulting task in an
 * msleep loop so USB stays up. Rows 27.. read it back; rows 46-69 are the last 24
 * DebugMsg calls from the H4K ring (caller, fmt, arg1), newest first. */
#include "exc_blob.h"
static int str_starts(uint32_t a, const char *p)
{
    if (a < 0xfe000000) return 0;
    for (; *p; p++, a++) if (*(volatile char *)a != *p) return 0;
    return 1;
}
/* USB / PTP / power-management chatter from the probe's own USB traffic */
static int dl_noise(uint32_t fmt)
{
    static const char *const pre[] = { "%sUSB", "[PM]", " ReceiveTrns", " TryPostTrns", "### ZANETI",
                                       "S:%lx", "new OPERATION", "PTP", " Ptp", "%sDMATransfer", "[%d](%#lx)" };
    for (unsigned int i = 0; i < sizeof(pre) / sizeof(pre[0]); i++)
        if (str_starts(fmt, pre[i])) return 1;
    return 0;
}
static uint32_t exc_find(void)
{
    uint32_t p = MEMW(0x2c) - EXC_DABT_ENTRY;
    if (!ram_ok(p) || MEMW(p) != exc_code[0] || MEMW(p + EXC_DATA) != TAG('E', 'X', 'C', 'P')) return 0;
    return p;
}
static void exc_stage(unsigned int r, uint32_t result[4])
{
    uint32_t p = exc_find();
    uint32_t d = p + EXC_DATA;
    if (r == 27) {
        if (p) {
            result[0] = TAG('E', 'X', 'S', MEMW(d + 4) & 0xff);
            result[1] = MEMW(d + 8);       /* kind: 1 undef, 3 prefetch abort, 4 data abort */
            result[2] = MEMW(d + 0x54);    /* lr at exception (pc + 4 or + 8) */
            result[3] = MEMW(d + 0xc);     /* parked */
            return;
        }
        result[0] = TAG('E', 'X', 'I', 0);
        if (MEMW(0x04) != 0xf018f8df || MEMW(0x0c) != 0xf018f8df || MEMW(0x10) != 0xf018f8df) {
            result[1] = 0xbad7; result[2] = MEMW(0x0c); result[3] = MEMW(0x10); return;
        }
        uint32_t *m = malloc(EXC_DATA + EXC_DATA_SIZE + 8);
        if (!m) { result[1] = 0xbad5; return; }
        p = ((uint32_t)m + 7) & ~7;
        d = p + EXC_DATA;
        memcpy((void *)p, exc_code, sizeof(exc_code));
        memset((void *)d, 0, EXC_DATA_SIZE);
        MEMW(d) = TAG('E', 'X', 'C', 'P');
        MEMW(d + 0x10) = MEMW(0x20);
        MEMW(d + 0x14) = MEMW(0x28);
        MEMW(d + 0x18) = MEMW(0x2c);
        MEMW(d + 0x1c) = (uint32_t)&msleep;
        dcache_clean(p, EXC_DATA + EXC_DATA_SIZE);
        icache_invalidate(p, EXC_DATA + EXC_DATA_SIZE);
        uint32_t old = cli();
        MEMW(0x20) = p + EXC_UND_ENTRY;
        MEMW(0x28) = p + EXC_PABT_ENTRY;
        MEMW(0x2c) = p + EXC_DABT_ENTRY;
        dcache_clean(0x20, 0x20);
        sei(old);
        result[1] = p;
        result[2] = MEMW(d + 0x18);   /* Canon's data abort handler */
        result[3] = MEMW(0x2c);
        return;
    }
    if (r <= 45) {
        /* rows 28..45: data words from 0x54 on, 3 per row:
         * 28 lr,spsr,cpsr 29 DFSR,DFAR,IFSR 30 IFAR,task sp,task lr 31..35 r0..r12(+pad)
         * 36..45 stack[0..29] */
        static const uint16_t start[] = {0x54, 0x60, 0x6c, 0x20, 0x2c, 0x38, 0x44, 0x50};
        unsigned int i = r - 28;
        result[0] = TAG('E', 'X', 0, i);
        if (!p) { result[1] = 0xdead; return; }
        uint32_t off = i < 8 ? start[i] : 0x80 + (i - 8) * 12;
        for (int k = 0; k < 3; k++) result[1 + k] = MEMW(d + off + 4 * k);
        return;
    }
    /* row 46: log header; rows 47..246: the debug messages logged after our 4K start
     * ran (record pressed), oldest first, USB/PTP chatter skipped: caller, fmt, arg1 */
    uint32_t hk = h4k_find();
    uint32_t ring = hk ? MEMW(hk + H4K_HOOK_RING) : 0;
    uint32_t n = hk ? MEMW(hk + H4K_HOOK_RING + 4) : 0;
    if (r == 46) {
        result[0] = TAG('D', 'L', 'H', 0);
        result[1] = hk ? MEMW(hk + H4K_HOOK_RING + 16) : 0; result[2] = n; result[3] = hk ? MEMW(hk + H4K_HOOK_RING + 12) : 0;
        return;
    }
    unsigned int want = r - 47;
    result[0] = TAG('D', 'L', want >> 8, want & 0xff);
    if (!ring) { result[1] = 0xdead; return; }
    /* the ring wraps (1024 entries); logical message L sits at slot L % 1024.
     * Window: from 120 messages before the first error/assert (hook records the count), else the last 400 */
    uint32_t err = hk ? MEMW(hk + H4K_HOOK_RING + 16) : 0;
    uint32_t oldest = n > 1024 ? n - 1024 : 0;
    uint32_t from = err ? (err > 120 ? err - 120 : 0) : (n > 400 ? n - 400 : 0);
    if (from < oldest) from = oldest;
    unsigned int k = 0;
    for (uint32_t L = from; L < n; L++) {
        uint32_t e = ring + (L & 1023) * 32;
        if (dl_noise(MEMW(e + 12))) continue;
        if (k++ == want) {
            result[0] = TAG('D', 'L', (L >> 8) & 0xff, L & 0xff);   /* low bytes: message number */
            result[1] = MEMW(e);
            result[2] = MEMW(e + 12);
            result[3] = MEMW(e + 16);
            return;
        }
    }
    result[0] = TAG('D', 'L', 'E', 0);   /* past the end */
}
#endif

#ifdef ENCPROBE_XLOG
/* Codec-core (Xtensa) messages. Its firmware prints errors like "LevelIDC Error",
 * "VENC CFG ERR ..." or "### Parameter Error ###" into a log buffer in its work area.
 * After a failed recording (USB still up), scan cpuif-0x200000 .. cpuif+0x200000
 * (uncached) for text containing "rror", "ERR", "Correct" or "####", once, and return
 * up to 24 hits, 48 bytes each starting 8 bytes before the match (4 rows per hit).
 * Row 27 'XLH': cpuif, hits, bytes scanned. */
#define XLOG_MAX 24
static uint32_t xlog_hits[XLOG_MAX], xlog_n, xlog_done, xlog_cpuif;
static int xl_match(const volatile uint8_t *p)
{
    return (p[0] == 'r' && p[1] == 'r' && p[2] == 'o' && p[3] == 'r') ||
           (p[0] == 'E' && p[1] == 'R' && p[2] == 'R') ||
           (p[0] == 'C' && p[1] == 'o' && p[2] == 'r' && p[3] == 'r' && p[4] == 'e') ||
           (p[0] == '#' && p[1] == '#' && p[2] == '#' && p[3] == '#');
}
static void xlog_scan(void)
{
    xlog_done = 1;
    uint32_t c = cpuif();
    if (!c) {   /* codec torn down after the error: use the cpuif our hook saved at start */
        uint32_t hk = h4k_find();
        c = hk ? MEMW(hk + H4K_HOOK_DATA + 20) & ~0x40000000 : 0;
        if (c < 0x200000 || !ram_ok(c)) c = 0;
    }
    xlog_cpuif = c;
    if (!c) return;
    uint32_t lo = UNCACHED(c - 0x200000), hi = UNCACHED(c + 0x200000);
    uint32_t last = 0;
    for (uint32_t a = lo; a < hi - 8 && xlog_n < XLOG_MAX; a++) {
        if (!xl_match((const volatile uint8_t *)a)) continue;
        if (last && a < last + 40) continue;      /* same message */
        xlog_hits[xlog_n++] = a;
        last = a;
    }
}
static void xlog_stage(unsigned int r, uint32_t result[4])
{
    if (!xlog_done) xlog_scan();
    if (r == 27) {
        result[0] = TAG('X', 'L', 'H', 0);
        result[1] = xlog_cpuif; result[2] = xlog_n; result[3] = 0x400000;
        return;
    }
    unsigned int hit = (r - 28) / 4, part = (r - 28) % 4;
    result[0] = TAG('X', 'L', hit, part);
    if (hit >= xlog_n) return;
    uint32_t a = ((xlog_hits[hit] - 8) & ~3) + part * 12;
    if (part == 0) { result[0] = TAG('X', 'A', hit, 0); }
    for (int k = 0; k < 3; k++) result[1 + k] = MEMW(a + 4 * k) ;
    if (part == 0) result[1] = xlog_hits[hit];   /* first word of each hit: its address */
}
#endif

static void optional_stage(uint32_t c, uint32_t result[4])
{
#if defined(ENCPROBE_SAVE)
    uint32_t cv = cvram(c, 0);
    result[0] = TAG('S', 'A', 'V', 0);
    if (!cv || RECORDING) { result[1] = 0xbad0 | (!cv) | (!!RECORDING << 1); return; }
    char path[32];
    snprintf(path, sizeof(path), "%s:/ENC00.PX", get_ml_card()->drive_letter);
    canon_save_cvram(cv, path);
    result[1] = cv;
    result[2] = MEMW(cv + 4);
    result[3] = is_file(path);
#elif defined(ENCPROBE_HOOK)
    hook_stage(result);
#elif defined(ENCPROBE_4K_CODEC)
    /* Experimental: before a 4K recording, point the movie recorder's codec field
     * at the H.264 value seen in 1080p. Canon may rewrite it at record start. */
    result[0] = TAG('4', 'K', 'C', 0);
    if (!mvr_q || RECORDING || MEMW(mvr_q + 8) != 3) {
        result[1] = 0xbad0 | (!mvr_q) | (!!RECORDING << 1);
        result[2] = mvr_q ? MEMW(mvr_q + 8) : 0;
        return;
    }
    result[1] = MEMW(mvr_q);
    MEMW(mvr_q) = ENCPROBE_4K_CODEC;
    result[2] = MEMW(mvr_q);
    result[3] = mvr_q;
#else
    result[0] = TAG('E', 'N', 'D', 0);
#endif
}

void rawprobe_run(uint32_t result[4])
{
    uint32_t c = ctx();
    unsigned int r = row++;

    if (r == 0)
    {
        uint32_t status = (!!lv) | (!!is_movie_mode() << 1) | (!!RECORDING << 2) |
                          (!rom_ok() << 3) | (!c << 4) | (!cpuif() << 5);
        result[0] = TAG('E', 'N', 'C', '0');
        result[1] = status;
        result[2] = c;
        result[3] = c ? MEMW(c + 0xf08) : 0;
        return;
    }
    if (!rom_ok()) { result[0] = TAG('R', 'O', 'M', '!'); return; }
    if (!c && r < 21) { result[0] = TAG('N', 'O', 'C', 'X'); result[1] = MEMW(ENCDRWRAP_CTX); return; }

    if (r == 1) {
        result[0] = TAG('E', 'N', 'C', '1');
        result[1] = MEMW(c + 0xf04); result[2] = MEMW(c + 0xf0c); result[3] = MEMW(c + 0xf10);
    } else if (r == 2) {
        result[0] = TAG('E', 'N', 'C', '2');
        result[1] = MEMW(c + 0xf14); result[2] = MEMW(c + 0xf18); result[3] = MEMW(c + 0xf30);
    } else if (r <= 11) {
        unsigned int i = r - 3;
        uint32_t cv = cvram(c, i);
        result[0] = TAG('C', 'V', MEMW(c + 0x1040 + 4 * i) & 1, i);
        result[1] = cv ? cv : MEMW(c + 0x101c + 4 * i);
        result[2] = cv ? MEMW(cv + 4) : 0;
        result[3] = cv ? (*(volatile uint16_t *)(cv + 0xe) | (uint32_t)*(volatile uint16_t *)(cv + 0x14) << 16) : 0;
    } else if (r <= 20) {
        unsigned int i = r - 12;
        uint32_t cv = cvram(c, i);
        result[0] = TAG('C', 'P', 0, i);
        result[1] = cv ? MEMW(cv + 0x18) : 0;
        result[2] = cv ? MEMW(cv + 0x28) : 0;
        result[3] = cv ? MEMW(cv + 0x48) : 0;
    } else if (r <= 22) {
        unsigned int slot = r - 21;
        uint32_t s = cpuif();
        result[0] = TAG('S', 'C', 0, slot);
        if (!s) { result[1] = 0xdead; return; }
        s += slot * 0x1800;
        result[1] = MEMW(UNCACHED(s + 0xa8));
        result[2] = MEMW(UNCACHED(s + 0xac));
        result[3] = MEMW(UNCACHED(s + 0xe8));
    } else if (r == 23) {
        uint32_t s = cpuif();
        result[0] = TAG('X', 'T', 0, 0);
        result[1] = s ? s - 0x200000 : 0;
        result[2] = s;
        result[3] = s ? MEMW(UNCACHED(s - 0x200000 + 0xe394)) : 0;
    } else if (r == 24) {
        scan_mvr(c, result);
    } else if (r == 25) {
        optional_stage(c, result);
#ifdef ENCPROBE_H264_4K
    } else if (r == 26) {
        h4k_stage(result);
#endif
#ifdef ENCPROBE_XLOG
    } else if (r <= 27 + 4 * XLOG_MAX) {
        xlog_stage(r, result);
#endif
#ifdef ENCPROBE_EXC
    } else if (r <= 246) {
        exc_stage(r, result);
#endif
#ifdef ENCPROBE_MEMMAP
    } else if (r <= 34) {
        memmap_stage(r, result);
#endif
#ifdef ENCPROBE_ASSERT
    } else if (r <= ASR_ROW0 + 10) {
        assert_stage(r - ASR_ROW0 + 26, result);
#endif
    } else {
        row = 0;   /* wrap so the next run starts with the header again */
        result[0] = TAG('E', 'N', 'D', 0);
    }
}
