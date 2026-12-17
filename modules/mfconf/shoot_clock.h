#ifndef MF_SHOOT_CLOCK_H
#define MF_SHOOT_CLOCK_H
#include "series_cue.h"
/* Anchored to start, not file notification time. One cue at most after
 * a late poll. Skipped slots are not replayed as a burst. */
struct shoot_clock { unsigned due,period,left,skipped; };
static inline int clock_cue(struct shoot_clock *c,unsigned now)
{
    if (!c->left || !c->period || (int32_t)(now-c->due)<0) return 0;
    unsigned late=(now-c->due)/c->period;
    if (late>=c->left) { c->skipped+=c->left; c->left=0; return 0; }
    c->due+=(late+1)*c->period;
    c->left-=late+1;
    c->skipped+=late;
    return 1;
}
/* Center, darker, brighter, then next pair. Match observed settings so
 * an out-of-order exposure can still complete the bracket. */
static inline unsigned hdr_next(const struct series_review *r)
{
    return r->unknown || r->missed || r->duplicates ? 0 : cue_next(r);
}
#endif
