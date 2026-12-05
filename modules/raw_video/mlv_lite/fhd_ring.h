/* 5D4 1080p RAW: frame slot ring shared by the capture task and the writer.
 *
 * One producer (capture task) and one consumer (session/writer task) on a
 * single-core CPU, so volatile fields are enough. Slots are filled in ring
 * order and drained FIFO, which keeps consecutive frames in consecutive
 * slots. Slots that are adjacent in memory (one SRM block carved into equal
 * strides) can then go to the card in one write.
 *
 * Each slot is [VIDF header 32][pad 32][frame]; addr[] is the frame (64-byte
 * aligned), the slot starts at addr - FHD_SLOT_PAD.
 *
 * Pure C, no DryOS calls. Suitable for host tests.
 */
#ifndef FHD_RING_H
#define FHD_RING_H

#include <stdint.h>

#define FHD_RING_MAX 96
#define FHD_SLOT_PAD 64

struct fhd_ring {
    int count;
    uint32_t addr[FHD_RING_MAX];
    uint8_t group[FHD_RING_MAX];            /* 0 = heap, 1.. = SRM block number */
    volatile uint8_t usable[FHD_RING_MAX];  /* 0 = withdrawn: capture skips it */
    volatile uint8_t busy[FHD_RING_MAX];    /* 1 = queued or being written */
    volatile uint32_t tick[FHD_RING_MAX];
    volatile int queue[FHD_RING_MAX + 1];
    volatile int head, tail;                /* queued frames = tail - head */
    volatile int next;                      /* capture: next slot to fill */
};

static inline void fhd_ring_reset(struct fhd_ring *r)
{
    r->count = r->head = r->tail = r->next = 0;
}

static inline int fhd_ring_add(struct fhd_ring *r, uint32_t addr, int group)
{
    if (r->count >= FHD_RING_MAX)
        return 0;
    int i = r->count;
    r->addr[i] = addr;
    r->group[i] = (uint8_t)group;
    r->usable[i] = 1;
    r->busy[i] = 0;
    r->tick[i] = 0;
    r->count = i + 1;
    return 1;
}

static inline int fhd_ring_queued(const struct fhd_ring *r)
{
    return r->tail - r->head;
}

/* Capture side: the slot to fill next, or -1 (writer is behind: drop the
 * frame). Withdrawn slots are skipped; a busy slot is never overtaken, so
 * frames stay in ring order. */
static inline int fhd_ring_claim(struct fhd_ring *r)
{
    int slot = r->next;
    for (int tries = 0; tries < r->count; tries++)
    {
        if (r->usable[slot])
            return r->busy[slot] ? -1 : slot;
        slot = (slot + 1) % r->count;
    }
    return -1;
}

/* Capture side: the claimed slot now holds a complete frame. */
static inline void fhd_ring_commit(struct fhd_ring *r, int slot, uint32_t tick)
{
    r->busy[slot] = 1;
    r->tick[slot] = tick;
    r->queue[r->tail % (FHD_RING_MAX + 1)] = slot;
    r->tail = r->tail + 1;
    r->next = (slot + 1) % r->count;
}

static inline int fhd_ring_peek(const struct fhd_ring *r, int position)
{
    return r->queue[(r->head + position) % (FHD_RING_MAX + 1)];
}

/* Writer side: how many queued frames, from the head, sit back to back in
 * memory (same group, each slot exactly `stride` after the previous), at
 * most `max`. 0 if nothing is queued. */
static inline int fhd_ring_run(const struct fhd_ring *r, int max, uint32_t stride)
{
    int queued = fhd_ring_queued(r);
    if (queued <= 0 || max <= 0)
        return 0;
    int first = fhd_ring_peek(r, 0);
    int n = 1;
    while (n < max && n < queued)
    {
        int slot = fhd_ring_peek(r, n);
        if (r->group[slot] != r->group[first] || r->group[first] == 0 ||
            r->addr[slot] != r->addr[first] + (uint32_t)n * stride)
            break;
        n++;
    }
    return n;
}

/* Writer side: the first n queued frames are done (written or dropped). */
static inline void fhd_ring_pop(struct fhd_ring *r, int n)
{
    for (int i = 0; i < n && r->head != r->tail; i++)
    {
        r->busy[fhd_ring_peek(r, 0)] = 0;
        r->head = r->head + 1;
    }
}

/* Stop filling one group's slots (e.g. Canon asked for its memory back). */
static inline void fhd_ring_withdraw(struct fhd_ring *r, int group)
{
    for (int i = 0; i < r->count; i++)
        if (r->group[i] == group)
            r->usable[i] = 0;
}

/* Number of queued (not yet written) frames in a group. */
static inline int fhd_ring_group_busy(const struct fhd_ring *r, int group)
{
    int n = 0;
    for (int i = 0; i < r->count; i++)
        if (r->group[i] == group && r->busy[i])
            n++;
    return n;
}

#endif
