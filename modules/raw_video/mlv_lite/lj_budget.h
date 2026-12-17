#ifndef LJ_BUDGET_H
#define LJ_BUDGET_H
#include "fhd_lj_huffman.h"
/* R6-style accounting includes the actual lease padding. React quickly
 * to larger frames, decay slowly when detail/noise subsides. */
struct lj_budget { unsigned mean,heavy,frames; };
static inline void budget_note(struct lj_budget *b,unsigned bytes)
{
    if (!bytes || bytes>0x510000u) return;
    if (!b->frames) b->heavy=b->mean=bytes;
    b->mean=(7*b->mean+bytes+4)/8;
    b->heavy=bytes>b->heavy ? bytes : (31*b->heavy+bytes+16)/32;
    b->frames++;
}
static inline unsigned budget_bytes(unsigned depth)
{
    return depth>=10 ? 16u<<20 : depth>=5 ? 12u<<20 : 8u<<20;
}
/* Leave room for at least one new capture while this batch is pinned.
 * Sample only for tuning. FIFO ownership still uses the real tail. */
static inline unsigned budget_pressure(unsigned limit, unsigned outstanding, unsigned ring)
{
    unsigned slots = outstanding < ring ? ring - outstanding : 1;
    return slots < limit ? slots : limit;
}
static inline unsigned budget_batch(const struct lj_budget *b,unsigned depth,unsigned limit)
{
    if (b->frames<8 || !b->heavy) return limit;
    unsigned bytes=budget_bytes(depth);
    unsigned cap=bytes/b->heavy;
    return !cap ? 1 : cap<limit ? cap : limit;
}
static inline int budget_format(const struct lj_budget *b,int format,uint64_t write_us,unsigned wait_us)
{
    if (b->frames<50 || !write_us) return 0;
    format=lj_record_format(format);
    if (write_us/b->frames<36000 && wait_us<100000) return format;
    if (lj_depth(format)==14) return LJ_CANON12;
    if (lj_depth(format)==12) return LJ_CANON10;
    return format;
}
#endif
