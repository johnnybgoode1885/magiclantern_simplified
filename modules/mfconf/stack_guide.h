#ifndef MF_STACK_GUIDE_H
#define MF_STACK_GUIDE_H
#include "focus_marks.h"
#include "dof_plan.h"

#define STACK_LIMIT 128
enum stack_result { STACK_EMPTY, STACK_READY, STACK_FINE, STACK_LONG, STACK_OPTICS };
struct stack_plan {
    struct focus_marks lens;
    unsigned n10,um,dense,count;
    enum stack_result state;
    uint16_t targets[STACK_LIMIT];
};

static inline int stack_matches(const struct stack_plan *p,const struct focus_marks *m,
                                unsigned n10,unsigned um,unsigned dense)
{
    const struct focus_marks *s=&p->lens;
    return p->n10==n10 && p->um==um && p->dense==dense &&
           s->serial==m->serial && s->id==m->id && s->mm==m->mm &&
           s->cm[0]==m->cm[0] && s->cm[1]==m->cm[1];
}

/* Asintes focus stacking with no motor commands. Reuse the same
 * conservative near-to-far boundary search as the single-step display. */
static inline void stack_build(struct stack_plan *p,const struct focus_marks *m,
                               unsigned n10,unsigned um,unsigned dense)
{
    *p=(struct stack_plan){.lens=*m,.n10=n10,.um=um,.dense=dense};
    unsigned a=m->cm[0],b=m->cm[1];
    if (!a || !b || a==b) return;
    unsigned cm=a<b?a:b, end=a<b?b:a;
    if (!dof_range_at(m->mm,n10,um,cm).near_mm) { p->state=STACK_OPTICS; return; }
    for (;;)
    {
        if (p->count==STACK_LIMIT) { p->state=STACK_LONG; return; }
        p->targets[p->count++]=cm;
        if (cm==end) { p->state=STACK_READY; return; }
        unsigned next=dof_next(m->mm,n10,um,cm,end);
        if (!next) { p->state=STACK_FINE; return; }
        if (dense && next-cm>1)
        {
            /* Midpoint in diopters, rounded down to avoid wider gaps. */
            unsigned mid=next==65535 ? 2*cm : 2ULL*cm*next/(cm+next);
            if (mid<=cm) mid=cm+1;
            if (mid<next)
            {
                if (p->count==STACK_LIMIT) { p->state=STACK_LONG; return; }
                p->targets[p->count++]=mid;
            }
        }
        cm=next;
    }
}
#endif
