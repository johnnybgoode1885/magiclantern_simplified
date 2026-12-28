/* Sensor and frame timing for 6928 columns at 50 MHz. */
#define LTIME 0x47bf0u /* Live periods, clocks, readout end and power-save end */
#define VSTATE                                                                                               \
    0xed24u /* Canon's sensor drive state: +8 start counter, +30 alternate table, +3C timing table */
#define LISTP 0x12f98u /* +10/+14 of 12F88: list sent right after Canon's TG head list */
#define LIST 0xfee2e778u
#define GROUP 0x13144u /* D0007888..98 group of readout type 2 */
#define CLOCKS_US(n) ((n) / 50)
enum
{
    LROW = WLONG,
    LCLK = LROW / 4 + 16,
    LVS = 2400
}; /* 83.904 ms per frame */
/* The longer frame exceeds the 25p clock budget. Disable lip sync while paused
 * to avoid a timing assertion, and restore it once stock timing is active. */
#define LIPS 0x13774u
#define LHC ((384 * 64 - LROW + 63) / 64)
_Static_assert(LROW % 16 == 0 && LCLK % 4 == 0 && LVS > 1107 + RX / 2 + 50, "row step");
static uint32_t llist[2 * 11], lfix[2 * 7];
static uint16_t ltable[2048];
static uint16_t stable[2048]; /* alternate table reserved by the frame hook */
static volatile uint32_t lswap, lswaps, lstamps;
static uint32_t lstamp[64], lreg[64][2]; /* hook times; with each the writer's state and position */
static uint32_t ltab,
    lcell[4]; /* stock table pointer; periods|clocks, readout end|PSAVE end, rows patched, lines */
static volatile uint32_t lactive, lfixed, linside, lmode;
/* Canon's engine sync timers (ESyncControl.c), set in microseconds after the frame start as Canon does at
 * FE3572AC to FE3572BE (+3572AC): FE564F4C (+564F4C) SetterWait for timer 12, FE564CB4 (+564CB4) Timing1 and
 * Timing2, FE564A9C (+564A9C) P0Wait. Limit 161168. */
#define ESYNC(set, cart)                                                                                     \
    do                                                                                                       \
    {                                                                                                        \
        ((void (*)(uint32_t, uint32_t))0xfe564f4du)(12, (set));                                              \
        ((void (*)(uint32_t, uint32_t))0xfe564cb5u)(0, (cart));                                              \
        ((void (*)(uint32_t))0xfe564a9du)(cart);                                                             \
    } while (0)
#define ENGIO(p) ((void (*)(const void *))0xfe4e6589u)(p)
/* Canon's blocking sensor sender FE4C9856 (words reg<<22|value, ~0 ends), under the semaphore Canon holds
 * around it: [12F40], ready flag [12F48]. */
