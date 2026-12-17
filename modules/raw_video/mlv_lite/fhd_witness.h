#ifndef FHD_WITNESS_H
#define FHD_WITNESS_H
#include <stdint.h>

/* EOS R efb84363a croptest_r.c brackets its copy with row probes.
 * Compare the destination too. A changing source is ambiguous, even
 * if the destination matches one side. All masks are observations. */
struct copy_sample { uint16_t w[3][4]; };
struct copy_report {
    uint32_t count, moved, mismatch, skipped, last_event;
    unsigned moved_mask, mismatch_mask;
};

static inline struct copy_sample copy_probe(const volatile uint16_t *p,
                                            unsigned pitch, unsigned rows)
{
    struct copy_sample s;
    for (unsigned y = 0; y < 3; y++)
    {
        unsigned row = y == 0 ? 0 : y == 1 ? rows/2 : rows-1;
        for (unsigned x = 0; x < 4; x++)
            s.w[y][x] = p[row*pitch + (pitch/8)*(2*x+1)];
    }
    return s;
}

static inline void copy_compare(struct copy_report *report, uint32_t event,
    const struct copy_sample *before, const struct copy_sample *after,
    const struct copy_sample *dest)
{
    unsigned moved = 0, mismatch = 0;
    for (unsigned y = 0; y < 3; y++)
        for (unsigned x = 0; x < 4; x++)
        {
            if (before->w[y][x] != after->w[y][x]) moved |= 1u << y;
            else if (before->w[y][x] != dest->w[y][x]) mismatch |= 1u << y;
        }
    report->count++;
    report->moved += !!moved;
    report->mismatch += !!mismatch;
    if (moved || mismatch)
    {
        report->last_event = event;
        report->moved_mask = moved;
        report->mismatch_mask = mismatch;
    }
}
#endif
