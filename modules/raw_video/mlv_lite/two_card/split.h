/* One RAW take on two cards. The recorder puts filled frames in, two writer tasks take the oldest one whenever their card is free.
 * A slow card holds one frame during a stall, the other card goes on. A card that fails gives its frame back to the other one.
 * Buffer states: free -> filled by the recorder -> queued -> with a writer -> free. Every change is made with interrupts off. */
#ifndef SPLIT_H
#define SPLIT_H
enum { SPLIT_MAX = 128 };
struct split_lane { FILE *file; volatile int alive, failed; uint32_t frames, max_us, part, stalls; volatile uint32_t writing; uint64_t bytes, room, inpart; };
static int part_next(int c);                        /* closes the card's file and opens the next one, 0: not possible */
static struct split
{
    uint32_t addr[SPLIT_MAX], number[SPLIT_MAX], bytes, count;
    uint8_t queue[SPLIT_MAX], spare[SPLIT_MAX];
    volatile uint32_t queued, spares;
    volatile int closing;
    struct split_lane lane[2];
} split;

static int split_get(void)                          /* a free buffer for the recorder, -1: frame lost */
{
    uint32_t irq = cli();
    int i = split.spares ? split.spare[--split.spares] : -1;
    sei(irq);
    return i;
}
static void split_put(int i, uint32_t number)       /* numbers rise by 1 over both files */
{
    uint32_t irq = cli();
    split.number[i] = number;
    split.queue[split.queued++] = i;
    sei(irq);
}
static int split_take(void)
{
    uint32_t irq = cli();
    int i = split.queued ? split.queue[0] : -1;
    if (i >= 0)
    {
        split.queued--;
        for (uint32_t k = 0; k < split.queued; k++) split.queue[k] = split.queue[k + 1];
    }
    sei(irq);
    return i;
}
static void split_back(int i)                       /* the other card writes it next */
{
    uint32_t irq = cli();
    for (uint32_t k = split.queued++; k; k--) split.queue[k] = split.queue[k - 1];
    split.queue[0] = i;
    sei(irq);
}
static void split_writer(void *arg)
{
    int c = (int)(uintptr_t)arg;
    struct split_lane *l = &split.lane[c];
    while (1)
    {
        /* Read closing first: nothing is put in after it is set. A frame can still come back from a failing card,
         * so stay until that card is done or cannot fail any more (nothing left with it). */
        int closing = split.closing;
        int i = split_take();
        if (i < 0)
        {
            if (closing && !split.lane[!c].alive) break;
            if (closing && split.spares == split.count) break;
            msleep(2);
            continue;
        }
        /* card full, or no further file: the frame goes to the other card and the take ends */
        if (l->bytes + split.bytes > l->room || (l->inpart + split.bytes > SPLIT_PART && !part_next(c)))
        {
            l->failed = 2; split_back(i); break;
        }
        uint32_t t = now();
        l->writing = split.number[i] + 1;
        int ok = FIO_WriteFile(l->file, (void *)(uintptr_t)split.addr[i], split.bytes) == (int)split.bytes;
        uint32_t took = now() - t;
        l->writing = 0;
        if (!ok) { l->failed = 1; split_back(i); break; }
        uint32_t irq = cli();
        l->frames++; l->part++; l->stalls += took > 400000;
        l->bytes += split.bytes; l->inpart += split.bytes;
        l->max_us = MAX(l->max_us, took);
        split.spare[split.spares++] = i;
        sei(irq);
    }
    l->alive = 0;
}
#endif