static int SENSOR(const uint32_t *l)
{
    uint32_t s = W32(0x12f40);
    ((int (*)(uint32_t, uint32_t))0xfe4351fcu)(s, 0);
    int ok = W32(0x12f48) == 1;
    if (ok)
        ((void (*)(const void *))0xfe4c9857u)(l);
    ((int (*)(uint32_t))0xfe4351b4u)(s);
    return ok;
}
static uint32_t lsens[10];
static volatile uint32_t lpend, lsent;
#include "../../../../src/row_group_5d4.h"
static uint32_t gnew(unsigned i) { return group_word(i, LROW); }
/* Read and check everything. Nothing of Canon's is written here. */
static unsigned long_prepare(void)
{
    if (W32(LISTP) != LIST || W32(LISTP + 4) != LIST || W32(0x12fc4) != 1 || W32(LIST + 48) != ~0u)
        return 40;
    for (unsigned i = 0; i < 12; i++)
        if (W32(GROUP + 4 * i) != group_word(i, 5680))
            return 41;
    if (W32(0xfee2e018) != 0xd0006804 || W32(0xfee2e01c) != ((1107u << 16) | (5680 / 4 + 2)) || W32(0xfee2dd60) != 0xd0006824 ||
        W32(0xfee2dd64) != (5680 / 4 + 10))
        return 42;
    if (W32(LIPS) != 50 || W32(LIPS + 4) != 1 || W32(LIPS + 0x18) != 1 || W32(LIPS + 0x1c + 12) != 25 ||
        W32(LIPS + 0x4c + 12) != 1000000)
        return 48;
    ltab = W32(VSTATE + 0x3c);
    if ((ltab & 3) || ltab < 0x4000 || ltab > 0x7ffff000 || W32(VSTATE + 0x30) || W32(VSTATE + 0x40) != 3)
        return 43;
    for (unsigned i = 0; i < 1024; i++)
        ((uint32_t *)ltable)[i] = W32(ltab + 4 * i);
    /* 19 mode rows of 12 rates. Column 3 is 25p. +390 readout end, +558 PSAVE end, +720 clocks, +8E8 clocks
     * again for the lip-sync correction FE5A5634, which adds periods until the frame lasts 1/25 s at that
     * line time. */
    unsigned hit = 0;
    for (unsigned r = 0; r < 19; r++)
    {
        uint16_t *c = ltable + 12 * r + 3;
        if (c[0] != 1385 || c[0x390] != 1444)
            continue;
        if (hit++ && (lcell[1] != ((uint32_t)c[0x1c8] << 16 | c[0x2ac])))
            return 44;
        lcell[0] = (uint32_t)c[0] << 16 | c[0x390];
        lcell[1] = (uint32_t)c[0x1c8] << 16 | c[0x2ac];
        if (c[0x2ac] > c[0] || c[0x2ac] <= c[0x1c8] + (1385 - LVS) + RX / 2)
            return 45;
        if (c[0x474] != 1444)
            return 44;
        c[0] = LVS;
        c[0x390] = c[0x474] = LCLK;
        c[0x2ac] -= 1385 - LVS;
        c[0x1c8] += RX / 2;
    }
    lcell[2] = hit;
    if (!hit || W32(0x47bf0) != 1385 || W32(0x47bf4) != 1444)
        return 46;
    lcell[3] = W32(0x47c00);
    if ((lcell[3] >> 16) > LVS - 49)
        return 47; /* shutter too slow for the shorter line count */
    for (unsigned i = 0; i < 12; i++)
        llist[i] = W32(LIST + 4 * i);
    static const uint32_t tail[10] = {0xd0006804, (1107u + RX / 2) << 16 | (LROW / 4 + 2),
                                      0xd0006008, (LCLK - 1) * 0x10001u,
                                      0xd000600c, (LCLK - 1) * 0x10001u,
                                      0xd0006010, LCLK - 1,
                                      ~0u,        ~0u};
    for (unsigned i = 0; i < 10; i++)
        llist[12 + i] = tail[i];
    /* Same shape as Canon's list FEE2DD58. */
    lfix[0] = 0xd0006004;
    lfix[1] = 1;
    for (unsigned i = 0; i < 4; i++)
    {
        lfix[2 + 2 * i] = 0xd0006824 + 4 * i;
        lfix[3 + 2 * i] = LROW / 4 + 10;
    }
    lfix[10] = 0xd0006000;
    lfix[11] = 1;
    lfix[12] = lfix[13] = ~0u;
    return 0;
}
/* Both only while Live View is paused. */
static void long_set(void)
{
    uint32_t irq = WIDE_LOCK();
    W32(LISTP) = W32(LISTP + 4) = (uint32_t)(uintptr_t)llist;
    for (unsigned i = 1; i < 10; i += 2)
        W32(GROUP + 4 * i) = gnew(i);
    W32(VSTATE + 0x3c) = (uint32_t)(uintptr_t)ltable;
    W32(LIPS + 0x18) = 0;
    lactive = 1;
    WIDE_SYNC();
    WIDE_UNLOCK(irq);
}
static void long_clear(void)
{
    uint32_t irq = WIDE_LOCK();
    lactive = 0;
    W32(LISTP) = W32(LISTP + 4) = LIST;
    for (unsigned i = 1; i < 10; i += 2)
        W32(GROUP + 4 * i) = group_word(i, 5680);
    if (W32(VSTATE + 0x3c) == (uint32_t)(uintptr_t)ltable)
        W32(VSTATE + 0x3c) = ltab;
    WIDE_SYNC();
    WIDE_UNLOCK(irq);
}
/* The switch stays 0 through the start back to Canon's mode, in case that start still sees our last values,
 * and goes back to 1 once Canon's timing is live again. Canon's function skipped its sum at that start, so no
 * periods are added until the next start: 39.9988 ms a frame. */
