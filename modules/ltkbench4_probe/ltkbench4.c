/* 5D4.133 ltkbench4: can the CR2 encoder be restarted for a new frame WITHOUT a full SetMem1ToRaw?
 * RAM / engine registers + one SRM block; no card writes. LTKIDS 2248x1265 (call 1 arms; MENU twice; call 2 runs).
 * Captures 2 frames (ring[0], ring[1]). All Starts are phase-locked (D0082408 bit 28 high).
 *  R  reference: full Set/Start/Stop of ring[1] -> out2 (expected stream).
 *  V1 no Stop: full job ring[0] -> out0; after its callback, re-point ch42 (D0058D08) to ring[1] and ch21
 *     (D0058608) to out1 (hardware + shadow), Start again, wait callback, then Stop. Compare out1 with out2.
 *  V2 with Stop: full job ring[0] -> out0, Stop; re-point; Start without Set; wait; Stop. Compare out3 with out2.
 * Rows: 0 {tag|err, geom, pack}, 1 R {size, us, -}, 2 V1 first {size, us, -}, 3 V1 second {got cb, size(record),
 *       equal_to_R | soi<<1 | eoi<<2}, 4 V2 first {size, us}, 5 V2 second {got cb, size, flags}, 6 {sel, -, -}. */
#include "dryos.h"
#include "propvalues.h"
#include "fio-ml.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
extern void dcache_clean(uint32_t addr, uint32_t size);
extern void icache_invalidate(uint32_t addr, uint32_t size);
#define ROW_TAG 0x4c570000
#define ROWS 7
#define W(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define P0 ((volatile uint32_t *)0x56a30)
#define GEOM_LTK 0x04f00f5eu
#define PITCH 3934u
#define ROWS_IN 1265u
#define FRAME (PITCH * ROWS_IN)
#define HSIZE 2248u
#define ENC_W 2232u
#define ENC_H 1261u
#define RSLOT 0x00500000u
#define OUTMAX 0x00500000u
#define NR 2
#define EMPTY 0xffffffffu

static uint32_t page[ROWS][3];
static unsigned int next_row;
static int phase;
static volatile uint32_t *slots;     /* [0,1] srm grant, [2,3] srm release */
static uint32_t sb, B, ring[NR], out[4], parm, thumb;
static struct semaphore *sem;
static volatile uint32_t done_count, cb_r0, cb_r1;

static void done_cb(uint32_t r0, uint32_t r1) { cb_r0 = r0; cb_r1 = r1; done_count++; give_semaphore(sem); }

static int make_stubs(void)
{
    if (slots) return 1;
    uint16_t *mem = malloc(64);
    if (!mem) return 0;
    slots = (volatile uint32_t *)mem;
    for (unsigned i = 0; i < 8; ++i) slots[i] = EMPTY;
    uint16_t *c = (uint16_t *)&slots[8];
    c[0] = 0xe9c0; c[1] = 0x1200; c[2] = 0x4770; c[3] = 0xbf00;     /* strd r1,r2,[r0]; bx lr */
    dcache_clean((uint32_t)mem, 64); icache_invalidate((uint32_t)mem, 64);
    return 1;
}
static void (*stub_srm(void))(void) { return (void (*)(void))((uint32_t)&slots[8] | 1); }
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
static void set_sel(uint32_t s) { if (P0[0] == 8) { P0[1] = s; P0[2] = 0; } }

