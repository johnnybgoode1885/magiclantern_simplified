#ifndef FEEDBACK_5D4_H
#define FEEDBACK_5D4_H
#include "../raw_video/mlv_lite/fhd_exposure.h"
#include "stack_guide.h"
#include "focus_path.h"

/* Simulation only. Neither loop dispatches Canon calls. Input samples
 * must be fresh reports, not repeated polls of an unchanged property. */
enum feedback_result { FB_WAIT, FB_APPLY, FB_MOVE, FB_SAVE, FB_DONE, FB_STOP };
struct exposure_loop {
    int goal,requested;
    unsigned last,changes,stable,waiting;
    enum feedback_result state;
};
/* Asintes ETTR convergence, using 5D4 guide headroom. Request at most
 * one stop per measurement. The actuator position is in third stops. */
static inline enum feedback_result exposure_feedback(struct exposure_loop *e,
    uint32_t now,int room10,int actual,int lower,int upper,int cancel)
{
    if (e->state>=FB_DONE) return e->state;
    if (cancel || actual<lower || actual>upper || lower< -96 || upper>96 ||
        room10<ROOM_CLIPPED || room10>160 || now-e->last>1000)
        return e->state=FB_STOP;
    if (e->waiting && actual!=e->requested) return FB_WAIT;
    if (now-e->last<50) return FB_WAIT;
    e->last=now;
    e->waiting=0;
    /* A third of a stop rounds to 3 or 4 tenths. Accept both to avoid
     * bouncing across a quantization boundary. */
    int change=room10==ROOM_CLIPPED ? -1 : room10==3 ? 0 : meter_ettr_clicks(room10);
    if (!change)
    {
        if (e->stable && e->goal!=actual) e->stable=0;
        e->goal=actual;
        return e->state=++e->stable>=2 ? FB_DONE : FB_WAIT;
    }
    e->stable=0;
    if (change>3) change=3;
    e->requested=actual+change;
    if (e->requested<lower) e->requested=lower;
    if (e->requested>upper) e->requested=upper;
    if (actual==e->requested || e->changes>=16) return e->state=FB_STOP;
    e->changes++;
    e->waiting=1;
    return e->state=FB_APPLY;
}

struct focus_loop {
    struct focus_marks lens;
    const uint16_t *target,*duration;
    unsigned index,count,last,begin,from,previous,stable,waiting,receipt,aim;
    enum feedback_result state;
};
/* A rack interpolates in reciprocal distance. A stack advances only on
 * the next simulated save receipt and three settled distance samples.
 * The owner holds the plan immutable until completion or cancellation. */
static inline int feedback_start(struct focus_loop *f,const struct stack_plan *s,
    const struct focus_path *rack,unsigned cm,unsigned receipt,uint32_t now)
{
    *f=(struct focus_loop){.state=FB_STOP};
    if (!cm || cm>=65535 || !!s==!!rack) return 0;
    if (s)
    {
        if (s->state!=STACK_READY || !s->count || s->count>STACK_LIMIT) return 0;
        f->lens=s->lens; f->target=s->targets; f->count=s->count;
    }
    else
    {
        if (!rack->count || rack->count>PATH_MAX) return 0;
        f->lens=rack->lens; f->target=rack->cm; f->duration=rack->ms; f->count=rack->count;
    }
    if (!(f->lens.id || f->lens.serial) || !f->lens.mm) return 0;
    for (unsigned i=0;i<f->count;i++)
        if (!f->target[i] || f->target[i]==65535 ||
            (rack && (!rack->ms[i] || rack->ms[i]>30000))) return 0;
    f->from=f->previous=cm;
    f->begin=f->last=now;
    f->receipt=receipt;
    f->state=FB_WAIT;
    return 1;
}
static inline enum feedback_result focus_feedback(struct focus_loop *f,
    const struct focus_marks *m,unsigned cm,unsigned receipt,uint32_t now,int cancel)
{
    if (f->state>=FB_DONE) return f->state;
    if (cancel || !m || !cm || cm>=65535 || f->index>=f->count ||
        m->serial!=f->lens.serial || m->mm!=f->lens.mm || m->id!=f->lens.id ||
        now-f->last>500 || now-f->begin>35000 ||
        (!f->waiting && receipt!=f->receipt))
        return f->state=FB_STOP;
    unsigned goal=f->target[f->index];
    if (now-f->last<50) return FB_WAIT;
    f->last=now;
    if (f->waiting)
    {
        if (cm!=goal || now-f->waiting>3000) return f->state=FB_STOP;
        if (receipt==f->receipt) return FB_WAIT;
        if (!receipt || receipt!=f->receipt+1) return f->state=FB_STOP;
        f->receipt=receipt;
        f->waiting=0;
    }
    else
    {
        int direction=goal>f->from ? 1 : -1;
        if (((int)cm-(int)f->previous)*direction<0 || ((int)cm-(int)goal)*direction>0)
            return f->state=FB_STOP;
        f->previous=cm;
        unsigned elapsed=now-f->begin,ms=f->duration ? f->duration[f->index] : 0;
        f->aim=goal;
        if (elapsed<ms)
        {
            f->aim=(uint64_t)f->from*goal*ms/((uint64_t)(ms-elapsed)*goal+(uint64_t)elapsed*f->from);
            return f->state=((int)f->aim-(int)cm)*direction>0 ? FB_MOVE : FB_WAIT;
        }
        if (cm!=goal) { f->stable=0; return f->state=FB_MOVE; }
        if (++f->stable<3) return f->state=FB_WAIT;
        if (!f->duration)
        {
            f->waiting=now ? now : UINT32_MAX;
            return f->state=FB_SAVE;
        }
    }
    f->begin=now; f->from=f->previous=cm; f->stable=0;
    return f->state=++f->index==f->count ? FB_DONE : FB_WAIT;
}
#endif
