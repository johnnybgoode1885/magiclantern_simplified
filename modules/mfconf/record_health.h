#ifndef MF_RECORD_HEALTH_H
#define MF_RECORD_HEALTH_H
#include "sequence.h"

/* 70D bitrate.c file growth, normalized to observed time. */
struct canon_sample {
    uint64_t bytes;
    uint32_t ms;
    unsigned frames,usage,index,drive;
};
struct canon_health {
    struct canon_sample last;
    unsigned valid,base,peak_usage,peak10,rate10,splits,interruptions;
    uint32_t start,window;
    uint64_t bytes,measured_ms,window_bytes,remaining;
    unsigned have_space,have_rate;
};

static inline unsigned canon_rate10(uint64_t bytes,uint64_t ms)
{
    return ms ? (bytes*8+ms*50)/(ms*100) : 0;
}

static inline void canon_gap(struct canon_health *s)
{
    if (s->base) s->interruptions++;
    s->have_rate=s->have_space=s->base=0;
}

static inline void canon_note(struct canon_health *s,struct canon_sample v,int space,uint64_t free_bytes)
{
    if (v.usage>100 || v.index>=500) { canon_gap(s); return; }
    struct canon_sample old=s->last;
    uint32_t dt=v.ms-old.ms;
    if (!s->valid) s->start=v.ms;
    if (s->base && (v.drive!=old.drive || dt>2000 || !dt || v.index<old.index))
        canon_gap(s);
    if (s->base && v.index!=old.index)
    {
        s->splits++;
        s->base=s->have_rate=0;
    }
    if (s->base && (v.bytes<old.bytes || v.frames<old.frames ||
                    v.bytes-old.bytes>1024ULL*1024*1024))
        canon_gap(s);
    if (!s->base)
    {
        s->window=v.ms;
        s->window_bytes=v.bytes;
        s->base=1;
    }
    else
    {
        uint64_t delta=v.bytes-old.bytes;
        s->bytes+=delta;
        s->measured_ms+=dt;
        if (s->have_space) s->remaining=s->remaining>delta ? s->remaining-delta : 0;
        if (v.ms-s->window>=1000)
        {
            s->rate10=canon_rate10(v.bytes-s->window_bytes,v.ms-s->window);
            if (s->rate10>s->peak10) s->peak10=s->rate10;
            s->window=v.ms;
            s->window_bytes=v.bytes;
            s->have_rate=1;
        }
    }
    if (!space || !v.drive) s->have_space=0;
    else
    {
        if (!s->have_space || s->remaining>free_bytes) s->remaining=free_bytes;
        s->have_space=1;
    }
    s->valid=1;
    s->last=v;
    if (v.usage>s->peak_usage) s->peak_usage=v.usage;
}

static inline int canon_seconds(const struct canon_health *s)
{
    if (!s->have_space || !s->have_rate || !s->rate10) return -1;
    uint64_t seconds=s->remaining/(12500ULL*s->rate10);
    return seconds>359999 ? 359999 : (int)seconds;
}

/* Asintes file counter and 70D burst readiness. Group counter changes
 * within two seconds. Never interpolate missing capture times. */
struct burst_health {
    struct seq_sample last;
    unsigned ready,base,high,low,count,jumps,first_file;
    uint32_t start,refill,base_ms;
    int fell,recovered,interrupted;
};

static inline void burst_note(struct burst_health *b,struct seq_sample v,unsigned ready)
{
    if (ready>9999) ready=0;
    if (!seq_valid(v) || !seq_valid(b->last) || b->last.drive!=v.drive ||
        b->last.folder!=v.folder || v.file<b->last.file)
    {
        if (b->count) b->interrupted=1;
        b->last=v;
        b->ready=b->base=ready;
        b->base_ms=v.ms;
        return;
    }
    /* Reserve can drop before the file number advances. */
    if (v.file==b->last.file && (!b->count || b->interrupted || v.ms-b->last.ms>=2000) &&
        (ready>=b->base || v.ms-b->base_ms>=1000))
    {
        b->base=ready;
        b->base_ms=v.ms;
    }
    if (v.file!=b->last.file)
    {
        unsigned n=v.file-b->last.file;
        if (b->interrupted || !b->count || v.ms-b->last.ms>=2000)
        {
            *b=(struct burst_health){.base=b->base,.high=b->base,.low=ready,
                .first_file=b->last.file+1,.start=v.ms,.base_ms=v.ms};
        }
        b->count+=n;
        if (n!=1) b->jumps++;
        b->last=v;
        b->recovered=0;
    }
    b->ready=ready;
    if (!b->count || b->interrupted) return;
    if (!b->recovered && v.ms-b->last.ms<2000)
    {
        if (ready<b->low) b->low=ready;
        if (b->high && ready<b->high) b->fell=1;
    }
    if (!b->recovered && b->fell && ready>=b->high)
    {
        b->refill=v.ms-b->last.ms;
        b->recovered=1;
    }
}
#endif
