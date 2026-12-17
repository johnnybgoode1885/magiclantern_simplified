#ifndef MF_SERIES_REVIEW_H
#define MF_SERIES_REVIEW_H
#include "sequence.h"

/* Asintes symmetric shutter brackets and interval flicker checks.
 * Track the settings reported at file number changes, never infer EXIF. */
struct series_review {
    unsigned goal, step, center, av, iso, seen, missed, duplicates, outside;
    unsigned first_wb, first_tv, changes, auto_wb, unknown, samples;
    int low, high;
};
enum { DRIFT_AV=1, DRIFT_ISO=2, DRIFT_WB=4, DRIFT_TV=8 };

static inline struct series_review series_begin(unsigned goal, unsigned step,
                                                unsigned tv, unsigned av, unsigned iso)
{
    struct series_review r={.goal=goal,.step=step,.center=tv,.av=av,.iso=iso};
    if ((goal==3 || goal==5 || goal==7) && (step==8 || step==16))
    {
        unsigned span=step*(goal/2);
        if (tv<16+span || tv>160-span) r.outside=1;
    }
    else r.step=0;
    return r;
}

static inline void series_note(struct series_review *r, struct seq_sample v, unsigned wb)
{
    if (!r->samples)
    {
        r->first_wb=wb;
        r->first_tv=v.tv;
        if (!r->step || !r->center) { r->av=v.av; r->iso=v.iso; }
    }
    if (!wb) r->auto_wb=1;
    if (wb!=r->first_wb) r->changes|=DRIFT_WB;
    if (v.av!=r->av) r->changes|=DRIFT_AV;
    if (v.iso!=r->iso) r->changes|=DRIFT_ISO;
    if (!r->step && v.tv!=r->first_tv) r->changes|=DRIFT_TV;
    r->samples++;
    if (!v.av || !v.iso || v.tv<16 || v.tv>160)
    { r->unknown++; return; }
    int value=(int)v.tv+(int)v.av-(int)v.iso;
    if (r->samples-r->unknown==1 || value<r->low) r->low=value;
    if (r->samples-r->unknown==1 || value>r->high) r->high=value;
    if (!r->step || r->outside) return;
    int diff=(int)v.tv-(int)r->center;
    int index=diff/(int)r->step+(int)r->goal/2;
    if (diff%(int)r->step || index<0 || index>=(int)r->goal ||
        v.av!=r->av || v.iso!=r->iso) { r->missed++; return; }
    unsigned bit=1u<<index;
    if (r->seen&bit) r->duplicates++;
    r->seen|=bit;
}

static inline unsigned series_covered(const struct series_review *r)
{
    unsigned n=0;
    for (unsigned mask=r->seen; mask; mask>>=1) n+=mask&1;
    return n;
}
#endif
