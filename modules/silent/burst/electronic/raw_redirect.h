/* The 5D4 RAW driver takes its row size and destination from separate callbacks.
 * Hook both in a RAM copy before selecting tap 16. A full row would overflow
 * the fixed Live View buffer. Canon reinstalls its table on every restart. */
#define W32(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define WIDE_SYNC() __asm__ volatile("dsb sy" ::: "memory")
#define WIDE_LOCK() cli()
#define WIDE_UNLOCK(x) sei(x)
#define WSLOT 0x842cu
#define WTABLE 0xfede36e4u
#define WFIXED 0x46201988u
enum
{
    WSTOCK = 5680,
    WLONG = 144 + 4104 + 2 * WIDE_D + 88,
    WROWS = 2214,
    TROWS_ = WROWS + RX,

    /* Only stock rows fit in the fallback allocation. */
    WALLOC = WSTOCK * WROWS / 8 * 14
};

/* 2304 more rows: window 2E..8EA inside photo Live View's 27..8F1, 2259 row pairs. */
_Static_assert(RX == 2304 && WLONG == 6928, "whole sensor");
static volatile uint32_t wrow = WSTOCK; /* row length for the next start: 5680 or WLONG */
static uint32_t wtable[18];
enum
{
    CMAX = 40
};
static uint32_t cfr[2][CMAX], cnum[2];
static volatile uint32_t clip_on, cnext[2], ccount;
enum
{
    RQ = 64
};
static volatile uint32_t rwhen, rgranted, rdropped, rbusy[2][CMAX];
static uint32_t rq[RQ][4];
static volatile uint32_t nlimit; /* no frame is asked for beyond this many */

/* Shift the end of the recording window to match the longer frame. */
enum
{
    FPIT = WLONG * 14 / 8,
    FBYTES = FPIT * TROWS_
};
static volatile uint32_t chead, cheads,
    cmeas; /* 1: long times, 2: Canon's times, to set at the next hook; times set; place to measure */
static uint32_t cphi[3];
static volatile uint32_t cphis;
static volatile uint32_t wsupp, wleak, wtall,
    wleakat; /* requests kept from writing, writes that happened all the same, tall requests seen, address of
                such a write */
static volatile uint32_t wgrant, wwiden, winstalls, wrefused, wredirect, wother, wlast;
static uint32_t wide_ptr(uint32_t a)
{
    return a >= 0x40004000 && a < 0x5ffff000 && !(a & 3);
}
/* All checks before the first write. Anything unexpected leaves Canon's 4248 layout in place. */
static int wide_install(void)
{
    if (W32(0x1362c) != 11 || W32(0x13658) != 4248 || W32(0x1365c) != 2214 || W32(0x13660) != 4248 ||
        W32(0x13664) != 2214 || W32(0x56a34) != 8 || W32(0x56a38) || W32(0x56a3c) != 4248 ||
        W32(0x56a40) != 2213 || W32(0x136bc) || W32(0xfee307f0) != WSTOCK || W32(0xfee307f4) != WROWS)
        return 0;
    /* Canon's size derivation sets 13650 to 1 for every RAW selector (FE20C330, file 20C330). With 0 its
     * request function takes the address from +74 instead of +7C and asserts where it would skip (FE20BE3C to
     * FE20BE8C). */
    if (W32(0x13650) != 1)
        return 0;
    W32(0x56a34) = 16;
    W32(0x13660) = W32(0x56a3c) = wrow;
    W32(0x56a40) = wrow == WLONG ? TROWS_ : WROWS; /* Leave the reported Live View height unchanged. */
    WIDE_SYNC();
    return 1;
}
/* Only while LV is paused. Without this a missed hook could offer Canon's short buffer at the long pitch. */
static void row_stock(void)
{
    if (W32(0x56a34) != 16)
        return;
    W32(0x56a34) = 8;
    W32(0x13660) = W32(0x56a3c) = 4248;
    W32(0x56a40) = 2213;
    WIDE_SYNC();
}
static uint32_t wide_driver(void)
{
    if (wwiden && !W32(0x13608))
    {
        if (wide_install())
            winstalls++;
        else
            wrefused++;
    }
    return ((uint32_t (*)(void))(uintptr_t)W32(WTABLE + 0x18))();
}
static int wide_request(void *arg)
{
    volatile uint32_t *p = arg;
    uint32_t saved = p[0x7c / 4], grant = wgrant;
    unsigned kept = 0;
    if (saved)
    {
        /* The driver writes when bit 29 differs between the two addresses.
         * Match the bits to skip a request without a free slot. Verify that
         * Canon stored a null destination before trusting that skip. */
        if (W32(0x56a3c) * 14 / 8 * W32(0x56a40) > WALLOC)
        {
            unsigned h = p[0x70 / 4] >> 29 & 1 ? 0 : 1;
            wtall++;
            /* Every free place of the half that Canon's rule wants gets the next frame. Without one, or
             * before and after the recording, the request skips. */
            unsigned k = cnum[h];
            if (p[0x70 / 4])
                rwhen = (uint32_t)get_us_clock();
            if (clip_on && p[0x70 / 4] && rgranted < nlimit)
            {
                for (k = 0; k < cnum[h] && rbusy[h][(cnext[h] + k) % cnum[h]];)
                    k++;
                if (k == cnum[h])
                    rdropped++;
            }
            if (k < cnum[h])
            {
                k = (cnext[h] + k) % cnum[h];
                cnext[h] = k + 1;
                rbusy[h][k] = 1;
                uint32_t *q = rq[rgranted % RQ];
                q[0] = grant = cfr[h][k];
                q[1] = rwhen;
                q[2] = h << 8 | k;
                q[3] = W32(0x47c00);
                __asm__ volatile("" ::: "memory");
                rgranted++;
            }
            else
            {
                grant = (saved & ~0x20000000u) | (p[0x70 / 4] & 0x20000000u);
                kept = 1;
                wsupp++;
            }
        }
        p[0x7c / 4] = grant;
        wredirect++;
        if (saved != WFIXED)
            wother++;
    }
    int r = ((int (*)(void *))(uintptr_t)W32(WTABLE + 0x30))(arg);
    uint32_t c = W32(0x13620);
    if (wide_ptr(c))
        wlast = W32(c + 0x110);
    if (kept && wide_ptr(c) && wlast)
    {
        wleak++;
        wleakat = wlast;
    }
    if (saved)
        p[0x7c / 4] = saved;
    return r;
}
static int wide_prepare(uint32_t grant)
{
    if (W32(WTABLE + 0x18) != 0xfe20b9ad || W32(WTABLE + 0x30) != 0xfe20bbf3 || (grant & 63) ||
        grant < 0x40010000 || grant + WALLOC > 0x5ff00000)
        return 0;
    for (unsigned i = 0; i < 18; i++)
        wtable[i] = W32(WTABLE + 4 * i);
    wtable[6] = (uint32_t)(uintptr_t)wide_driver;
    wtable[12] = (uint32_t)(uintptr_t)wide_request;
    wgrant = grant;
    return 1;
}
static volatile uint32_t wcaught, wcalls, winside;
/* Canon has selected the 4K scan again, and has not submitted it yet. */
static int wide_catch(void)
{
    uint32_t irq = WIDE_LOCK();
    int ok = W32(WSLOT) == WTABLE && !W32(0x13608) && W32(0x1362c) == 11 && W32(0x56a34) == 8 &&
             W32(0x56a3c) == 4248;
    if (ok)
    {
        W32(WSLOT) = (uint32_t)(uintptr_t)wtable;
        wcaught++;
    }
    WIDE_UNLOCK(irq);
    return ok;
}
/* FE0FE6E6 (Evf input 3, state 4) reaches SetDriver through FE14AEE8. Canon's task calls matrix entries
 * directly, and ML keeps the Evf object on a RAM copy of matrix FEB61934. Entry 34 is wrapped there. */
