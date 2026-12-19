/* 5D4.133 pk14lj10 (v10: speed fixes after pk14lj9 = 50/50 frames encoded, 2 retries, but 30 capture
 * overruns (2.84 s for 50 frames): the per-frame 3 MB uncached memset of the next output slot (~75 ms) is
 * replaced by one memset of the whole pack area before capture starts; the encoder task polls for new
 * frames without sleeping. Files LJ10.MLV / LJ10_R.MLV / LJ10_L.MLV.)
 * pk14lj9: zero-drop lossless capture test. RAM / engine registers + one SRM first-job block +
 * one short-lived helper task (ends before the probe returns); writes SD card files
 * B:/DCIM/100EOS5D/LJ9.MLV (LJ92 MLV clip), LJ9_R.MLV (last raw frame), LJ9_L.MLV (its compressed frame).
 *
 * - ch8 captures packed-14 LV frames into a RING of 4 raw buffers in the SRM block (not Canon's A/B),
 *   re-armed by the probe task right after each frame ends (busy only near the frame end).
 * - A lower-priority encoder task compresses frames in order. A job without completion after 60 ms is
 *   stopped and RETRIED on the same raw buffer (up to 4 attempts): pk14lj4..7 showed ~4 % stalls, and
 *   Stop + new Set always worked. The ring gives the encoder up to 3 frames of slack.
 * - Single-slice geometry (Xa = Xb = 1808, Xn = 0; raster-order LJ92 as ML lossless MLVs; QEMU only so far).
 * Call 1 (normal LV, --reload-probe): save 12 enable words, set packed selector; Press MENU twice.
 * Call 2 (--probe-words only): run NF frames; restore selector; release SRM block.
 * Rows: 0 {phase|err, frames captured full, frames encoded}, 1 {total ms, overruns, files},
 *       2 {stalls (retries), max attempts, frames stored in MLV},
 *       3.. per frame {capture end offset, attempts<<24 | encode us (last attempt), compressed size}. */
#include "dryos.h"
#include "propvalues.h"
#include "fio-ml.h"
#include "raw.h"
#include "../rawusb/rawprobe.h"
#include "../raw_video/mlv_rec/mlv.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
extern void dcache_clean(uint32_t addr, uint32_t size);
extern void icache_invalidate(uint32_t addr, uint32_t size);
#define ROW_TAG 0x4c530000
#define NF 50
#define ROWS (3 + NF)
#define W(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define FRAME (3192u * 774u)
#define EMPTY 0xffffffff
#define NRING 4
#define RSLOT 0x00260000u              /* >= FRAME, 4 KiB aligned */
#define RING0 0x00100000u
#define PACK0 (RING0 + NRING * RSLOT)
#define PACKEND 0x03300000u            /* thumbnail scratch above */
#define OUTMAX 0x00300000u
static const uint32_t regs[12] = { 0x1178, 0x1224, 0x124c, 0x1274, 0x12c4, 0x13c4, 0x1524,
                                   0x79f0, 0x79f8, 0x7a124, 0x7a24c, 0x7a324 };
static uint32_t saved[12];
static uint32_t page[ROWS][3];
static unsigned int next_row;
static int phase;
static volatile uint32_t *slots;   /* [0,1] srm grant, [2,3] srm release, [4,5] encoder done */
static uint32_t sb, B;

/* shared between the capture loop and the encoder task */
static volatile uint32_t captured;          /* frames whose capture is complete */
static volatile uint32_t encoded_next;      /* next frame the encoder will take */
static volatile int enc_stop, enc_alive;
static uint32_t ring_ok[NF];                /* 1 = frame f fully captured */
static uint32_t fr_addr[NF], fr_size[NF], fr_ms[NF];
static uint32_t nstored, stalls, max_att, encoded;
static uint32_t pack_cur;
static uint32_t t0ms;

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
static uint32_t ring_addr(uint32_t f) { return B + RING0 + (f % NRING) * RSLOT; }

