#ifndef MF_OVF_WATCH_H
#define MF_OVF_WATCH_H
#include <stdint.h>

/* Passive sampling inspired by 70D DotTune. Two consecutive positive
 * polls within 250 ms qualify. Long scheduling gaps break a hold. */
struct ovf_watch {
    uint32_t start, last, since, first, longest;
    unsigned samples, positive, locks, presses, hits, active, consecutive, armed;
};

static inline void ovf_sample(struct ovf_watch *w, int eligible, int half,
                              int confirmed, uint32_t now)
{
    if (!eligible || !half)
    {
        w->armed=eligible && !half;
        w->active=w->consecutive=0;
        return;
    }
    if (!w->active)
    {
        if (!w->armed) return;
        w->armed=0;
        w->active=1;
        w->start=now;
        w->presses++;
        w->samples=w->positive=w->locks=w->first=w->longest=0;
    }
    if (now-w->last>250) w->consecutive=0;
    w->last=now;
    w->samples++;
    if (!confirmed) { w->consecutive=0; return; }
    w->positive++;
    if (!w->consecutive) { w->since=now; w->consecutive=1; return; }
    if (w->consecutive==1)
    {
        if (!w->locks) { w->first=w->since-w->start; w->hits++; }
        w->locks++;
        w->consecutive=2;
    }
    if (now-w->since>w->longest) w->longest=now-w->since;
}
#endif