/* arm ch8 + PepperPack2 restart; wait for a full frame (busy only near the end). Returns us | ok<<31. */
static uint32_t kick(uint32_t base, uint32_t *off_out)
{
    W(0xd0026400) = 0; W(0xd0026408) = base; W(0xd0026400) = 1;
    W(0xd0037240) = 1; W(sb + 0x37240) = 1;
    uint32_t t0 = get_us_clock(), last = base, lm = t0, off = 0;
    int ok = 0;
    for (;;)
    {
        uint32_t live = W(0xd0026408) & 0x3fffffff, now = get_us_clock();
        if (live != last) { last = live; lm = now; }
        off = live - base;
        if (live >= base && off >= FRAME - PITCH && off <= FRAME + PITCH) { ok = 1; break; }
        if (now - lm > 100000 || now - t0 > 300000) break;
        if (off + 0x80000 < FRAME || live < base) msleep(1);
    }
    W(0xd0026400) = 0;
    if (off_out) *off_out = off;
    return (get_us_clock() - t0) | (uint32_t)ok << 31;
}

/* one encode, non-busy waits. Returns size (0 = fail); *unp, *cbr in us */
static int no_stop;
static uint32_t encode(uint32_t in_phys, uint32_t outp, uint32_t *unp, uint32_t *cbr, uint32_t *stop_us, uint32_t *err)
{
    volatile uint32_t *param = (void *)parm, *rsc = (void *)(parm + 0x100), *args = (void *)(parm + 0x200);
    volatile uint32_t *list = (void *)(parm + 0xc00);
    volatile uint32_t *degeen = (void *)(parm + 0x400), *twain = (void *)(parm + 0x800);
    memset((void *)parm, 0, 0x1000);
    param[0] = HSIZE; param[1] = param[2] = ENC_W; param[3] = 0; param[5] = ENC_H;
    param[10] = ENC_W; param[11] = ENC_H; param[12] = 1;
    param[13] = parm + 0x300; param[14] = (uint32_t)list; param[15] = in_phys; param[16] = thumb & 0x3fffffff;
    list[0] = outp & 0x3fffffff; list[1] = OUTMAX;
    rsc[5] = 0xfedf6948; rsc[6] = 4; rsc[7] = 42; rsc[8] = 21; rsc[9] = 12;
    for (int i = 4; i < 8; i++) degeen[i] = 0x200;
    for (int i = 20; i < 24; i++) degeen[i] = 0x3fff;
    for (int i = 0; i < 4; i++) twain[i] = 0x400;
    twain[8] = twain[9] = twain[10] = twain[11] = twain[13] = 0x80; twain[14] = 0x3fff;
    args[0] = (uint32_t)param; args[1] = (uint32_t)rsc; args[2] = (uint32_t)degeen; args[3] = (uint32_t)twain; args[5] = 0;
    void (*set)(volatile uint32_t *, void (*)(void)) = (void *)0xfe55e61f;
    void (*start)(void) = (void *)0xfe55e641;
    void (*stop)(void) = (void *)0xfe55e65b;
    volatile uint32_t *unpack_shadow = (volatile uint32_t *)(sb + 0x371fc);
    volatile uint8_t *o = (volatile uint8_t *)((outp & 0x3fffffff) | 0x40000000);
    o[0] = o[1] = 0;
    *unpack_shadow = 0;
    while (take_semaphore_now(sem) == 0) ;
    uint32_t c0 = done_count, size = 0, t0 = get_us_clock();
    *err = 0;
    set(args, (void (*)(void))done_cb);
    /* sleep-poll: busy at most 1 ms, then 1-tick sleeps (Set is a message to Canon's own task) */
    while (*unpack_shadow != 0x20 && get_us_clock() - t0 < 1000) ;
    while (*unpack_shadow != 0x20 && get_us_clock() - t0 < 300000) msleep(1);
    *unp = get_us_clock() - t0;
    *cbr = 0;
    if (*unpack_shadow == 0x20)
    {
        while (!(W(sb + 0x82408) & 0x10000000) && get_us_clock() - t0 < 300000) ;
        start();
        uint32_t ts = get_us_clock();
        while (get_us_clock() - ts < 120000)
        {
            if (take_semaphore(sem, 100) != 0 || done_count == c0) continue;
            uint32_t rec = cb_r1;
            if ((rec & 3) || (rec & 0x3fffffff) < 0x1000 || (rec & 0x3fffffff) >= 0x20000000) continue;
            uint32_t ru = (rec & 0x3fffffff) | 0x40000000, g = W(ru);
            *err = W(ru + 4);
            if (o[0] == 0xff && o[1] == 0xd8 && g >= 0x1000 && g <= OUTMAX && o[g - 2] == 0xff && o[g - 1] == 0xd9)
            { size = g; break; }
        }
        *cbr = get_us_clock() - ts;
    }
    uint32_t tst = get_us_clock();
    if (!no_stop) stop();
    *stop_us = get_us_clock() - tst;
    return size;
}

