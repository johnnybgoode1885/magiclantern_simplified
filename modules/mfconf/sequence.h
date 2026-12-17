#ifndef MF_SEQUENCE_H
#define MF_SEQUENCE_H
#include <stdint.h>

/* Asintes shoot.c tracks changes to the destination file number.
 * Count only consecutive observations on one card and in one folder.
 * These are property observations, never file or shutter receipts. */
enum sequence_state { SEQ_IDLE, SEQ_ACTIVE, SEQ_DONE, SEQ_GAP, SEQ_CHANGED, SEQ_NO_DATA, SEQ_PAUSED };
struct seq_sample { unsigned drive, folder, file, tv, av, iso; uint32_t ms; };
struct photo_sequence {
    enum sequence_state state;
    unsigned goal, count, interval_ms, last_gap, worst_error;
    struct seq_sample recent[3];
};

static inline int seq_valid(struct seq_sample s)
{
    return (s.drive=='A' || s.drive=='B') && s.folder>=100 && s.folder<=999 &&
           s.file>=1 && s.file<=9999;
}

static inline void seq_begin(struct photo_sequence *s, struct seq_sample base,
                             unsigned goal, unsigned interval_ms)
{
    *s=(struct photo_sequence){.goal=goal,.interval_ms=interval_ms};
    s->state=seq_valid(base) && goal ? SEQ_ACTIVE : SEQ_NO_DATA;
    s->recent[0]=base;
}

static inline void seq_observe(struct photo_sequence *s, struct seq_sample v)
{
    if (s->state!=SEQ_ACTIVE) return;
    struct seq_sample last=s->recent[0];
    if (!seq_valid(v)) { s->state=SEQ_NO_DATA; return; }
    if (last.drive!=v.drive || last.folder!=v.folder)
    { s->state=SEQ_CHANGED; return; }
    if (last.file==v.file) return;
    if (last.file+1!=v.file) { s->state=SEQ_GAP; return; }
    if (s->count)
    {
        unsigned gap=v.ms-last.ms;
        s->last_gap=gap;
        unsigned error=gap>s->interval_ms ? gap-s->interval_ms : s->interval_ms-gap;
        if (s->interval_ms && error>s->worst_error) s->worst_error=error;
    }
    s->recent[2]=s->recent[1];
    s->recent[1]=last;
    s->recent[0]=v;
    if (++s->count>=s->goal) s->state=SEQ_DONE;
}
#endif
