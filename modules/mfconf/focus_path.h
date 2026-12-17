#ifndef MF_FOCUS_PATH_H
#define MF_FOCUS_PATH_H
#include "pull_guide.h"

/* Asintes focus_sq stores transitions. Advance only on settled reports,
 * so passing a target does not silently skip a focus point. */
enum { PATH_MAX=8 };
struct focus_path {
    struct focus_marks lens;
    unsigned count,index,stable,elapsed,done;
    uint32_t start,last;
    uint16_t cm[PATH_MAX],ms[PATH_MAX];
};

static inline int path_same(const struct focus_path *p,const struct focus_marks *m)
{
    return p->lens.mm && p->lens.mm==m->mm && p->lens.serial==m->serial && p->lens.id==m->id;
}

static inline void path_restart(struct focus_path *p)
{
    p->index=p->stable=p->elapsed=p->done=0;
}

static inline int path_add(struct focus_path *p,const struct focus_marks *m,unsigned cm,unsigned seconds)
{
    if (!m->mm || !cm || cm>65535 || !seconds || seconds>30 || p->count>=PATH_MAX) return 0;
    if (p->count && (!path_same(p,m) || p->cm[p->count-1]==cm)) return 0;
    p->lens=*m;
    p->cm[p->count]=cm;
    p->ms[p->count++]=seconds*1000;
    path_restart(p);
    return 1;
}

static inline void path_sample(struct focus_path *p,unsigned cm,uint32_t now)
{
    if (!cm || p->count<2 || p->done) return;
    if (now-p->last>250) path_restart(p);
    p->last=now;
    if (p->index) p->elapsed=now-p->start;
    if (cm!=p->cm[p->index]) { p->stable=0; return; }
    if (++p->stable<3) return;
    p->stable=0;
    if (p->index+1==p->count) { p->done=1; return; }
    p->index++;
    p->start=now;
    p->elapsed=0;
}

struct stack_counter { unsigned drive,folder,file,index,ready; };
/* A file number is a cue, never proof that a still was saved. */
static inline int stack_next(struct stack_counter *s,unsigned drive,unsigned folder,
                             unsigned file,unsigned index,int at_mark)
{
    int advance=s->ready && s->drive==drive && s->folder==folder &&
        s->index==index && file==s->file+1 && at_mark;
    *s=(struct stack_counter){drive,folder,file,index,drive && folder && at_mark && !advance};
    return advance;
}
#endif