/* re-point the reader and writer and Start again without Set; returns record size (0 = no valid callback) */
static uint32_t restart_job(uint32_t in_phys, uint32_t outp, uint32_t *flags)
{
    void (*start)(void) = (void *)0xfe55e641;
    volatile uint8_t *o = (volatile uint8_t *)((outp & 0x3fffffff) | 0x40000000);
    o[0] = o[1] = 0;
    W(0xd0058d08) = in_phys; W(sb + 0x58d08) = in_phys;
    W(0xd0058608) = outp & 0x3fffffff; W(sb + 0x58608) = outp & 0x3fffffff;
    while (take_semaphore_now(sem) == 0) ;
    uint32_t c0 = done_count, size = 0, t0 = get_us_clock();
    *flags = 0;
    while (!(W(sb + 0x82408) & 0x10000000) && get_us_clock() - t0 < 100000) ;
    start();
    uint32_t ts = get_us_clock();
    while (get_us_clock() - ts < 150000)
    {
        if (take_semaphore(sem, 50) != 0 || done_count == c0) continue;
        *flags |= 8;                                    /* got a callback */
        uint32_t rec = cb_r1;
        if ((rec & 3) || (rec & 0x3fffffff) < 0x1000 || (rec & 0x3fffffff) >= 0x20000000) break;
        size = W((rec & 0x3fffffff) | 0x40000000);
        break;
    }
    if (o[0] == 0xff && o[1] == 0xd8) *flags |= 2;
    if (size >= 0x1000 && size <= OUTMAX && o[size - 2] == 0xff && o[size - 1] == 0xd9) *flags |= 4;
    return size;
}

