/* 5D4 1.3.3. Channel 8 takes the whole 5680-column sensor row (tap 16, Canon's lv_set_raw_wp
 * argument 0) instead of the 4248-column FIFO output (tap 8). FIFO, Pepper lists and preview stay
 * stock. Two entries of a RAM copy of the Bayer driver table (842C) are replaced: +18 SetDriver
 * FE20B9AC: select tap 16 with Canon's own sizes for it, just before Canon submits them. +30
 * request   FE20BBF2: every destination in +7C becomes the owned grant, in the same bank as Canon's
 * buffer. Every LV restart clears 842C (FE13FA06) and stores Canon's table again (FE13FA1A,
 * FE1C23D2), so row_catch runs at the entry of the Evf handler that calls SetDriver. Tap 16 is
 * never selected anywhere else: at 9940 bytes a row it would run 5.5 MB past Canon's fixed buffer
 * 06201988. */
#ifndef WIDE_D
#define WIDE_D 120
#endif
#ifndef W32
#define W32(a) (*(volatile uint32_t *)(uintptr_t)(a))
#endif
#ifndef WIDE_SYNC
#define WIDE_SYNC() __asm__ volatile("dsb sy" ::: "memory")
#endif
#ifndef WIDE_LOCK
#define WIDE_LOCK() cli()
#define WIDE_UNLOCK(x) sei(x)
#endif
#define WSLOT 0x842cu
#define WTABLE 0xfede36e4u
#define WFIXED 0x46201988u
enum
{
    WSTOCK = 5680,
    WLONG = 144 + 4104 + 2 * WIDE_D + 88 + 1344,
    WROWS = 2214,
    WBYTES = WLONG * 14 / 8 * WROWS
};
static volatile uint32_t wrow = WSTOCK; /* row length for the next start: 5680 or WLONG */
static uint32_t wtable[18];
static volatile uint32_t wgrant, wwiden, winstalls, wrefused, wredirect, wother, wlast;
static uint32_t wide_ptr(uint32_t a)
{
    return a >= 0x40004000 && a < 0x5ffff000 && !(a & 3);
}
/* All checks before the first write. Anything unexpected leaves Canon's 4248 layout in place. */
static int wide_install(void)
{
    if (W32(0x1362c) != 11 || W32(0x13658) != 4248 || W32(0x1365c) != 2214 ||
        W32(0x13660) != 4248 || W32(0x13664) != 2214 || W32(0x56a34) != 8 || W32(0x56a38) ||
        W32(0x56a3c) != 4248 || W32(0x56a40) != 2213 || W32(0x136bc) || W32(0xfee307f0) != WSTOCK ||
        W32(0xfee307f4) != WROWS)
        return 0;
    W32(0x56a34) = 16;
    W32(0x13660) = W32(0x56a3c) = wrow;
    W32(0x56a40) = WROWS;
    WIDE_SYNC();
    return 1;
}
/* Only while LV is paused. Without this a missed hook could offer Canon's short buffer at the long
 * pitch. */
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
    /* Only Canon's fixed RAW buffer moves. Any other destination may be larger than the grant. */
    uint32_t saved = p[0x7c / 4], grant = wgrant, moved = saved == WFIXED;
    if (moved)
    {
        p[0x7c / 4] = grant;
        wredirect++;
    }
    else if (saved)
        wother++;
    int r = ((int (*)(void *))(uintptr_t)W32(WTABLE + 0x30))(arg);
    uint32_t c = W32(0x13620);
    if (wide_ptr(c))
        wlast = W32(c + 0x110);
    if (moved)
        p[0x7c / 4] = saved;
    return r;
}
static int wide_prepare(uint32_t grant)
{
    if (W32(WTABLE + 0x18) != 0xfe20b9ad || W32(WTABLE + 0x30) != 0xfe20bbf3 || (grant & 63) ||
        grant < 0x40010000 || grant + WBYTES > 0x5ff00000)
        return 0;
    for (unsigned i = 0; i < 18; i++)
        wtable[i] = W32(WTABLE + 4 * i);
    wtable[6] = (uint32_t)(uintptr_t)wide_driver;
    wtable[12] = (uint32_t)(uintptr_t)wide_request;
    wgrant = grant;
    return 1;
}
static int wide_hook(void)
{
    uint32_t irq = WIDE_LOCK();
    int ok = W32(WSLOT) == WTABLE;
    if (ok)
        W32(WSLOT) = (uint32_t)(uintptr_t)wtable;
    WIDE_UNLOCK(irq);
    return ok;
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
/* FE0FE6E6 (Evf input 3, state 4) reaches SetDriver through FE14AEE8. Canon's task calls matrix
 * entries directly, and ML keeps the Evf object on a RAM copy of matrix FEB61934. Entry 34 is
 * wrapped there. */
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
    int ok = W32(WSLOT) == (uint32_t)(uintptr_t)wtable && W32(0x56a34) == 8 &&
             W32(0x56a3c) == 4248 && !wwiden;
    if (ok)
        W32(WSLOT) = WTABLE;
    WIDE_UNLOCK(irq);
    return ok;
}