/* one encode attempt of the packed-14 frame at input into out (size limit outsz) */
static uint32_t encode(uint32_t input, uint32_t out, uint32_t outsz, uint32_t *us)
{
    volatile uint32_t *param = (void *)B, *rsc = (void *)(B + 0x100), *args = (void *)(B + 0x200);
    volatile uint32_t *list = (void *)(B + 0xc00);
    volatile uint32_t *degeen = (void *)(B + 0x400), *twain = (void *)(B + 0x800);
    memset((void *)B, 0, 0x1000);
    param[0] = 1824; param[1] = param[2] = 1808; param[3] = 0; param[5] = 774 - 4;
    param[10] = 1808; param[11] = 774 - 4; param[12] = 1;
    param[13] = B + 0x300; param[14] = (uint32_t)list; param[15] = input; param[16] = B + PACKEND;
    list[0] = out; list[1] = outsz;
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
    set(args, stub_done());
    while (*unpack_shadow != 0x20 && get_us_clock() - t0 < 300000) ;
    if (*unpack_shadow == 0x20)
    {
        flags |= 1;
        start();
        uint32_t ts = get_us_clock();
        while (slots[4] == EMPTY && get_us_clock() - ts < 60000) ;
        if (slots[4] != EMPTY) flags |= 2;
    }
    *us = get_us_clock() - t0;
    stop();
    return flags;
}

