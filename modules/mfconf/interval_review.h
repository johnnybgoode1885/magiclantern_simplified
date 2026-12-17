#ifndef MF_INTERVAL_REVIEW_H
#define MF_INTERVAL_REVIEW_H
#include "sequence.h"

/* Asintes intervalometer timing and flicker warnings, based on passive
 * counter events. Never compare across missing exposure reports. */
struct interval_review {
    unsigned fps, shortest, longest, late, pairs, jump, file;
    uint64_t elapsed;
};

static inline int interval_valid_ev(struct seq_sample s)
{
    return s.tv>=16 && s.tv<=160 && s.av && s.av<=96 && s.iso && s.iso<=139;
}

static inline void interval_note(struct interval_review *r,const struct photo_sequence *s)
{
    if (!s->interval_ms || s->count<2) return;
    unsigned gap=s->last_gap;
    r->elapsed+=gap;
    if (s->count==2 || gap<r->shortest) r->shortest=gap;
    if (gap>r->longest) r->longest=gap;
    if (gap>s->interval_ms+s->interval_ms/2) r->late++;
    struct seq_sample a=s->recent[0], b=s->recent[1];
    if (!interval_valid_ev(a) || !interval_valid_ev(b)) return;
    int delta=((int)a.tv+(int)a.av-(int)a.iso)-((int)b.tv+(int)b.av-(int)b.iso);
    unsigned jump=delta<0 ? -delta : delta;
    r->pairs++;
    if (jump>r->jump) { r->jump=jump; r->file=a.file; }
}

static inline int64_t interval_drift(const struct interval_review *r,const struct photo_sequence *s)
{
    return (int64_t)r->elapsed-(int64_t)(s->count ? s->count-1 : 0)*s->interval_ms;
}

static inline unsigned interval_eta(const struct interval_review *r,const struct photo_sequence *s)
{
    if (s->state!=SEQ_ACTIVE || s->count<2 || !s->interval_ms || s->count>=s->goal) return 0;
    return (r->elapsed*(s->goal-s->count)/(s->count-1)+999)/1000;
}
#endif