static int lip_back(void)
{
    if (W32(LIPS + 0x18) == 1)
        return 1;
    if (W32(LIPS + 0x18) || lactive || W32(VSTATE + 0x3c) != ltab || W32(LTIME) != 1385 ||
        W32(LTIME + 4) != 1444)
        return 0;
    W32(LIPS + 0x18) = 1;
    WIDE_SYNC();
    return 1;
}
static int long_stock(void)
{
    for (unsigned i = 0; i < 12; i++)
        if (W32(GROUP + 4 * i) != group_word(i, 5680))
            return 0;
    return W32(LISTP) == LIST && W32(LISTP + 4) == LIST && W32(VSTATE + 0x3c) == ltab;
}
/* Canon's live timing 47BF0: periods, clocks, readout end, PSAVE end. FE356C04 fills it from the table at
 * VSTATE+3C again and again, FE3577B8 adds the dither and passes the periods on for every frame. FE3571D2
 * puts Canon's table pointer back at every start, so ours goes in from the frame hook, after that. */
static volatile uint32_t ltimed;
enum
{
    LLOG = 40
};
static uint32_t llog[LLOG]
                    [8]; /* time, start counter | source << 16, the four live values, 12F74, table pointer */
static unsigned llogs;
static void long_log(unsigned source)
{
    if (llogs >= LLOG)
        return;
    uint32_t *o = llog[llogs++];
    o[0] = us();
    o[1] = (W32(VSTATE + 8) & 0xffff) | source << 16;
    for (unsigned i = 0; i < 4; i++)
        o[2 + i] = W32(LTIME + 4 * i);
    o[6] = W32(0x12f74);
    o[7] = W32(VSTATE + 0x3c);
}
static void long_time(void)
{
    if (llogs < 24)
        long_log(1); /* first frames after the start, the rest from the capture task */
    if (W32(VSTATE + 0x3c) == ltab)
    {
        W32(VSTATE + 0x3c) = (uint32_t)(uintptr_t)ltable;
        WIDE_SYNC();
        ltimed++;
    }
}
/* Evf inputs 5 and 6 (FE0FDD70, FE0FDE18) reach FE3578B6. With the counter at 0 it sends Canon's width list
 * FEE2DD58 and then counts. Ours follows at once, in the same task. */
