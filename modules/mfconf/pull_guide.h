#ifndef MF_PULL_GUIDE_H
#define MF_PULL_GUIDE_H
#include "focus_marks.h"

/* EOS R rackfocus distance crossing and Asintes focus_sq timing.
 * Map distance to reciprocal distance, treating 65535 as infinity. */
static inline unsigned pull_percent(unsigned a,unsigned b,unsigned cm)
{
    if (!a || !b || !cm || a==b) return 0;
    int reverse=a>b;
    unsigned lo=reverse?b:a, hi=reverse?a:b;
    if (cm<=lo) return reverse?100:0;
    if (cm>=hi) return reverse?0:100;
    uint64_t num=100ULL*(cm-lo)*(hi==65535 ? 1 : hi);
    uint64_t den=(uint64_t)cm*(hi==65535 ? 1 : hi-lo);
    unsigned pct=(num+den/2)/den;
    return reverse ? 100-pct : pct;
}

enum pull_state { PULL_WAIT, PULL_READY, PULL_MOVING, PULL_DONE };
struct pull_run {
    enum pull_state state;
    unsigned from,to,stable,prior,turns,elapsed,goal,overshoot;
    uint32_t last,start;
};

static inline void pull_sample(struct pull_run *r,unsigned a,unsigned b,
    unsigned cm,unsigned goal,uint32_t now)
{
    if (!a || !b || !cm || a==b || !goal)
    {
        *r=(struct pull_run){0};
        return;
    }
    if (r->from && (now-r->last>250 || goal!=r->goal ||
        !((a==r->from && b==r->to) || (b==r->from && a==r->to))))
        *r=(struct pull_run){0};
    r->last=now;
    if (r->state==PULL_DONE && cm==r->prior && ++r->stable<20) return;
    if (r->state==PULL_DONE) *r=(struct pull_run){0};
    if (r->state==PULL_WAIT)
    {
        if (cm!=a && cm!=b) { r->stable=0; return; }
        if (!r->stable || r->from!=cm)
            *r=(struct pull_run){.from=cm,.to=cm==a?b:a,.last=now,.goal=goal};
        if (++r->stable>=3) r->state=PULL_READY;
        r->prior=cm;
        r->start=now;
        return;
    }
    int up=r->to>r->from;
    if (r->state==PULL_READY)
    {
        if (cm==r->from) { r->start=now; return; }
        if (up ? cm<r->from : cm>r->from) { *r=(struct pull_run){0}; return; }
        r->state=PULL_MOVING;
    }
    r->elapsed=now-r->start;
    if (r->elapsed>60000) { *r=(struct pull_run){0}; return; }
    if (up ? cm<r->prior : cm>r->prior) r->turns++;
    r->prior=cm;
    if (up ? cm>=r->to : cm<=r->to)
    {
        r->state=PULL_DONE;
        r->stable=0;
        r->overshoot=cm!=r->to;
    }
}
#endif