static void encoder_task(void *unused)
{
    while (!enc_stop || encoded_next < captured)
    {
        uint32_t f = encoded_next;
        if (f >= captured) continue;                  /* low priority: busy poll */
        uint32_t row = 3 + f, att = 0, fl = 0, us = 0, e = 0;
        if (ring_ok[f])
        {
            int store = pack_cur + 2 * OUTMAX + 0x1000 <= B + PACKEND;   /* last OUTMAX = scratch */
            uint32_t out = store ? pack_cur : B + PACKEND - OUTMAX;   /* full: scratch, size only */
            while (att < 4)
            {
                att++;
                memset((void *)out, 0, 0x2000);
                fl = encode(ring_addr(f) & 0x3fffffff, out, OUTMAX, &us);
                if (fl & 2) break;
                stalls++;
            }
            if (fl & 2)
            {
                e = store ? data_end(out, OUTMAX) : 0;     /* scratch is not re-zeroed: no size */
                encoded++;
                if (store && e)
                {
                    fr_addr[nstored] = out; fr_size[nstored] = (e + 3) & ~3u; fr_ms[nstored] = f;
                    nstored++;
                    pack_cur = (out + e + 0xfff) & ~0xfffu;
                }
            }
            if (att > max_att) max_att = att;
        }
        if (f < NF) { page[row][1] = att << 24 | (us & 0xffffff); page[row][2] = e; }
        encoded_next = f + 1;
    }
    enc_alive = 0;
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
static int write_mlv(void)
{
    FILE *mf = FIO_CreateFile("B:/DCIM/100EOS5D/LJ10.MLV");
    if (!mf) return 0;
    int ok = 1;
    mlv_file_hdr_t mlvi; memset(&mlvi, 0, sizeof(mlvi));
    memcpy(mlvi.fileMagic, "MLVI", 4); mlvi.blockSize = sizeof(mlvi);
    memcpy(mlvi.versionString, "v2.0", 5);
    mlvi.fileGuid = get_us_clock(); mlvi.fileNum = 0; mlvi.fileCount = 1;
    mlvi.videoClass = MLV_VIDEO_CLASS_RAW | MLV_VIDEO_CLASS_FLAG_LJ92;
    mlvi.videoFrameCount = nstored; mlvi.sourceFpsNom = 25000; mlvi.sourceFpsDenom = 1000;
    mlv_rawi_hdr_t rawi; memset(&rawi, 0, sizeof(rawi));
    memcpy(rawi.blockType, "RAWI", 4); rawi.blockSize = sizeof(rawi);
    rawi.xRes = 1808; rawi.yRes = 770;
    rawi.raw_info.api_version = 1;
    rawi.raw_info.width = 1808; rawi.raw_info.height = 770;
    rawi.raw_info.pitch = 1808 * 14 / 8; rawi.raw_info.frame_size = 1808 * 14 / 8 * 770;
    rawi.raw_info.bits_per_pixel = 14;
    rawi.raw_info.black_level = 1022; rawi.raw_info.white_level = 16383;
    rawi.raw_info.crop.size[0] = 1808; rawi.raw_info.crop.size[1] = 770;
    rawi.raw_info.active_area.x2 = 1808; rawi.raw_info.active_area.y2 = 770;
    rawi.raw_info.exposure_bias[1] = 1;
    rawi.raw_info.cfa_pattern = 0x00010102;
    rawi.raw_info.calibration_illuminant1 = raw_info.calibration_illuminant1;
    memcpy(rawi.raw_info.color_matrix1, raw_info.color_matrix1, sizeof(rawi.raw_info.color_matrix1));
    rawi.raw_info.dynamic_range = raw_info.dynamic_range;
    mlv_idnt_hdr_t idnt; memset(&idnt, 0, sizeof(idnt));
    memcpy(idnt.blockType, "IDNT", 4); idnt.blockSize = sizeof(idnt);
    snprintf((char *)idnt.cameraName, sizeof(idnt.cameraName), "%s", "Canon EOS 5D Mark IV");
    idnt.cameraModel = 0x80000349;
    mlv_rawc_hdr_t rawc; memset(&rawc, 0, sizeof(rawc));
    memcpy(rawc.blockType, "RAWC", 4); rawc.blockSize = sizeof(rawc);
    rawc.sensor_res_x = 6720; rawc.sensor_res_y = 4480; rawc.sensor_crop = 100;
    rawc.binning_x = 3; rawc.binning_y = 4;
    ok &= FIO_WriteFile(mf, &mlvi, sizeof(mlvi)) == sizeof(mlvi);
    ok &= FIO_WriteFile(mf, &rawi, sizeof(rawi)) == sizeof(rawi);
    ok &= FIO_WriteFile(mf, &idnt, sizeof(idnt)) == sizeof(idnt);
    ok &= FIO_WriteFile(mf, &rawc, sizeof(rawc)) == sizeof(rawc);
    for (uint32_t i = 0; i < nstored && ok; i++)
    {
        mlv_vidf_hdr_t vidf; memset(&vidf, 0, sizeof(vidf));
        memcpy(vidf.blockType, "VIDF", 4);
        vidf.blockSize = sizeof(vidf) + fr_size[i];
        vidf.timestamp = (uint64_t)fr_ms[i] * 40000;
        vidf.frameNumber = fr_ms[i];
        ok &= FIO_WriteFile(mf, &vidf, sizeof(vidf)) == sizeof(vidf);
        ok &= FIO_WriteFile(mf, (void *)fr_addr[i], fr_size[i]) == (int)fr_size[i];
    }
    FIO_CloseFile(mf);
    return ok;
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
    B = (slots[0] + 0xfff) & ~0xfffu;                   /* uncached */
    pack_cur = B + PACK0;
    memset((void *)pack_cur, 0, B + PACKEND - pack_cur);   /* whole pack area + scratch, once */
    W(0xd0026400) = 0;
    for (int i = 0; i < 12; i++) { W(0xd0000000 + regs[i]) = saved[i]; W(sb + regs[i]) = saved[i]; }
    captured = encoded_next = 0; enc_stop = 0; enc_alive = 1;
    nstored = stalls = max_att = encoded = 0;
    memset(ring_ok, 0, sizeof(ring_ok));
    task_create("lj10enc", 0x1f, 0x1000, encoder_task, 0);
    t0ms = get_ms_clock();
    uint32_t full = 0, overruns = 0;
    for (uint32_t f = 0; f < NF; f++)
    {
        /* never overwrite a ring slot the encoder has not finished */
        if (f >= encoded_next + NRING) { overruns++; while (f >= encoded_next + NRING && enc_alive) msleep(1); }
        arm(ring_addr(f) & 0x3fffffff);
        uint32_t off = wait_frame(ring_addr(f) & 0x3fffffff);
        page[3 + f][0] = off;
        if (!(off & 0x80000000)) { full++; ring_ok[f] = 1; }
        captured = f + 1;
    }
    W(0xd0026400) = 0;
    enc_stop = 1;
    ms = get_ms_clock();
    while (enc_alive && (uint32_t)get_ms_clock() - ms < 5000) msleep(5);
    uint32_t total = get_ms_clock() - t0ms;
    if (*sel == 7) *sel = 0xffffffff;
    uint32_t files = 0;
    if (!enc_alive)
    {
        if (nstored) files |= write_mlv();
        if (ring_ok[NF - 1])
            files |= save("B:/DCIM/100EOS5D/LJ10_R.MLV", ring_addr(NF - 1), FRAME) << 1;
        if (nstored && fr_ms[nstored - 1] == NF - 1)
            files |= save("B:/DCIM/100EOS5D/LJ10_L.MLV", fr_addr[nstored - 1], fr_size[nstored - 1]) << 2;
        slots[2] = slots[3] = EMPTY;
        release(slots[0], stub_srm(), &slots[2]);
        ms = get_ms_clock();
        while (slots[2] == EMPTY && (uint32_t)get_ms_clock() - ms < 1500) msleep(1);
    }
    else
        files = 0x80;                                   /* encoder task still running: block kept */
    page[0][0] = 2; page[0][1] = full; page[0][2] = encoded;
    page[1][0] = total; page[1][1] = overruns; page[1][2] = files;
    page[2][0] = stalls; page[2][1] = max_att; page[2][2] = nstored;
    phase = 2;
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row) capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
