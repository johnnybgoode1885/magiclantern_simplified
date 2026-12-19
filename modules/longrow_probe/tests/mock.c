/* Synthetic x86-64 simulation. Canon's driver and EVF entries are stand-ins
 * at their real addresses. Nothing is loaded from firmware or camera captures. */
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#define MOCK_PHASE
#define RAWUSB_PROBE_PIN_ABI 2
#ifndef WIDE_D
#define WIDE_D 552
#endif
static uint8_t *mem;
#define W32(a) (*(volatile uint32_t *)(mem + (uint32_t)(a)))
#define ENGIO(p) engio(p)
static void engio(const void *p);
#define WIDE_ALIAS(p) ((uint32_t)(uintptr_t)(p))
#define WIDE_CLEAN(p, n) ((void)(p))
#define WIDE_SYNC() ((void)0)
#define WIDE_LOCK() 0
#define WIDE_UNLOCK(x) ((void)(x))
#define dcache_clean(a, n, x, y) ((void)(a))
#define lv (!paused)
#define lv_paused paused
#define is_movie_mode() 1
#define RECORDING_STATE 0
#define video_mode_fps 25
#define video_mode_resolution 3
#define video_mode_crop 0
#define lv_dispsize 1
#define raw_lv_is_enabled() raw
#define lv_raw_get_width() ((int)W32(0x13660))
#define lv_raw_get_height() 2214
#define lv_raw_get_bits_per_pixel() 14
#define lv_raw_get_buffer() 0x46201988u
#define CMOS W32(0x12f64)
#define STOCK stock
#define AF0 W32(0x21a98)
#define AF1 W32(0x21a9c)
static uint32_t stock[0x37dc / 4];
static unsigned t, raw, paused, cycles, fault, dead, freed, start = 1320, total = 5680;
#define PEPPER 0x406abf60u
#define SHW 0x40d6c000u
#define wend (4000 + (unsigned)(trows * (period / 50.)))
static unsigned period;
static int widened(void)
{
    return W32(0x56a34) == 16;
}
/* One RAW write every 80 ms from t=4000, lasting 32 ms. A request fixes its destination at the
 * start. */