static volatile uint32_t c_alive;
static void capture(void)
{
    memset(page, 0, sizeof(page));
    sb = W(0x41ac14b8) | 0x40000000;
    if (phase == 0)
    {
        if (!(lv && video_mode_resolution == 0 && video_mode_fps == 25 && RECORDING_STATE == 0) || !make_stubs())
            { page[0][0] = 0xe1; return; }
        call("lv_unpack_raw", 0);
        call("lv_set_raw_wp", 13);              /* LTKIDS -> 2248x1265 after LV restart */
        phase = 1; page[0][0] = 1;
        return;
    }
    uint32_t geom = shamem_read(0xd0026410), pack = shamem_read(0xd003724c);
    page[0][1] = geom; page[0][2] = pack;
    if (phase != 1 || geom != GEOM_LTK || pack != 0x20 || W(0xa050 + 4) != 0 || free_nodes() < 3 || !lv)
        { page[0][0] = 0xe2; return; }
    if (!sem) sem = create_named_semaphore("ltkb", 0);
    void (*request)(void (*)(void), volatile uint32_t *) = (void *)0xfe485e13;
    void (*release)(uint32_t, void (*)(void), volatile uint32_t *) = (void *)0xfe488703;
    slots[0] = slots[1] = EMPTY;
    request(stub_srm(), &slots[0]);
    uint32_t ms = get_ms_clock();
    while (slots[0] == EMPTY && (uint32_t)get_ms_clock() - ms < 1500) msleep(1);
    if (slots[0] == EMPTY || slots[1] != 0x03458000 || !sem)
    {
        page[0][0] = 0xe3;
        /* granted but unusable (wrong size or no semaphore): give it back */
        if (slots[0] != EMPTY)
        {
            slots[2] = slots[3] = EMPTY;
            release(slots[0], stub_srm(), &slots[2]);
            ms = get_ms_clock();
            while (slots[2] == EMPTY && (uint32_t)get_ms_clock() - ms < 1500) msleep(1);
        }
        return;
    }
    B = (slots[0] + 0xfff) & ~0xfffu;
    parm = B; thumb = B + 0x1000;                                  /* 1 MB thumbnail scratch */
    for (int i = 0; i < NR; i++) ring[i] = B + 0x100000 + i * RSLOT;
    out[0] = B + 0x100000 + NR * RSLOT; out[1] = out[0] + OUTMAX;  /* ends at 0x2A00000 < block */
    uint32_t sel0 = P0[1];

    call("lv_save_raw", 1);
    *(volatile uint32_t *)0xb7f8 = 1;
    msleep(400);
    /* K: which selector fills a frame */
    uint32_t off = 0, k = kick(ring[0] & 0x3fffffff, &off);
    uint32_t sel = sel0;
    if (!(k >> 31))
    {
        set_sel(0x8); msleep(100);
        call("lv_save_raw", 1); msleep(200);
        k = kick(ring[0] & 0x3fffffff, &off);
        if (k >> 31) sel = 0x8;
        else { page[0][0] = 0xe4; goto out; }
    }
    page[6][0] = sel;
    /* two frames */
    kick(ring[0] & 0x3fffffff, &off);
    if (sel == 0x8) set_sel(0x8);
    kick(ring[1] & 0x3fffffff, &off);
    out[2] = out[1] + OUTMAX; out[3] = out[2] + OUTMAX;          /* up to 0x2A00000 */
    uint32_t unp, cbr, st, err, fl;
    /* R */
    no_stop = 0;
    uint32_t szR = encode(ring[1] & 0x3fffffff, out[2], &unp, &cbr, &st, &err);
    page[1][0] = szR; page[1][1] = cbr;
    /* V1: no Stop between */
    no_stop = 1;
    uint32_t sz1 = encode(ring[0] & 0x3fffffff, out[0], &unp, &cbr, &st, &err);
    page[2][0] = sz1; page[2][1] = cbr;
    if (sz1)
    {
        uint32_t s2 = restart_job(ring[1] & 0x3fffffff, out[1], &fl);
        if (szR && s2 == szR && !memcmp((void *)out[1], (void *)out[2], szR)) fl |= 1;
        page[3][0] = fl >> 3; page[3][1] = s2; page[3][2] = fl & 7;
    }
    ((void (*)(void))0xfe55e65b)();                                /* Stop */
    no_stop = 0;
    /* V2: Stop between */
    uint32_t sz2 = encode(ring[0] & 0x3fffffff, out[0], &unp, &cbr, &st, &err);
    page[4][0] = sz2; page[4][1] = cbr;
    if (sz2)
    {
        uint32_t s3 = restart_job(ring[1] & 0x3fffffff, out[3], &fl);
        if (szR && s3 == szR && !memcmp((void *)out[3], (void *)out[2], szR)) fl |= 1;
        page[5][0] = fl >> 3; page[5][1] = s3; page[5][2] = fl & 7;
        ((void (*)(void))0xfe55e65b)();
    }
    page[0][0] = 2;
    c_alive = 0;
out:
    W(0xd0026400) = 0;
    set_sel(sel0);
    call("lv_save_raw", 0);
    *(volatile uint32_t *)0xb7f8 = 0;
    if (!c_alive)
    {
        slots[2] = slots[3] = EMPTY;
        release(slots[0], stub_srm(), &slots[2]);
        ms = get_ms_clock();
        while (slots[2] == EMPTY && (uint32_t)get_ms_clock() - ms < 1500) msleep(1);
    }
    phase = 2;
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row) capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
