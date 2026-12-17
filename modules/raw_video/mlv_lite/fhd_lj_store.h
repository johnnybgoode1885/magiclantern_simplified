/* 5D4 single-producer LJ92 queue. Based on the segment ring and span
 * rules in R6 RAW b29964094, platform/R6.190/r6_crx_store.h.
 * Only the writer advances tail. Publication is FIFO, with no live holes. */
#ifndef FHD_LJ_STORE_H
#define FHD_LJ_STORE_H
#include <stdint.h>

struct lj_record { uint32_t hdr, addr, size, end, frame, tick; };
struct lj_place { uint32_t area, pos, dma; };

/* Each grant includes any excluded prefix/suffix. Compare physical intervals
 * so a second alias of the first grant cannot pass as free output RAM. */
static inline int lj_separate(uint32_t a, uint32_t b, uint32_t size)
{
    a &= 0x3fffffffu;
    b &= 0x3fffffffu;
    return (a > b ? a-b : b-a) >= size;
}

/* Split validated, disjoint SRM areas before publishing to either task.
 * Validate every prefix before changing any output cursor. */
static inline unsigned lj_expand_ring(uint32_t *ring, unsigned base, unsigned limit,
                                      uint32_t stride, uint32_t *start, const uint32_t *end,
                                      unsigned grants, uint32_t reserve)
{
    if (grants < 2 || !stride || limit <= base) return base;
    unsigned slots = (limit - base) / (grants - 1);
    if (!slots) return base;
    for (unsigned g = 1; g < grants; g++)
    {
        if (end[g] <= start[g] || end[g] - start[g] < reserve ||
            (end[g] - start[g] - reserve) / stride < slots) return base;
    }
    unsigned n = base;
    for (unsigned g = 1; g < grants; g++)
        for (unsigned j = 0; j < slots; j++)
        {
            ring[n++] = start[g];
            start[g] += stride;
        }
    return n;
}

/* Walk in lease order, regardless of numerical address order. Each move
 * consumes the unused suffix, including on wrap. Never cross oldest even
 * when the current segment cannot hold the next DMA window. Zero means
 * empty, as the recorder excludes address zero. No mutation on failure. */
static inline int lj_room(struct lj_place *place, const uint32_t *start,
                          const uint32_t *end, unsigned count, uint32_t oldest,
                          uint32_t header, uint32_t alignment, uint32_t maximum)
{
    unsigned area = place->area;
    uint32_t pos = place->pos;
    if (area >= count || !alignment || (alignment & (alignment-1)) ||
        !header || !maximum || header > UINT32_MAX-(alignment-1)) return 0;
    if (oldest)
    {
        unsigned i = 0;
        while (i < count && (oldest < start[i] || oldest >= end[i])) i++;
        if (i == count) return 0;
    }
    for (unsigned moves = 0; moves <= count; moves++)
    {
        if (!pos || pos < start[area] || pos > end[area]) return 0;
        int stop = oldest >= pos && oldest < end[area];
        uint32_t available = (stop ? oldest : end[area]) - pos;
        uint32_t gap = header + (-(pos + header) & (alignment-1));
        if (gap <= available && maximum <= available-gap)
        {
            *place = (struct lj_place){area, pos, pos+gap};
            return 1;
        }
        if (stop) return 0;
        if (++area == count) area = 0;
        pos = start[area];
    }
    return 0;
}

/* Limit one card write by both the lease boundary and the byte budget.
 * A physically adjacent second grant is still a separate lease. */
static inline unsigned lj_span(const struct lj_record *q, uint32_t mask,
    uint32_t tail, unsigned count, uint32_t end, uint32_t limit, uint32_t *bytes)
{
    *bytes = 0;
    if (!count) return 0;
    uint32_t next = q[tail & mask].hdr;
    for (unsigned i = 0; i < count; i++)
    {
        const struct lj_record *r = &q[(tail+i) & mask];
        if (r->hdr != next || r->end <= next || r->end > end ||
            r->end-next > limit-*bytes) return i;
        *bytes += r->end-next;
        next = r->end;
    }
    return count;
}
#endif
