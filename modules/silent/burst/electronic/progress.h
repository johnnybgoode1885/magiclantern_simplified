/* The Live View image breaks up with long rows. Cover it with the ML layer,
 * then restore the saved pixels. Capture can continue if the layer is unavailable. */
static uint32_t *cover_keep, cover_at;
static uint32_t *cover_layer(void)
{
    uint32_t *l = rgb_vram_info ? rgb_vram_info->bitmap_data : 0;
    return !l || rgb_vram_info->signature != 0x5652414d || ((uintptr_t)l & 3) ? 0 : l;
}
/* The count in the middle of the black, 3 x 5 dots a digit. Only black and white, and cover_check() leaves
 * its place out. */
enum
{
    NBX = 136,
    NBY = 200,
    NBW = 448,
    NBH = 80,
    NDOT = 16
};
static volatile uint32_t nshow; /* saved<<16 | wanted, 0 nothing */
static uint32_t nshown;
static void night_digits(uint32_t *l)
{
    static const uint16_t font[11] = {0x7b6f, 0x2c97, 0x73e7, 0x73cf, 0x5bc9, 0x79cf,
                                      0x79ef, 0x7252, 0x7bef, 0x7bcf, 0x12a4};
    char s[12];
    nshown = nshow;
    if (!nshown)
        return;
    snprintf(s, sizeof(s), "%d/%d", (int)(nshown >> 16), (int)(nshown & 0xffff));
    unsigned n = strlen(s), x0 = NBX + (NBW - n * 4 * NDOT) / 2;
    if (n > 7)
        return;
    for (unsigned i = 0; i < n; i++)
    {
        unsigned f = font[s[i] == '/' ? 10 : s[i] - '0'];
        for (unsigned y = 0; y < NBH; y++)
            for (unsigned x = 0; x < 3 * NDOT; x++)
                if (f >> (14 - (y / NDOT * 3 + x / NDOT)) & 1)
                    l[(30 + NBY + y) * LAYER + 120 + x0 + i * 4 * NDOT + x] = 0xffffffffu;
    }
}
static int cover_paint(int first)
{
    uint32_t *l = cover_layer();
    if (!l || !show_take())
        return 0;
    for (unsigned y = 0; y < 480; y++)
    {
        uint32_t *o = l + (30 + y) * LAYER + 120;
        if (first)
            memcpy(cover_keep + y * 720, o, 720 * 4);
        for (unsigned x = 0; x < 720; x++)
            o[x] = 0xff000000u;
    }
    night_digits(l);
    show_flush(l);
    give_semaphore(winsys_sem);
    COMPOSE();
    ReleaseRecursiveLock(bmp_lock);
    show_head[0]++;
    return 1;
}
static void cover_on(void)
{
    uint32_t *l = cover_layer();
    show_head[4] = (uint32_t)(uintptr_t)l;
    /* Keep the allocation site ID used by ML memory diagnostics. */
#line 54 "burst/electronic/cover.h"
    if (!l || cover_keep || !(cover_keep = fio_malloc(720 * 480 * 4)))
        return;
    for (unsigned i = 0; i < 10 && !show_head[6]; i++)
        show_head[6] = cover_paint(1);
    if (!show_head[6])
    {
        fio_free(cover_keep);
        cover_keep = 0;
    }
    cover_at = us();
}
/* Check 64 pixels outside the counter every 20 ms and repaint if necessary. */
#define COVER_US 20000
static void cover_check(void)
{
    if (!cover_keep || us() - cover_at < COVER_US)
        return;
    cover_at = us();
    uint32_t *l = cover_layer();
    if (!l)
        return;
    if (nshow != nshown)
    {
        cover_paint(0);
        return;
    }
    for (unsigned i = 0; i < 64; i++)
        if (!(i * 7 + i % 8 * 3 >= NBY && i * 7 + i % 8 * 3 < NBY + NBH && (i * 97 + 11) % 720 >= NBX &&
              (i * 97 + 11) % 720 < NBX + NBW) &&
            l[(30 + i * 7 + i % 8 * 3) * LAYER + 120 + (i * 97 + 11) % 720] != 0xff000000u)
        {
            show_head[cover_paint(0) ? 2 : 1]++;
            return;
        }
}
static void cover_off(void)
{
    if (!cover_keep)
        return;
    for (unsigned t = 0; t < 40 && !show_head[7]; t++)
    {
        uint32_t *l = cover_layer();
        if (!l || !show_take())
        {
            msleep(20);
            continue;
        }
        for (unsigned y = 0; y < 480; y++)
            memcpy(l + (30 + y) * LAYER + 120, cover_keep + y * 720, 720 * 4);
        show_flush(l);
        give_semaphore(winsys_sem);
        COMPOSE();
        ReleaseRecursiveLock(bmp_lock);
        show_head[7] = 1;
    }
    fio_free(cover_keep);
    cover_keep = 0;
    redraw();
}
static void cover_wait(unsigned ms)
{
    for (; ms; ms -= ms < 10 ? ms : 10)
    {
        msleep(ms < 10 ? ms : 10);
        cover_check();
    }
}
