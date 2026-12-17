#ifndef ML_CLIP_CLOCK_H
#define ML_CLIP_CLOCK_H
#include <stdint.h>

/* R6 gyrolog change history, sampled on the writer's clock. */
struct lens_point { uint32_t tick; unsigned mm, cm; };
struct clip_clock {
    unsigned period, frames, shortest, longest, gaps, invalid;
    uint32_t first, last;
    uint64_t elapsed;
    unsigned enabled, count, lost;
    struct lens_point current, points[128];
};

static inline void clip_frame(struct clip_clock *c, uint32_t tick)
{
    if (!c->frames++) c->first=tick;
    else
    {
        unsigned us=tick-c->last;
        if (!us || us>0x7fffffff) c->invalid++;
        else
        {
            c->elapsed+=us;
            if (!c->shortest || us<c->shortest) c->shortest=us;
            if (us>c->longest) c->longest=us;
            if (us>c->period+c->period/2) c->gaps++;
        }
    }
    c->last=tick;
}

static inline unsigned clip_rate100(const struct clip_clock *c)
{
    return c->elapsed && !c->invalid ?
        ((c->frames-1)*100000000ULL+c->elapsed/2)/c->elapsed : 0;
}

static inline void clip_lens(struct clip_clock *c,uint32_t tick,unsigned mm,unsigned cm)
{
    if (!c->enabled || (c->count && c->current.mm==mm && c->current.cm==cm)) return;
    c->current=(struct lens_point){tick,mm,cm};
    if (c->count<sizeof(c->points)/sizeof(c->points[0])) c->points[c->count++]=c->current;
    else c->lost++;
}
#endif