static uint32_t long_after(uint32_t f, uint32_t x, uint32_t z, uint32_t t)
{
    linside++;
    uint32_t before = W32(VSTATE + 8);
    /* Process timing changes before the frame handler reads the table. */
    if (lswap == 1)
    {
        W32(LIPS + 0x18) = 0;
        W32(VSTATE + 0x3c) = (uint32_t)(uintptr_t)stable;
        WIDE_SYNC();
        lswap = 0;
        lswaps++;
    }
    else if (lswap == 2)
    {
        W32(VSTATE + 0x3c) = ltab;
        WIDE_SYNC();
        lswap = 0;
        lswaps++;
    }
    /* Inputs 5 and 6 both reach this handler. Use input 5 for frame timing. */
    if (f != 0xfe0fde19u && lstamps < 64)
    {
        lreg[lstamps][0] = READ(0xd0026400);
        lreg[lstamps][1] = READ(0xd0026408);
        lstamp[lstamps++] = us();
    }
    if (f != 0xfe0fde19u && cmeas && cphis < 3)
    {
        uint32_t b = cmeas & 0x3fffffffu, q = READ(0xd0026408);
        if (q > b && q < b + FBYTES)
        {
            uint32_t n = (q - b) / FPIT, m = (q - b) % FPIT;
            cphi[cphis] = TROWS_ * 500 - n * 500 - m * 500 / FPIT;
            cmeas = 0;
            cphis++;
        }
    }
    uint32_t r = ((uint32_t (*)(uint32_t, uint32_t, uint32_t))(uintptr_t)f)(x, z, t);
    /* Canon sends its list at counter 0 (FE5A3D96), 1 (FE5A3F9C) and 2 or more (FE5A4256), the last two not
     * in modes 2, 4, 6, 7. */
    lmode = W32(0x47c2c);
    if (lactive && (int)before >= 0 &&
        (before == 0 || !(lmode == 2 || lmode == 4 || lmode == 6 || lmode == 7)))
    {
        ENGIO(lfix);
        lfixed++;
    }
    if (lactive && chead && f != 0xfe0fde19u)
    {
        uint32_t d = CLOCKS_US(W32(0x12f74) * W32(0x47bf4)), st = W32(0xed6c), ca = W32(0xed70);
        if (st == 39900 && ca == 39500 && d > 40000 && d < 140000)
        {
            if (chead == 1)
                ESYNC(st + d - 40000, ca + d - 40000);
            else
                ESYNC(st, ca);
            cheads++;
        }
        chead = 0;
    }
    if (lactive)
        long_time();
    /* Only service a pending sensor update in the frame task. */
    if (lactive && lpend)
    {
        if (SENSOR(lsens))
            lsent++;
        lpend = 0;
    }
    linside--;
    return r;
}
/* Magic Lantern wraps entries 53..56 (state-object.c, evf_readout_done: Canon's handler, then its frame
 * sync). Chain to what is there. While the longer row is set call Canon directly, so our list follows at
 * once. ML misses its frame sync then. */
static uint32_t levf5 = 0xfe0fdd71u;
static uint32_t long5(uint32_t x, uint32_t z, uint32_t t)
{
    return long_after(lactive ? 0xfe0fdd71u : levf5, x, z, t);
}
static uint32_t long6(uint32_t x, uint32_t z, uint32_t t)
{
    return long_after(0xfe0fde19u, x, z, t);
}
static uint32_t lmat;
static int long_evf_set(void)
{
    uint32_t o = W32(0x7c2c);
    if (o < 0x4000 || o > 0x1ffffe00 || (o & 3))
        return 0;
    uint32_t m = W32(o + 0x10);
    if (m < 0x4000 || m > 0x7ff00000 || (m & 3))
        return 0;
    for (unsigned i = 53; i <= 66; i++)
        if (i < 57 || i > 62)
            if (W32(m + 8 * i + 4) != (i < 57 ? W32(m + 53 * 8 + 4) : 0xfe0fde19u) ||
                W32(m + 8 * i) != (i < 57 ? i - 50 : i - 60))
                return 0;
    levf5 = W32(m + 53 * 8 + 4);
    if (levf5 != 0xfe0fdd71u)
    {
        unsigned own = 0;
        if (!(levf5 & 1) || levf5 < 0x4000 || levf5 > 0x1fffff00)
            return 0;
        for (uint32_t a = (levf5 + 2) & ~3u, e = a + 64; a < e; a += 4)
            own |= W32(a) == 0xfe0fdd71u;
        if (!own)
            return 0; /* not the known wrapper */
    }
    uint32_t irq = WIDE_LOCK();
    for (unsigned i = 53; i <= 66; i++)
        if (i < 57 || i > 62)
            W32(m + 8 * i + 4) = (uint32_t)(uintptr_t)(i < 57 ? long5 : long6);
    WIDE_UNLOCK(irq);
    lmat = m;
    return 1;
}
static int long_evf_clear(void)
{
    if (!lmat)
        return 1;
    for (unsigned i = 53; i <= 66; i++)
        if (i < 57 || i > 62)
        {
            if (W32(lmat + 8 * i + 4) != (uint32_t)(uintptr_t)(i < 57 ? long5 : long6))
                return 0;
            W32(lmat + 8 * i + 4) = i < 57 ? levf5 : 0xfe0fde19u;
        }
    for (unsigned i = 0; i < 100; i++)
    {
        msleep(10);
        if (!linside)
            return 1;
    }
    return 0;
}