static unsigned target, tpitch = 7434, trows = 2213, done = 30, lastslot = ~0u, cbr;
static void frame(void);
static void scan(void);
static uint32_t seen_list;
static void request(void)
{
    static uint32_t rq[0xc0 / 4];
    for (int odd = 0; odd < 2; odd++)
    {
        rq[0x70 / 4] = odd ? 0x43b50000 : 0x761a8000;
        uint32_t to = odd && fault == 20 ? 0x47000000u : 0x46201988u;
        rq[0x7c / 4] = to;
        ((int (*)(void *))(uintptr_t)(W32(0x842c) == 0xfede36e4
                                          ? 0xfe20bbf3u
                                          : ((uint32_t *)(uintptr_t)W32(0x842c))[12]))(rq);
        if (rq[0x7c / 4] != to)
            abort();
        uint32_t d = W32(W32(0x13620) + 0x110);
        if (odd)
        {
            if (d)
                abort();
            continue;
        }
        if (!d)
            abort();
        target = d & 0x3fffffff;
        tpitch = W32(0x56a3c) * 14 / 8;
        if (target == 0x6201988 && tpitch != 7434)
            abort(); /* the overrun this kit exists to avoid */
        W32(SHW + 0x26408) = target;
        trows = W32(0x56a40);
        W32(SHW + 0x26410) = (trows - 1) << 16 | tpitch;
        W32(SHW + 0x37014) = W32(0x56a34) << 16;
    }
}
static void step(void)
{
    if (!raw || paused || dead || !cycles)
        return; /* the tap only writes RAW after the first LV restart */
    unsigned s = t / 80000, ph = t % 80000;
    if (s != lastslot && ph >= 4000)
    {
        lastslot = s;
        request();
    }
    if (ph >= wend && done < 30 + s + 1 && lastslot == s)
    {
        done = 30 + s + 1;
        cbr = target + tpitch * trows;
    }
}
static uint64_t get_us_clock(void)
{
    t++;
    step();
    return (fault == 19 ? 0x1fffe0000ull : 0xfffe0000ull) + t;
}
static void msleep(int ms)
{
    for (int i = 0; i < ms; i++)
    {
        t += 1000;
        step();
        if (raw && !paused && !(i % 10))
            frame();
    }
    if (!dead && !paused)
        W32(0x47704) = t / 40000;
}
static unsigned raw_5d4_write_completions(void)
{
    return done;
}
static unsigned raw_5d4_write_ticks(void)
{
    return (0xfffe0000u + (t % 80000 >= wend ? t / 80000 : t / 80000 - 1) * 80000 + wend) & 0xfffff;
}
static unsigned raw_5d4_write_edmac8(void)
{
    return cbr;
}
static void raw_lv_request(void)
{
    raw = 1;
    W32(SHW + 0x3724c) = 0x120;
    W32(SHW + 0x26410) = 0x03751270;
    W32(SHW + 0x37014) = 8 << 16;
}
static void raw_lv_release(void)
{
    raw = 0;
}
static unsigned pos(unsigned v)
{
    return ((v >> 8) - 1) * 192 + (v & 255) * 4;
}
static uint32_t *current(void)
{
    return CMOS == 0x7e12307c ? stock : (uint32_t *)(uintptr_t)CMOS;
}
static void load(void)
{
    uint32_t *l = current();
    for (int k = -1; k < 9; k++)
    {
        uint32_t *p = l + (k < 0 ? 0xb24 : 0x1e8c + 196 * k) / 4;
        unsigned r[128] = {0};
        for (int i = 0; i < (k < 0 ? 113 : 49); i++)
        {
            uint32_t v = k < 0 ? p[i] : (p[i] >> 16) | (p[i] << 16);
            if (v >> 22 < 128)
                r[v >> 22] = v & 0x3fffff;
        }
        unsigned a = pos(r[0x74]), b = pos(r[0x75]) + 4, c = pos(r[0x70]), d = pos(r[0x71]) + 4;
        total = b - a + 144 + d - c + 88;
        if (d - c != 1344 || a % 12 || b % 12 || a + b != 1320 + 5424)
            abort();
        start = a;
        if (k < 0)
            period = (r[0x51] & 0xfff) + 1;
        if ((r[0x76] & 255) != (a == 1320 ? 0xffu : 0))
            abort();
    }
}
/* Canon's TG start and width list, as replayed offline. Frames need every row and line value to
 * agree. */