#define WEVF 0xfe0fe6e7u
static uint32_t wcell;
static uint32_t wide_evf(uint32_t x, uint32_t z, uint32_t t)
{
    winside++;
    wcalls++;
    wide_catch();
    uint32_t r = ((uint32_t (*)(uint32_t, uint32_t, uint32_t))(uintptr_t)WEVF)(x, z, t);
    winside--;
    return r;
}
static int wide_evf_set(void)
{
    uint32_t o = W32(0x7c2c);
    if (o < 0x4000 || o > 0x1ffffe00 || (o & 3) || W32(o + 0x14) != 21 || W32(o + 0x18) != 10)
        return 0;
    uint32_t m = W32(o + 0x10), c = m + 34 * 8 + 4;
    if (m < 0x4000 || m > 0x7ff00000 || (m & 3) || W32(c) != WEVF || W32(c - 4) != 5 ||
        W32(m + 53 * 8) != 3 || W32(m + 33 * 8 + 4) != 0xfe0fdeb9)
        return 0;
    uint32_t irq = WIDE_LOCK();
    W32(c) = (uint32_t)(uintptr_t)wide_evf;
    WIDE_UNLOCK(irq);
    wcell = c;
    return 1;
}
/* Put Canon's entry back and wait until no call is inside this module. */
static int wide_evf_clear(void)
{
    if (!wcell)
        return 1;
    if (W32(wcell) != (uint32_t)(uintptr_t)wide_evf)
        return 0;
    W32(wcell) = WEVF;
    for (unsigned i = 0; i < 100; i++)
    {
        msleep(10);
        if (!winside)
            return 1;
    }
    return 0;
}
/* Canon normally removed the hook already. Otherwise only at a verified 4248 layout. */
static int wide_unhook(void)
{
    uint32_t irq = WIDE_LOCK();
    if (W32(WSLOT) == WTABLE)
    {
        WIDE_UNLOCK(irq);
        return 1;
    }
    int ok =
        W32(WSLOT) == (uint32_t)(uintptr_t)wtable && W32(0x56a34) == 8 && W32(0x56a3c) == 4248 && !wwiden;
    if (ok)
        W32(WSLOT) = WTABLE;
    WIDE_UNLOCK(irq);
    return ok;
}
