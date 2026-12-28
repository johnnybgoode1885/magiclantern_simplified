enum
{
    LAYER = 960
};
struct show_marv
{
    uint32_t signature;
    uint32_t *bitmap_data;
};
extern struct show_marv *rgb_vram_info;
extern struct semaphore *winsys_sem;
extern void *bmp_lock;
extern void refreshVrmsSurface(void);
extern void redraw(void);
#define COMPOSE()                                                                                            \
    do                                                                                                       \
    {                                                                                                        \
        W32(0xfe0c) = 1;                                                                                     \
        refreshVrmsSurface();                                                                                \
    } while (0)                /* [FDE4+28] layer changed. Takes the window semaphore itself. */
/* Counter and status slots for saving, repainting and restoring the layer. */
static uint32_t show_head[12];
static int show_take(void)
{
    AcquireRecursiveLock(bmp_lock, 0);
    struct semaphore *s = winsys_sem;
    if (s && take_semaphore(s, 50) == 0)
        return 1;
    ReleaseRecursiveLock(bmp_lock);
    return 0;
}
static void show_flush(uint32_t *layer)
{
    if ((uintptr_t)layer < 0x40000000u)
        dcache_clean((uint32_t)(uintptr_t)(layer + 30 * LAYER), 480 * LAYER * 4, 0, 0);
}