static uint32_t tg[0x2000];
static unsigned period = 722, lists;
static void tgput(uint32_t a, uint32_t v)
{
    if (a >> 16 != 0xd000 || (a & 0xffff) >= 0x8000)
        abort();
    tg[(a & 0xffff) / 4] = v;
}
static void engio(const void *p)
{
    const uint32_t *q = p;
    while (*q != ~0u)
    {
        tgput(q[0], q[1]);
        q += 2;
    }
    lists++;
}
static void engmem(uint32_t a)
{
    if (a < 0xfe000000u && a != 0x13144u)
    {
        engio((void *)(uintptr_t)a);
        return;
    }
    for (; W32(a) != ~0u; a += 8)
        tgput(W32(a), W32(a + 4));
}
static unsigned tabcell(unsigned off)
{
    uint32_t p = W32(0xed24 + 0x3c);
    return p == 0x7e21414cu ? ((uint16_t *)(mem + p))[12 * 5 + 3 + off]
                            : ((uint16_t *)(uintptr_t)p)[12 * 5 + 3 + off];
}
static void tg_start(void)
{
    engmem(0xfee2e010);
    engmem(W32(0x12f98));
    engmem(0x13144);
    W32(0x47bf0) = tabcell(0);
    W32(0x47bf4) = tabcell(0x390);
    W32(0x47bf8) = tabcell(0x1c8);
    W32(0x47bfc) = tabcell(0x2ac);
    if ((uint64_t)W32(0x47bf0) * W32(0x47bf4) * 25 > 50000000)
        abort(); /* LipSyncCalc */
    if (W32(0x47bf8) >= W32(0x47bfc) || W32(0x47bfc) > W32(0x47bf0))
        abort();
    W32(0xed2c) = 0;
}
static int consistent(void)
{
    unsigned row = total,
             c = row / 4 + (row == 5680     ? 24
                            : WIDE_D <= 312 ? 80
                            : WIDE_D <= 456 ? 76
                                            : 28),
             h = (384 * 64 - row + 63) / 64;
    return (tg[0x6804 / 4] & 0xffff) == row / 4 + 2 && tg[0x6824 / 4] == row / 4 + 10 &&
           tg[0x6830 / 4] == row / 4 + 10 && tg[0x7898 / 4] == row / 16 - 1 &&
           tg[0x7888 / 4] == (0x3000000 | h) && tg[0x788c / 4] == (0x6000000 | (0x600 - h)) &&
           tg[0x7890 / 4] == (0x9000000 | (0x600 + h)) && tg[0x7894 / 4] == 0xc00 - h &&
           tg[0x6008 / 4] == (c - 1) * 0x10001 && tg[0x600c / 4] == (c - 1) * 0x10001 &&
           tg[0x6010 / 4] == c - 1 && tg[0x6000 / 4] == 1 && period == c / 2 && W32(0x47bf4) == c &&
           W32(0x47bf0) == (row == 5680 ? 1385 : 2000000 / c) &&
           tg[0x6014 / 4] == W32(0x47bf0) - 1 && W32(0x47bfc) == W32(0x47bf0) - 45 &&
           (W32(0x56a34) == 8 ? 1 : W32(0x56a3c) == row);
}
static uint32_t canon_vbuf(uint32_t x, uint32_t z, uint32_t e)
{
    if (x != 1 || z != 2 || e != 3)
        abort();
    /* FE356C04 reloads the timing from whatever table is set, before the frame length is used */
    W32(0x47bf0) = tabcell(0);
    W32(0x47bf4) = tabcell(0x390) - (fault == 12 && cycles == 3);
    W32(0x47bf8) = tabcell(0x1c8);
    W32(0x47bfc) = tabcell(0x2ac);
    if (W32(0xed2c) == 0 || W32(0x47c2c) == 3)
        engmem(0xfee2dd58); /* FE5A3D96, FE5A3F9C, FE5A4256 */
    W32(0x12f74) =
        2000000 /
        tabcell(0x474); /* FE5A5634 corrects the periods with this line time, FE5A4CE4 sends them */
    tgput(0xd0006014, W32(0x12f74) - 1);
    tgput(0xd0006024, W32(0x12f74) - 1);
    if (W32(0xed2c) < 2)
        W32(0xed2c)++;
    return 0;
}
#define MLEVF 0x1e68a1u /* Magic Lantern's wrapper around Canon's input 5 handler */
static unsigned mlsync;
static uint32_t ml_evf(uint32_t x, uint32_t z, uint32_t e)
{
    uint32_t r = canon_vbuf(x, z, e);
    mlsync++;
    return r;
}
static unsigned stale;
static unsigned settle;
static void frame(void)
{
    uint32_t h = W32(0x01ac0000 + 53 * 8 + 4);
    if (h != MLEVF && h != 0xfe0fdd71)
    { /* frames keep running through Canon's handler, which resends its width list */
        ((uint32_t (*)(uint32_t, uint32_t, uint32_t))(uintptr_t)h)(1, 2, 3);
        if (widened() && total != 5680 && !dead && !consistent())
            abort();
    }
    else if (!dead && !paused && total != 5680)
    {
        canon_vbuf(1, 2, 3);
        stale = 1;
    }
    uint32_t *l = current() + (0x1e8c + 196 * 3) / 4;
    for (int i = 0; i < 49; i++)
    {
        uint32_t v = (l[i] >> 16) | (l[i] << 16);
        if (v >> 22 == 0x70)
            v = 0x70u << 22 | (AF0 / 192 + 1) << 8 | (AF0 % 192) / 4;
        else if (v >> 22 == 0x71)
            v = 0x71u << 22 | ((AF1 - 4) / 192 + 1) << 8 | ((AF1 - 4) % 192) / 4;
        else
            continue;
        l[i] = (v >> 16) | (v << 16);
    }
    if (settle && ++settle > 2)
    {
        load();
        settle = 0;
    }
}
static void scan(void)
{ /* Canon's stock derivation, FE20CD40 */
    W32(0x13658) = W32(PEPPER + 0x2e0) = W32(0x406ac4a0 + 24) = 4248;
    W32(0x406ac300 + 20) = W32(0x406ac300 + 24) = 8496;
    W32(0x13660) = W32(0x56a3c) = 4248;
    W32(0x56a30) = 8;
    W32(0x56a34) = 8;
    W32(0x56a38) = 0;
    W32(0x56a40) = 2213;
    W32(0x56a44) = 2;
    static const unsigned s[7][2] = {{0x74, 0xfee31494}, {0x8c, 0xfee3108c},  {0xa4, 0xfee319ac},
                                     {0xd4, 0xfee311fc}, {0x104, 0xfee3112c}, {0x164, 0xfee31524},
                                     {0x2cc, 0xfee31a3c}};
    for (int i = 0; i < 7; i++)
        W32(PEPPER + s[i][0]) = s[i][1];
    if (W32(0x56a34) == 16)
        abort(); /* row_stock() must have run */
    if (fault == 4 && cycles == 2)
        W32(0x136bc) = 1;
    else
        W32(0x136bc) = 0;
}
static void PauseLiveView(void)
{
    if (dead)
        abort();
    paused = 1;
    W32(0x13608) = 0;
    W32(0x842c) = 0;
    if (fault == 10)
        scan();
} /* FE13FA06 */
static int ResumeLiveView(void)
{
    cycles++;
    if (fault != 10)
        scan();
    W32(0x842c) = 0xfede36e4; /* FE13FA1A */
    if (AF1 - AF0 != 1344)
        abort();
    if (fault == 8 && cycles == 2)
        W32(0x00a5e270) = 0xfeb61934; /* the Evf object was recreated on Canon's matrix */
    if (W32(0x56a34) != 8 || W32(0x56a3c) != 4248 || W32(0x56a40) != 2213)
        abort();
    ((uint32_t (*)(uint32_t, uint32_t, uint32_t))(uintptr_t)W32(W32(0x00a5e270) + 34 * 8 + 4))(7, 8,
                                                                                               9);
    W32(0x00a5e270) = 0x01ac0000;
    W32(0xed24 + 0x3c) = 0x7e21414c; /* FE3571D2 */
    load();
    tg_start();
    if (!(fault == 11 && cycles == 3))
        for (int i = 0; i < 2; i++)
            ((uint32_t (*)(uint32_t, uint32_t, uint32_t))(uintptr_t)W32(
                0x01ac0000 + (i ? 63 : 53) * 8 + 4))(1, 2, 3);
    if (!consistent())
        dead = 1;
    if (fault == 1 && cycles == 3)
        dead = 1;
    if (fault == 6 && cycles == 4)
        dead = 1;
    paused = 0;
    settle = 1;
    W32(SHW + 0x3724c) = 0x20;
    (void)0;
    return 1;
}
static uint32_t canon_evf(uint32_t x, uint32_t z, uint32_t e)
{
    if (x != 7 || z != 8 || e != 9)
        abort();
    uint32_t tab = W32(0x842c);
    return ((uint32_t (*)(void))(uintptr_t)(tab == 0xfede36e4 ? 0xfe20b9adu
                                                              : ((uint32_t *)(uintptr_t)tab)[6]))();
}
static uint32_t canon_driver(void)
{
    if (!W32(0x13608))
    {
        W32(0x13608) = 1;
        seen_list = W32(PEPPER + 0x164);
    }
    return 0;
}
static uint32_t other_seen;
static int canon_request(void *a)
{
    uint32_t *p = a;
    if (fault == 20 && p[0x70 / 4] == 0x43b50000 && p[0x7c / 4] != 0x47000000)
        other_seen = p[0x7c / 4]; /* a foreign destination was moved into the grant */
    W32(W32(0x13620) + 0x110) = ((p[0x70 / 4] ^ p[0x7c / 4]) >> 29 & 1) ? p[0x7c / 4] : 0;
    return 0;
}
static void stub(uintptr_t at, void *fn)
{
    uint8_t *p = (void *)at;
    uint64_t f = (uintptr_t)fn;
    p[0] = 0x48;
    p[1] = 0xb8;
    memcpy(p + 2, &f, 8);
    p[10] = 0xff;
    p[11] = 0xe0;
}
static unsigned blocks;
static void *fio_malloc(unsigned n)
{
    static const uint32_t at[] = {0x68000000, 0x6a000000, 0x4c000000};
    if (fault == 5 || blocks >= 3)
        return 0;
    (void)n;
    return (void *)(uintptr_t)at[blocks++];
}
static void fio_free(void *p)
{
    if ((uintptr_t)p == 0x4c000000)
    {
        if (W32(0x842c) != 0xfede36e4 || widened() || (target >> 24) == 0x0c)
            abort();
        freed = 1;
    }
}
static uint32_t read_reg(uint32_t a)
{
    unsigned ph = t % 80000, active = !dead && !paused && ph >= 4000 && ph < wend &&
                                      !(fault == 2 && widened() && total != 5680);
    if (a == 0xd0026400)
    {
        step();
        return active ? 8 : 0;
    }
    if (a == 0xd0026408)
    {
        step();
        return active ? target + (unsigned)((ph - 4000) * (double)tpitch / (period / 50.))
                      : target + tpitch * trows;
    }
    return W32(a);
}
#define READ read_reg
static unsigned hash(unsigned a)
{
    a *= 2654435761u;
    a ^= a >> 15;
    a *= 2246822519u;
    return a ^ a >> 13;
}
static unsigned site(unsigned x, unsigned y)
{
    if (stale && widened() && total != 5680)
        x = (x + (y / 2) * 200) % total; /* released hook: lines lose 200 pixels per pair */
    unsigned n = hash(x + 5920 * y + t / 80000 * 7919) % 30;
    if (!widened())
        x += 1432; /* tap 8 starts after the AF block */
    if (x < 1344)
        return 600 + n + hash(x) % 900;
    if (x < 1432)
        return 2046 + x % 2 * 2;
    x -= 1432;
    unsigned c = start + x - 144;
    if (x < 144)
        return 512 + n;
    if (fault == 3 && start != 1320 && c >= 5424 && c < 5424 + WIDE_D)
        return 2049 + n / 15;
    return 4000 + hash(c + 7000 * y) % 600 + ((c ^ y) & 1 ? 400 : 0) + n;
}
static unsigned pixel(unsigned a)
{
    unsigned off = (a & 0x3fffffff) - target, y = off / tpitch, bit = (off % tpitch) * 8,
             s = bit / 14, o = bit % 14;
    if (off % 2 || y > 2213)
        abort();
    unsigned v = site(s, y) << 14 | site(s + 1, y);
    return v >> (12 - o) & 65535;
}
static unsigned word(unsigned a)
{
    static unsigned n;
    if (a & 3)
        abort();
    n++;
    if (!(n & 3))
    {
        t++;
        step();
    }
    if (fault == 16 && n > 30000 && n < 34000)
        t += 4; /* a burst of interrupts during one read */
    unsigned lo = pixel(a);
    return lo | pixel(a + 2) << 16;
}
#define PIXEL word
#include "../batch.c"
/* Only populate fields inspected by the probe and the simulated driver. */
static void seed_firmware(void)
{
    for (int bank = -1; bank < 9; bank++)
    {
        uint32_t *list = stock + (bank < 0 ? 0xb24 : 0x1e8c + 196 * bank) / 4;
        unsigned n = 0;
        for (unsigned reg = 0x6e; reg <= 0x74; reg += 2)
        {
            if (bank >= 0 && reg != 0x70 && reg != 0x74)
                continue;
            unsigned left = reg == 0x74 ? 1320 : 1668;
            unsigned right = reg == 0x74 ? 5424 : 3012;
            list[n++] = reg << 22 | enc(left, 0);
            list[n++] = (reg + 1) << 22 | enc(right, 1);
        }
        list[n++] = 0x76u << 22 | 0xff;
        if (bank < 0)
            list[n++] = 0x51u << 22 | (0x2000 + 1444 / 2 - 1);
        if (bank >= 0)
            for (unsigned i = 0; i < n; i++)
                list[i] = halves(list[i]);
    }

    for (unsigned i = 0; i < 12; i++)
        W32(GROUP + 4 * i) = group_word(i, WSTOCK);
    W32(LISTP) = W32(LISTP + 4) = LIST;
    W32(0x12fc4) = 1;
    W32(0xfe5a3bb8) = 0x12f38;
    W32(LIST + 48) = ~0u;
    W32(VSTATE + 0x3c) = 0x7e21414c;
    W32(VSTATE + 0x40) = 3;
    W32(WTABLE + 0x18) = 0xfe20b9ad;
    W32(WTABLE + 0x30) = 0xfe20bbf3;
    W32(0xfee307f0) = WSTOCK;
    W32(0xfee307f4) = WROWS;

    W32(0xfee2e010) = 0xd0006000;
    W32(0xfee2e014) = 1;
    W32(0xfee2e018) = 0xd0006804;
    W32(0xfee2e01c) = 0x04530000 | (WSTOCK / 4 + 2);
    W32(0xfee2e020) = ~0u;
    for (unsigned i = 0; i < 4; i++)
    {
        W32(0xfee2dd60 + 8 * i) = 0xd0006824 + 4 * i;
        W32(0xfee2dd64 + 8 * i) = WSTOCK / 4 + 10;
    }
    W32(0xfee2dd58) = 0xd0006004;
    W32(0xfee2dd5c) = 1;
    W32(0xfee2dd80) = ~0u;
    for (unsigned i = 0; i < 5; i++)
    {
        W32(LIST + 8 * i) = 0xd0007000 + 4 * i;
        W32(LIST + 8 * i + 4) = i;
    }
    W32(LIST + 40) = 0xd0006010;
    W32(LIST + 44) = 1443;
    W32(0xfee2e020) = 0xd0006008;
    W32(0xfee2e024) = 1443 * 0x10001u;
    W32(0xfee2e028) = 0xd000600c;
    W32(0xfee2e02c) = 1443 * 0x10001u;
    W32(0xfee2e030) = ~0u;

    unsigned matrices[] = {0x01ac0000, 0xfeb61934};
    for (unsigned j = 0; j < 2; j++)
    {
        unsigned matrix = matrices[j];
        W32(matrix + 34 * 8) = 5;
        W32(matrix + 34 * 8 + 4) = WEVF;
        W32(matrix + 33 * 8 + 4) = 0xfe0fdeb9;
        for (unsigned i = 53; i <= 66; i++)
        {
            if (i >= 57 && i <= 62)
                continue;
            W32(matrix + i * 8) = i < 57 ? i - 50 : i - 60;
            W32(matrix + i * 8 + 4) = i < 57 ? 0xfe0fdd71 : 0xfe0fde19;
        }
    }
}

