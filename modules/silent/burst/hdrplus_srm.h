#ifndef HDRPLUS_SRM_H
#define HDRPLUS_SRM_H

/* The 5D4's own buffers for RAW photos, 0x3458000 bytes each, borrowed while
 * Canon is idle. Same guards as in mlv_lite_5d4.c, where they have held clips
 * through long takes. The shutter button is locked while any is held. */
enum { SRM_BYTES = 0x3458000, SRM_MOST = 6, SRM_LEAVE = 1, SRM_WAIT = 1500 };
#define SRM_NONE 0xffffffffu
#define SRM_AT(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define SRM_CONTEXT 0x5160

static volatile uint32_t srm_block[SRM_MOST + 1][2], srm_back[SRM_MOST][2];
static int srm_locked;
static int srm_count;
static int srm_pending = -1;  /* the exact slot awaiting Canon */
static uint32_t srm_free_seen, srm_late;        /* late: given back, but Canon did not say so in time */

/* Called from Canon's resource task. */
static void srm_granted(void **to, void *buffer, uint32_t size)
{
    volatile uint32_t *slot = (volatile uint32_t *)to;
    slot[1] = size;
    slot[0] = (uint32_t)(uintptr_t)buffer;
}

static int srm_wait_for(volatile uint32_t *word)
{
    for (int ms = 0; *word == SRM_NONE; ms += 2)
    {
        if (ms > SRM_WAIT) return 0;
        msleep(2);
    }
    return 1;
}

/* Free entries in Canon's list, 0 if anything looks wrong. */
static uint32_t srm_nodes(void)
{
    static const uint8_t entry[8] = {0x2d, 0xe9, 0xfc, 0x41, 0x06, 0x46, 0x0f, 0x46};
    if (memcmp((const void *)0xfe485e12, entry, 8) || memcmp((const void *)0xfe488702, entry, 8) ||
        SRM_AT(0xfe48b3b4) != SRM_CONTEXT)
        return 0;
#define SRM_PLACE(a) ((a) >= 0x10000 && (a) < 0x4000000 && !((a) & 3))
    const uint32_t ctx = SRM_AT(SRM_CONTEXT);
    if (!SRM_PLACE(ctx) || SRM_AT(ctx + 0x264)) return 0;       /* or a request of its own waits */
    const uint32_t list = SRM_AT(ctx + 0x78), head = list + 8;
    if (!SRM_PLACE(list)) return 0;
    uint32_t n = 0;
    for (uint32_t node = SRM_AT(head + 4); node != head; node = SRM_AT(node + 4))
        if (!SRM_PLACE(node) || ++n > 64) return 0;
    return n;
#undef SRM_PLACE
}

/* Blocks in the order Canon gave them. Returns how many are held. */
static int srm_take(int want)
{
    srm_count = 0;
    srm_free_seen = srm_nodes();
    if (srm_pending >= 0 || srm_late || lens_info.job_state || !srm_free_seen) return 0;
    srm_locked = !(icu_uilock & UILOCK_SHUTTER);
    if (srm_locked) gui_uilock(icu_uilock | UILOCK_SHUTTER);
    msleep(50);
    while (srm_count < want && srm_count < SRM_MOST && srm_nodes() > SRM_LEAVE && !lens_info.job_state)
    {
        volatile uint32_t *slot = srm_block[srm_count];
        slot[0] = slot[1] = SRM_NONE;
        SRM_AllocateMemoryResourceFor1stJob(srm_granted, (void **)slot);
        if (!srm_wait_for(slot)) { srm_pending = srm_count; break; }
        srm_count++;
        if (slot[1] != SRM_BYTES) break;        /* held, so that it is given back */
    }
    return srm_count;
}

/* Clean the cache of what was written there first. */
static void srm_give(void)
{
    /* A fallback may call this twice. The pending slot does not move as
     * earlier grants are returned. Never return an earlier grant twice. */
    while (srm_count || (srm_pending >= 0 && srm_block[srm_pending][0] != SRM_NONE))
    {
        int i;
        if (srm_count)
            i = --srm_count;
        else
        {
            i = srm_pending;
            srm_pending = -1;
        }
        volatile uint32_t *back = srm_back[i];
        back[0] = SRM_NONE;
        SRM_FreeMemoryResourceFor1stJob((void *)(uintptr_t)srm_block[i][0], (int)(uintptr_t)srm_granted,
                                        (int)(uintptr_t)back);
        if (!srm_wait_for(back)) srm_late++;
    }
    if (srm_locked) gui_uilock(icu_uilock & ~UILOCK_SHUTTER);
    srm_locked = 0;
}

#endif
