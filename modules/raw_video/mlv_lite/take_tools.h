#ifndef ML_TAKE_TOOLS_H
#define ML_TAKE_TOOLS_H
#include <stdint.h>

/* A local Record-key request is 1. The remote test owns its deadline
 * and Canon companion clips must always follow Canon's stop event. */
enum { TAKE_NORMAL, TAKE_TIMER, TAKE_LOSS };
struct take_policy { uint32_t start, ms, threshold; volatile unsigned reason; };

static inline struct take_policy take_begin(int local, unsigned timer, unsigned loss,
                                             uint32_t start)
{
    static const unsigned seconds[]={0,5,10,15,30,60,120,300,600};
    static const unsigned limits[]={0,1,3,10};
    return (struct take_policy){start,
        local && timer<9 ? seconds[timer]*1000 : 0,
        local && loss<4 ? limits[loss] : 0, TAKE_NORMAL};
}

static inline unsigned take_left(const struct take_policy *p, uint32_t now)
{
    uint32_t elapsed=now-p->start;
    return elapsed>=p->ms ? 0 : (p->ms-elapsed+999)/1000;
}

static inline int take_stop(struct take_policy *p, uint32_t now, unsigned losses)
{
    if (p->reason) return 1;
    if (p->threshold && losses>=p->threshold) p->reason=TAKE_LOSS;
    else if (p->ms && now-p->start>=p->ms) p->reason=TAKE_TIMER;
    return p->reason!=TAKE_NORMAL;
}

/* EOS R rectest_r.c counts only timed video writes in throughput. */
static inline uint32_t take_kbps(uint64_t bytes, uint64_t audio, uint64_t us)
{
    return us && audio<bytes ? (uint32_t)((bytes-audio)*1000/us) : 0;
}
/* Audio counters describe the recorder. They cannot prove lip sync or
 * distinguish every missing ADC sample. Drops count refused callbacks. */
enum take_audio_state { TA_OFF, TA_MISSING, TA_INCOMPLETE, TA_PAD, TA_MATCH };
static inline enum take_audio_state take_audio(int enabled, unsigned target,
    unsigned bytes, unsigned dropped, unsigned errors)
{
    if (!enabled) return TA_OFF;
    if (!bytes) return TA_MISSING;
    if (dropped || !target || bytes != target || (errors & ~1u)) return TA_INCOMPLETE;
    return errors & 1 ? TA_PAD : TA_MATCH;
}
#endif