int main(int argc, char **argv)
{
    if (argc != 2)
        return 9;
    mem = mmap(0, 1ull << 32, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE,
               -1, 0);
    if (mem == MAP_FAILED)
        return 9;
    fault = atoi(argv[1]);
    seed_firmware();
    uint8_t *code = mmap((void *)0xfe20b000ul, 4096, 7,
                         MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (code != (void *)0xfe20b000ul)
        return 9;
    stub(0xfe20b9ad, canon_driver);
    stub(0xfe20bbf3, canon_request);
    if (mmap((void *)0xfe0fe000ul, 4096, 7, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1,
             0) != (void *)0xfe0fe000ul)
        return 9;
    stub(0xfe0fe6e7, canon_evf);
    if (mmap((void *)0xfe0fd000ul, 4096, 7, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1,
             0) != (void *)0xfe0fd000ul)
        return 9;
    if (mmap((void *)0x1e6000ul, 4096, 7, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1,
             0) != (void *)0x1e6000ul)
        return 9;
    stub(MLEVF, ml_evf);
    W32(MLEVF + 31) = fault == 18 ? 0 : 0xfe0fdd71;
    stub(0xfe0fdd71, canon_vbuf);
    stub(0xfe0fde19, canon_vbuf);
    W32(0x7c2c) = 0x00a5e260;
    W32(0x00a5e270) = 0x01ac0000;
    W32(0x00a5e274) = 21;
    W32(0x00a5e278) = 10;
    for (int i = 53; i < 57; i++)
        W32(0x01ac0000 + 8 * i + 4) = MLEVF;
    if (fault == 17)
        W32(0x01ac0000 + 55 * 8 + 4) = 0xfe0fdd71;
    if (fault == 9)
        W32(0x01ac0000 + 33 * 8 + 4) = 0xfe0ff265;
    W32(0x47c00) = 0x02b50058;
    W32(0xed2c) = 9;
    {
        uint16_t *q = (uint16_t *)(mem + 0x7e21414cu);
        for (int r = 0; r < 19; r++)
            for (int i = 0; i < 12; i++)
            {
                q[12 * r + i] = 1600 + r;
                q[12 * r + i + 0x390] = q[12 * r + i + 0x474] = 1210;
                q[12 * r + i + 0x1c8] = 650;
                q[12 * r + i + 0x2ac] = 1500;
            }
        q[63] = 1385;
        q[63 + 0x390] = q[63 + 0x474] = 1444;
        q[63 + 0x1c8] = 1110;
        q[63 + 0x2ac] = 1340;
    }
    W32(0x47c2c) = 3;
    W32(0x47bf0) = 1385;
    W32(0x47bf4) = fault == 13 ? 1443 : 1444;
    if (fault == 14)
        W32(0x1314c + 4) = 1;
    if (fault == 15)
        W32(0x47c00) = 0x05500058;
    W32(0x842c) = 0xfede36e4;
    W32(0x1362c) = 11;
    W32(0x13664) = 2214;
    W32(0x9fe8) = SHW;
    W32(0x1365c) = 2214;
    W32(0x1367c) = PEPPER;
    W32(0x13680) = 0x406ac300;
    W32(0x1368c) = 0x406ac4a0;
    W32(0x13610) = 0x406ac600;
    W32(0x406ac600) = PEPPER;
    W32(0x13620) = 0x406abfe0;
    W32(0x12f64) = 0x7e12307c;
    AF0 = 1668;
    AF1 = 3012;
    W32(0x13608) = 1;
    scan();
    if (fault == 7)
        W32(0x13658) = 4249;
    for (unsigned i = 0; i < ROWS; i++)
    {
        uint32_t r[4];
        rawprobe_run(r);
        fwrite(r, 4, 4, stdout);
    }
    fprintf(stderr, "fault %u cycles %u pinned %u freed %u", fault, cycles, pinned, freed);
    if (W32(0x01ac0000 + 34 * 8 + 4) != 0xfe0fe6e7 && !(pinned && dead))
        return 8;
    if (W32(0x12f98) != 0xfee2e778 || W32(0xed24 + 0x3c) != 0x7e21414cu ||
        W32(0x12f64) != 0x7e12307c)
        return 10;
    if (fault != 14)
        for (int i = 0; i < 12; i++)
            if (W32(0x13144 + 4 * i) != group_word(i, WSTOCK))
                return 10;
    if (!pinned)
        for (int i = 53; i < 57; i++)
            if (W32(0x01ac0000 + 8 * i + 4) != (fault == 17 && i == 55 ? 0xfe0fdd71 : MLEVF))
                return 10;
    if (rawprobe_can_unload() == !!pinned)
        return 11;
    if (stale && !pinned)
        return 12; /* frames ran on the long row after the width-list hook was released */
    if (other_seen)
        return 13;
    if (pinned && !(dead && !freed && paused == 0))
        return 7;
    if (pinned && (fault == 1 || fault == 11 || fault == 12))
    { /* Canon restarts Live View before the power cycle: the hooks are still in place */
        dead = 0;
        PauseLiveView();
        ResumeLiveView();
        return dead ? 14 : 0;
    }
    if (pinned)
        return 0;
    if (W32(0x842c) != 0xfede36e4 || CMOS != 0x7e12307c || AF1 - AF0 != 1344 || raw || paused ||
        wwiden || W32(0x13658) != (fault == 7 ? 4249 : 4248))
        return 3;
    if (block && !freed)
        return 4;
    return 0;
}
