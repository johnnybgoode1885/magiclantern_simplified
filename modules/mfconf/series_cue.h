#ifndef MF_SERIES_CUE_H
#define MF_SERIES_CUE_H
#include "series_review.h"

/* Next missing bracket report, center then alternating faster/slower.
 * Unknown and off-plan samples do not fill a slot. */
static inline unsigned cue_next(const struct series_review *r)
{
    if (!r->step || !r->center || r->outside || (r->goal!=3 && r->goal!=5 && r->goal!=7)) return 0;
    for (unsigned i=0;i<r->goal;i++)
    {
        int offset=(i+1)/2;
        if (!(i&1)) offset=-offset;
        if (!(r->seen & (1u<<((int)(r->goal/2)+offset))))
            return (int)r->center+offset*(int)r->step;
    }
    return 0;
}

struct series_cue { unsigned tenths,late,missing,next; };
static inline struct series_cue cue_at(const struct photo_sequence *s,
                                      const struct series_review *r,uint32_t now)
{
    struct series_cue c={0};
    if (s->state!=SEQ_ACTIVE && s->state!=SEQ_DONE) return c;
    if (!s->interval_ms)
    {
        c.next=cue_next(r);
        if (c.next) c.missing=r->goal-series_covered(r);
    }
    else if (s->count && s->state==SEQ_ACTIVE)
    {
        unsigned elapsed=now-s->recent[0].ms;
        c.late=elapsed>s->interval_ms;
        unsigned diff=c.late ? elapsed-s->interval_ms : s->interval_ms-elapsed;
        c.tenths=diff/100+(!c.late && diff%100!=0);
    }
    return c;
}
#endif
