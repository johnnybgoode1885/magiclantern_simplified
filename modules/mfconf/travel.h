#ifndef MF_TRAVEL_H
#define MF_TRAVEL_H
#include "focus_marks.h"
/* Passive EOS R style distance feedback. Positive means nearer. The
 * proposal is consumed by the rehearsal UI only, never sent to a lens. */
enum travel_state { TR_IDLE,TR_SEEK,TR_HOLD,TR_DONE,TR_CROSS,TR_WRONG,TR_STALE,TR_ABORT };
struct travel {
    struct focus_marks lens;
    unsigned state,start,last,target,previous,stable,elapsed,samples;
    int direction;
};
static inline int travel_begin(struct travel *t,const struct focus_marks *lens,
                                unsigned cm,unsigned target,unsigned now)
{
    if (!lens->mm || !(lens->id || lens->serial) || !cm || !target ||
        cm>65535 || target>65535) return 0;
    *t=(struct travel){.lens=*lens,.target=target,.previous=cm,
        .start=now,.last=now,.state=TR_SEEK,.direction=target<cm?1:-1};
    return 1;
}
static inline int travel_update(struct travel *t,const struct focus_marks *lens,
                                unsigned cm,unsigned now,int blocked)
{
    if (t->state!=TR_SEEK && t->state!=TR_HOLD) return 0;
    t->elapsed=now-t->start;
    if (blocked || !cm || cm>65535 || lens->serial!=t->lens.serial ||
        lens->id!=t->lens.id || lens->mm!=t->lens.mm) t->state=TR_ABORT;
    else if (now-t->last>500 || t->elapsed>=30000) t->state=TR_STALE;
    else if (now-t->last>=50)
    {
        t->last=now;
        t->samples++;
        int error=((int)cm-(int)t->target)*t->direction;
        if (!error)
        {
            t->previous=cm;
            t->state=++t->stable>=3 ? TR_DONE : TR_HOLD;
        }
        else if (error<0) t->state=TR_CROSS;
        else if (((int)cm-(int)t->previous)*t->direction>0) t->state=TR_WRONG;
        else
        {
            t->previous=cm;
            t->stable=0;
            t->state=TR_SEEK;
            return t->direction;
        }
    }
    return 0;
}
#endif
